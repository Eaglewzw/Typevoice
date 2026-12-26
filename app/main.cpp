#include "typevoice_core.h"
#include "typevoice_ui.h"

#include <X11/Xlib.h>
#include <curl/curl.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <future>
#include <filesystem>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace typevoice;

void on_ui(std::function<void()> callback) {
    g_idle_add_full(
        G_PRIORITY_DEFAULT,
        +[](gpointer data) -> gboolean {
            (*static_cast<std::function<void()>*>(data))();
            return G_SOURCE_REMOVE;
        },
        new std::function<void()>(std::move(callback)),
        +[](gpointer data) { delete static_cast<std::function<void()>*>(data); });
}

Window focus_window() {
    Display* display = XOpenDisplay(nullptr);
    if (!display) return None;
    Window focus = None;
    int revert = 0;
    XGetInputFocus(display, &focus, &revert);
    XCloseDisplay(display);
    return focus;
}

struct PastePayload {
    std::string text;
    bool restore_clipboard = true;
    Window target = None;
};

void apply_paste_and_restore(Window target, GtkClipboard* cb, std::string text, bool had_prev,
                             std::string prev_clip) {
    if (!target || target != focus_window()) return;
    gtk_clipboard_set_text(cb, text.c_str(), static_cast<gint>(text.size()));
    gtk_clipboard_store(cb);

    g_timeout_add(
        30,
        +[](gpointer data) -> gboolean {
            if (focus_window() == reinterpret_cast<Window>(data)) inject_paste_shortcut();
            return G_SOURCE_REMOVE;
        },
        reinterpret_cast<gpointer>(target));

    if (had_prev) {
        auto* restore_str = new std::string(std::move(prev_clip));
        g_timeout_add(
            280,
            +[](gpointer d) -> gboolean {
                std::unique_ptr<std::string> s(static_cast<std::string*>(d));
                GtkClipboard* c = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
                gtk_clipboard_set_text(c, s->c_str(), static_cast<gint>(s->size()));
                return G_SOURCE_REMOVE;
            },
            restore_str);
    }
}

gboolean paste_on_main_thread(gpointer data) {
    std::unique_ptr<PastePayload> p(static_cast<PastePayload*>(data));
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (!p->restore_clipboard) {
        apply_paste_and_restore(p->target, cb, std::move(p->text), false, "");
        return G_SOURCE_REMOVE;
    }

    auto on_got_text = +[](GtkClipboard* clipboard, const gchar* old_text, gpointer user_data) {
        std::unique_ptr<PastePayload> payload(static_cast<PastePayload*>(user_data));
        bool had_prev = (old_text != nullptr);
        std::string prev = had_prev ? std::string(old_text) : std::string();
        apply_paste_and_restore(payload->target, clipboard, std::move(payload->text), had_prev,
                                std::move(prev));
    };
    gtk_clipboard_request_text(cb, on_got_text, p.release());
    return G_SOURCE_REMOVE;
}

void print_usage(const char* prog) {
    std::cout << "Typevoice: Local Voice Dictation Studio (X11 + GTK3)\n\n"
              << "Usage: " << prog << " [options]\n"
              << "  --hotkey <key>         Global trigger key: ralt (default), lalt, alt, rctrl, f9, f8, "
                 "super_r, caps\n"
              << "  --mode <toggle|ptt>    toggle = tap start / tap stop (default), ptt = hold to speak\n"
              << "  --backend <pulse|alsa> Audio backend (default: pulse)\n"
              << "  --device <name>        Audio device (e.g. plughw:2,0)\n"
              << "  --server <url>         Local ASR server URL (default: http://127.0.0.1:8000/transcribe)\n"
              << "  --language <lang>      Force language (default: auto-detect 52 languages)\n"
              << "  --no-polish            Disable server AI text polishing\n"
              << "  --keep-clipboard       Do not restore previous clipboard after pasting\n"
              << "  --no-paste             Record to history only without auto-pasting\n"
              << "  --minimized            Start hidden in background (for systemd autostart)\n";
}

struct ManagedServices {
    std::future<void> worker;
    std::vector<pid_t> children;
    bool managed = false;
    bool units = false;

    void spawn(const char* name) {
        std::error_code ec;
        auto sibling = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / name;
        if (ec || access(sibling.c_str(), X_OK) != 0) sibling = std::filesystem::path("/usr/bin") / name;
        auto path = sibling.c_str();
        if (access(path, X_OK) != 0) return;
        auto pid = fork();
        if (pid == 0) {
            setsid();
            execl(path, path, static_cast<char*>(nullptr));
            _exit(127);
        }
        if (pid > 0) children.push_back(pid);
    }

