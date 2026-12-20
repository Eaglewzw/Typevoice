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
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace typevoice;

struct PastePayload {
    std::string text;
    bool restore_clipboard = true;
    bool no_paste = false;
};

void apply_paste_and_restore(GtkClipboard* cb, std::string text, bool had_prev, std::string prev_clip) {
    gtk_clipboard_set_text(cb, text.c_str(), static_cast<gint>(text.size()));
    gtk_clipboard_store(cb);

    g_timeout_add(30, +[](gpointer) -> gboolean {
        inject_paste_shortcut();
        return G_SOURCE_REMOVE;
    }, nullptr);

    if (had_prev) {
        auto* restore_str = new std::string(std::move(prev_clip));
        g_timeout_add(280, +[](gpointer d) -> gboolean {
            std::unique_ptr<std::string> s(static_cast<std::string*>(d));
            GtkClipboard* c = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
            gtk_clipboard_set_text(c, s->c_str(), static_cast<gint>(s->size()));
            return G_SOURCE_REMOVE;
        }, restore_str);
    }
}

gboolean paste_on_main_thread(gpointer data) {
    std::unique_ptr<PastePayload> p(static_cast<PastePayload*>(data));
    if (p->no_paste) {
        std::cout << "[Typevoice] Output: " << p->text << std::endl;
        return G_SOURCE_REMOVE;
    }

    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (!p->restore_clipboard) {
        apply_paste_and_restore(cb, std::move(p->text), false, "");
        return G_SOURCE_REMOVE;
    }

    auto on_got_text = +[](GtkClipboard* clipboard, const gchar* old_text, gpointer user_data) {
        std::unique_ptr<PastePayload> payload(static_cast<PastePayload*>(user_data));
        bool had_prev = (old_text != nullptr);
        std::string prev = had_prev ? std::string(old_text) : std::string();
        apply_paste_and_restore(clipboard, std::move(payload->text), had_prev, std::move(prev));
    };
    gtk_clipboard_request_text(cb, on_got_text, p.release());
    return G_SOURCE_REMOVE;
}