    void stop_children() {
        for (auto pid : children) {
            if (waitpid(pid, nullptr, WNOHANG) == 0) {
                kill(pid, SIGTERM);
                waitpid(pid, nullptr, 0);
            }
        }
        children.clear();
    }

    void ensure_running(const Config& cfg, bool restart = false) {
        managed = cfg.server_url == "http://127.0.0.1:8000/transcribe" ||
                  cfg.server_url == "http://localhost:8000/transcribe";
        if (!managed) return;
        if (worker.valid()) worker.wait();
        worker = std::async(std::launch::async, [this, cfg, restart] {
            if (restart) stop_children();
            // The wrappers read the persisted GPU setting. Stopping polishing
            // also unloads the model when only raw dictation is wanted.
            if (!cfg.polish && std::system("systemctl --user stop typevoice-polisher >/dev/null 2>&1") != 0)
                std::cerr << "Could not stop polisher unit.\n";
            std::string cmd = std::string("systemctl --user ") + (restart ? "restart" : "start") +
                              " qwen3-asr-server" + (cfg.polish ? " typevoice-polisher" : "") +
                              " >/dev/null 2>&1";
            units = std::system(cmd.c_str()) == 0;
            if (!units) {
                if (!check_server_health(cfg.server_url)) spawn("qwen3-asr-server");
                if (cfg.polish && !check_server_health("http://127.0.0.1:8001/health"))
                    spawn("qwen3-polisher-server");
            }
        });
    }

    void shutdown() {
        if (worker.valid()) worker.wait();
        if (managed && units &&
            std::system(
                "systemctl --user --no-block stop qwen3-asr-server typevoice-polisher >/dev/null 2>&1") != 0)
            std::cerr << "Could not stop server units.\n";
        stop_children();
    }
};

} // namespace

int main(int argc, char** argv) {
    Config cfg;
    load_config_file(cfg);

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto need_val = [&](const std::string& name) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for " << name << std::endl;
                std::exit(1);
            }
            return argv[++i];
        };
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--hotkey") {
            cfg.hotkey = need_val(arg);
        } else if (arg == "--mode") {
            cfg.mode = need_val(arg);
        } else if (arg == "--backend") {
            cfg.backend = need_val(arg);
        } else if (arg == "--device") {
            cfg.device = need_val(arg);
        } else if (arg == "--server") {
            cfg.server_url = need_val(arg);
        } else if (arg == "--language") {
            cfg.language = need_val(arg);
        } else if (arg == "--no-polish") {
            cfg.polish = false;
        } else if (arg == "--keep-clipboard") {
            cfg.restore_clipboard = false;
        } else if (arg == "--no-paste") {
            cfg.no_paste = true;
        } else if (arg == "--minimized") {
            cfg.start_hidden = true;
        } else {
            std::cerr << "Unknown option: " << arg << std::endl;
            print_usage(argv[0]);
            return 1;
        }
    }

    int lock_fd = acquire_single_instance_lock();
    if (lock_fd < 0) {
        std::cout << "[Typevoice] Already running — brought existing window to front." << std::endl;
        return 0;
    }

    if (!XInitThreads()) {
        std::cerr << "[Typevoice] XInitThreads failed" << std::endl;
        close(lock_fd);
        return 1;
    }

    gtk_init(&argc, &argv);
    curl_global_init(CURL_GLOBAL_DEFAULT);

    // Only manage the default local services. Custom endpoints retain their lifecycle.
    ManagedServices managed_services;
    managed_services.ensure_running(cfg);

    std::mutex cfg_mtx;
    std::atomic<float> live_rms{0.0f};
    std::atomic<bool> is_recording{false};

    HudOverlay hud;
    hud.init();
    hud.set_rms_source(&live_rms);

    AudioRecorder recorder;
    MainWindow main_win;
    GlobalHotkeyWatcher watcher;

    // Async-signal-safe GLib Unix signal handlers
    g_unix_signal_add(
        SIGINT,
        +[](gpointer) -> gboolean {
            gtk_main_quit();
            return G_SOURCE_REMOVE;
        },
        nullptr);
    g_unix_signal_add(
        SIGTERM,
        +[](gpointer) -> gboolean {
            gtk_main_quit();
            return G_SOURCE_REMOVE;
        },
        nullptr);
    // WebKit uses SIGUSR1 internally.
    g_unix_signal_add(
        SIGUSR2,
        +[](gpointer data) -> gboolean {
            auto* win = static_cast<MainWindow*>(data);
            if (win) win->present();
            return G_SOURCE_CONTINUE;
        },
        &main_win);

    bool processing = false;
    Window target = None;
    std::thread transcription;
    auto finish_and_transcribe = [&](std::vector<int16_t> pcm, bool imported = false) {
        if (processing || is_recording.load()) return;
        if (pcm.size() < kMinRecordMs * kSampleRate / 1000) {
            hud.set_state(UiState::Hidden);
            main_win.set_dictation_state(UiState::Hidden);
            main_win.toast("录音太短");
            return;
        }
        processing = true;
        hud.set_state(UiState::Processing);
        main_win.set_dictation_state(UiState::Processing);
        if (transcription.joinable()) transcription.join();
        const auto active_app = imported ? "" : get_active_app_name();
        const auto destination = imported || cfg.no_paste ? None : target;
        transcription = std::thread([&, snap = cfg, active_app, destination, pcm = std::move(pcm)]() mutable {
            HistoryEntry entry;
            bool ok = post_pcm_to_server(snap, pcm, entry.text, entry.language, entry.latency_ms, active_app,
                                         &entry.raw_text, &entry.polish_status);
            entry.id = unique_entry_id();
            entry.timestamp = current_time_str();
            entry.date = current_date_str();
            if (!snap.save_audio || !ok || entry.text.empty()) pcm.clear();
            on_ui([&, ok, entry = std::move(entry), destination, restore = snap.restore_clipboard,
                   audio = std::move(pcm)]() mutable {
                processing = false;
                main_win.set_dictation_state(UiState::Hidden);
                if (!ok || entry.text.empty()) {
                    hud.set_state(UiState::Error);
                    main_win.toast(ok ? "未识别到语音，请检查录音设备。" : "本地识别失败，请检查服务。");
                    return;
                }
                hud.set_state(UiState::Done);
                main_win.add_entry(entry, std::move(audio));
                if (destination) {
                    if (focus_window() != destination)
                        main_win.toast("焦点已变化，结果仅保存到历史记录。");
                    else
                        paste_on_main_thread(new PastePayload{entry.text, restore, destination});
                }
            });
        });
    };

    auto start_recording = [&](UiState state) {
        if (processing || is_recording.load()) return;
        main_win.stop_playback();
        target = focus_window();
        Config snap;
        {
            std::lock_guard<std::mutex> lk(cfg_mtx);
            snap = cfg;
        }
        if (recorder.start(snap, &live_rms)) {
            is_recording.store(true);
            if (snap.sound_cue) play_sound_cue(SoundCue::Start, snap.sound_theme);
            hud.set_state(state, "正在录制");
            main_win.set_dictation_state(state);
        } else {
            hud.set_state(UiState::Error, "麦克风打开失败");
            main_win.set_dictation_state(UiState::Error, "无法打开录音设备，请在设置中检查外设");
        }
    };

    auto stop_recording = [&]() {
        if (!is_recording.exchange(false)) return;
        if (cfg.sound_cue) play_sound_cue(SoundCue::Stop, cfg.sound_theme);
        auto pcm = recorder.stop_and_take();
        finish_and_transcribe(std::move(pcm));
    };

    auto cancel_recording = [&]() {
        if (!is_recording.exchange(false)) return;
        if (cfg.sound_cue) play_sound_cue(SoundCue::Cancel, cfg.sound_theme);
        recorder.stop_and_take();
        hud.set_state(UiState::Done, "取消");
        main_win.set_dictation_state(UiState::Hidden);
    };

    auto toggle_recording_from_ui = [&]() {
        if (!is_recording.load()) {
            start_recording(UiState::RecordingHandsFree);
        } else {
            stop_recording();
        }
    };

    main_win.init(
        &cfg, &cfg_mtx, &hud, toggle_recording_from_ui, [&]() { watcher.request_reload_hotkey(); },
        [&]() { managed_services.ensure_running(cfg, true); },
        [&](std::vector<int16_t> pcm) { finish_and_transcribe(std::move(pcm), true); });

    GlobalHotkeyWatcher::Callbacks cbs;
    cbs.on_start_recording = [&](UiState state) { on_ui([&, state] { start_recording(state); }); };
    cbs.on_stop_recording = [&] { on_ui(stop_recording); };
    cbs.on_cancel_recording = [&] { on_ui(cancel_recording); };
    watcher.start(&cfg, &cfg_mtx, &is_recording, std::move(cbs));

    gtk_main();

    watcher.stop();
    is_recording.store(false);
    recorder.stop_and_take();
    managed_services.shutdown();
    if (transcription.joinable()) transcription.join();
    main_win.shutdown();
    curl_global_cleanup();
    close(lock_fd);
    return 0;
}