void print_usage(const char* prog) {
    std::cout << "Typevoice: Local Voice Dictation Studio (X11 + GTK3)\n\n"
              << "Usage: " << prog << " [options]\n"
              << "  --hotkey <key>         Global trigger key: ralt (default), rctrl, f9, f8, super_r, caps\n"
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
    std::mutex pids_mtx;
    std::vector<pid_t> pids;
    bool is_local = false;

    void spawn_if_executable(const char* path) {
        if (access(path, X_OK) != 0) return;
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            execl(path, path, static_cast<char*>(nullptr));
            _exit(127);
        } else if (pid > 0) {
            {
                std::lock_guard<std::mutex> lk(pids_mtx);
                pids.push_back(pid);
            }
            std::cout << "[Typevoice] Auto-started background service: " << path << " (pid=" << pid << ")" << std::endl;
        }
    }

    void ensure_running(const Config& cfg) {
        is_local = (cfg.server_url.find("127.0.0.1") != std::string::npos ||
                    cfg.server_url.find("localhost") != std::string::npos);
        if (!is_local) return;

        // When launched by systemd (qwen3-typeless.service), systemd Wants= already starts
        // qwen3-asr-server.service and typevoice-polisher.service together with Typevoice.
        if (std::getenv("INVOCATION_ID") != nullptr) {
            return;
        }

        // Launched from desktop icon or terminal: start both backend services asynchronously
        // so the window appears immediately while models load (~0.9s).
        std::string server_url = cfg.server_url;
        std::thread([this, server_url]() {
            int rc = std::system("systemctl --user start qwen3-asr-server typevoice-polisher >/dev/null 2>&1");
            if (rc != 0) {
                if (!check_server_health(server_url)) {
                    spawn_if_executable("/usr/bin/qwen3-asr-server");
                }
                if (!check_server_health("http://127.0.0.1:8001/health")) {
                    spawn_if_executable("/usr/bin/qwen3-polisher-server");
                }
            }
        }).detach();
    }

    void stop_all() {
        if (is_local) {
            // Stop systemd-managed ASR & polisher services together with Typevoice to free all VRAM/RAM
            int rc = std::system("systemctl --user stop qwen3-asr-server typevoice-polisher >/dev/null 2>&1");
            (void)rc;
        }
        std::lock_guard<std::mutex> lk(pids_mtx);
        for (pid_t pid : pids) {
            if (pid > 0) {
                kill(-pid, SIGTERM);
                kill(pid, SIGTERM);
                waitpid(pid, nullptr, WNOHANG);
            }
        }
        pids.clear();
    }

    ~ManagedServices() { stop_all(); }
};

}  // namespace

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

    // Auto-start local ASR & Qwen3-1.7B polisher services if not already running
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
    g_unix_signal_add(SIGINT, +[](gpointer) -> gboolean {
        gtk_main_quit();
        return G_SOURCE_REMOVE;
    }, nullptr);
    g_unix_signal_add(SIGTERM, +[](gpointer) -> gboolean {
        gtk_main_quit();
        return G_SOURCE_REMOVE;
    }, nullptr);
    g_unix_signal_add(SIGUSR1, +[](gpointer data) -> gboolean {
        auto* win = static_cast<MainWindow*>(data);
        if (win) win->present();
        return G_SOURCE_CONTINUE;
    }, &main_win);

    auto finish_and_transcribe = [&](std::vector<int16_t> pcm) {
        int dur_ms = static_cast<int>(pcm.size() * 1000 / kSampleRate);
        if (dur_ms < kMinRecordMs) {
            hud.set_state(UiState::Hidden);
            main_win.set_dictation_state(UiState::Hidden);
            return;
        }

        hud.set_state(UiState::Processing, "识别中...");
        main_win.set_dictation_state(UiState::Processing);

        Config snap;
        {
            std::lock_guard<std::mutex> lk(cfg_mtx);
            snap = cfg;
        }

        std::string active_app = get_active_app_name();
        std::thread([snap, active_app, pcm = std::move(pcm), &hud, &main_win]() {
            std::string text, lang, ms;
            if (!post_pcm_to_server(snap, pcm, text, lang, ms, active_app)) {
                hud.set_state(UiState::Error, "服务未连接");
                main_win.set_dictation_state(
                    UiState::Error, "服务未连接，请确认 qwen3-asr-server 正在运行");
                return;
            }
            if (text.empty()) {
                hud.set_state(UiState::Hidden);
                main_win.set_dictation_state(UiState::Hidden);
                return;
            }

            std::cout << "[Typevoice] (" << ms << "ms) " << text << std::endl;
            hud.set_state(UiState::Done, snap.no_paste ? "已记录" : "已输入");
            main_win.set_dictation_state(UiState::Hidden);

            HistoryEntry entry;
            entry.id = unique_entry_id();
            entry.timestamp = current_time_str();
            entry.date = current_date_str();
            entry.language = lang;
            entry.latency_ms = ms;
            entry.text = text;
            main_win.add_entry_async(entry);

            auto* payload = new PastePayload{text, snap.restore_clipboard, snap.no_paste};
            g_idle_add(paste_on_main_thread, payload);
        }).detach();
    };

    auto start_recording = [&](UiState state) {
        if (is_recording.load()) return;
        Config snap;
        {
            std::lock_guard<std::mutex> lk(cfg_mtx);
            snap = cfg;
        }
        if (recorder.start(snap, &live_rms)) {
            is_recording.store(true);
            if (snap.sound_cue) play_sound_cue(SoundCue::Start);
            hud.set_state(state, "正在录制");
            main_win.set_dictation_state(state);
        } else {
            hud.set_state(UiState::Error, "麦克风打开失败");
            main_win.set_dictation_state(UiState::Error, "无法打开录音设备，请在设置中检查外设");
        }
    };

    auto stop_recording = [&]() {
        if (!is_recording.exchange(false)) return;
        bool cue = true;
        {
            std::lock_guard<std::mutex> lk(cfg_mtx);
            cue = cfg.sound_cue;
        }
        if (cue) play_sound_cue(SoundCue::Stop);
        auto pcm = recorder.stop_and_take();
        finish_and_transcribe(std::move(pcm));
    };

    auto cancel_recording = [&]() {
        if (!is_recording.exchange(false)) return;
        bool cue = true;
        {
            std::lock_guard<std::mutex> lk(cfg_mtx);
            cue = cfg.sound_cue;
        }
        if (cue) play_sound_cue(SoundCue::Cancel);
        recorder.stop_and_take();
        hud.set_state(UiState::Hidden);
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
        &cfg,
        &cfg_mtx,
        &live_rms,
        toggle_recording_from_ui,
        [&]() { watcher.request_reload_hotkey(); });

    GlobalHotkeyWatcher::Callbacks cbs;
    cbs.on_start_recording = start_recording;
    cbs.on_stop_recording = stop_recording;
    cbs.on_cancel_recording = cancel_recording;
    watcher.start(&cfg, &cfg_mtx, &is_recording, std::move(cbs));

    gtk_main();

    watcher.stop();
    is_recording.store(false);
    recorder.stop_and_take();
    main_win.shutdown();
    curl_global_cleanup();
    close(lock_fd);
    return 0;
}
