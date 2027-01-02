#include "typevoice_ui.h"
#include "polish_comparison.h"
#include "resource_monitor.h"
#include "wav.h"
#include "../common/correction_memory.h"
#include "../common/history_text.h"
#include <webkit2/webkit2.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <charconv>
#include <iostream>

namespace typevoice {
using json = nlohmann::json;

namespace {
const std::vector<std::string> keys{"ralt", "lalt", "alt", "rctrl", "f9", "f8", "super_r", "caps"};
const std::vector<std::string> languages{"", "Chinese", "English", "Cantonese", "Japanese", "Korean"};

size_t index_of(const std::vector<std::string>& choices, const std::string& value) {
    auto it = std::find(choices.begin(), choices.end(), value);
    return it == choices.end() ? 0 : it - choices.begin();
}

std::string field(std::string& args) {
    auto pos = args.find(':');
    auto first = args.substr(0, pos);
    args.erase(0, pos == args.npos ? args.size() : pos + 1);
    return first;
}

bool recording(UiState state) {
    return state == UiState::RecordingPTT || state == UiState::RecordingHandsFree;
}

bool managed(const Config& cfg) {
    return cfg.server_url == "http://127.0.0.1:8000/transcribe" ||
           cfg.server_url == "http://localhost:8000/transcribe";
}

bool open_directory(GtkWidget* window, const std::filesystem::path& path) {
    gchar* uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
    bool ok = uri && gtk_show_uri_on_window(GTK_WINDOW(window), uri, GDK_CURRENT_TIME, nullptr);
    g_free(uri);
    return ok;
}
} // namespace

MainWindow::~MainWindow() { shutdown(); }

void MainWindow::init(Config* cfg, std::mutex* mutex, HudOverlay* hud, std::function<void()> toggle,
                      std::function<void()> reload_key, std::function<void()> restart,
                      std::function<void(std::vector<int16_t>)> import_audio) {
    cfg_ = cfg;
    cfg_mtx_ = mutex;
    hud_ = hud;
    on_toggle_record_ = std::move(toggle);
    on_hotkey_changed_ = std::move(reload_key);
    restart_ = std::move(restart);
    import_ = std::move(import_audio);
    history_ = load_history_file();
    themes_ = sound_themes();
    hud_->pin(cfg->pinned, on_toggle_record_);
    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window_), "Typevoice  ·  本地语音输入");
    gtk_window_set_default_size(GTK_WINDOW(window_), 1030, 708);
    gtk_window_set_position(GTK_WINDOW(window_), GTK_WIN_POS_CENTER);
    gtk_widget_set_size_request(window_, 800, 540);
    auto* icon = gdk_pixbuf_new_from_resource("/typevoice/icon.png", nullptr);
    if (icon) {
        gtk_window_set_icon(GTK_WINDOW(window_), icon);
        g_object_unref(icon);
    }
    g_signal_connect(window_, "hide", G_CALLBACK(+[](GtkWidget*, gpointer data) {
        static_cast<MainWindow*>(data)->stop_playback();
    }), this);
    g_signal_connect(window_, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), nullptr);

    // All content is embedded. No remote page should have access to desktop commands.
    auto* manager = webkit_user_content_manager_new();
    g_signal_connect(
        manager, "script-message-received::typevoice",
        G_CALLBACK(+[](WebKitUserContentManager*, WebKitJavascriptResult* result, gpointer data) {
            auto* js = webkit_javascript_result_get_js_value(result);
            if (!jsc_value_is_string(js)) return;
            gchar* value = jsc_value_to_string(js);
            if (value) static_cast<MainWindow*>(data)->command(value);
            g_free(value);
        }),
        this);
    webkit_user_content_manager_register_script_message_handler(manager, "typevoice");
    view_ = webkit_web_view_new_with_user_content_manager(manager);
    g_object_unref(manager);
    auto* web = WEBKIT_WEB_VIEW(view_);
    auto* settings = webkit_web_view_get_settings(web);
    webkit_settings_set_hardware_acceleration_policy(settings, WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER);
    webkit_settings_set_enable_page_cache(settings, FALSE);
    g_signal_connect(
        web, "decide-policy",
        G_CALLBACK(+[](WebKitWebView*, WebKitPolicyDecision* decision, WebKitPolicyDecisionType type,
                       gpointer) -> gboolean {
            if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) return FALSE;
            auto* nav = WEBKIT_NAVIGATION_POLICY_DECISION(decision);
            auto* action = webkit_navigation_policy_decision_get_navigation_action(nav);
            const char* url = webkit_uri_request_get_uri(webkit_navigation_action_get_request(action));
            if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && g_strcmp0(url, "about:blank") == 0)
                return FALSE;
            webkit_policy_decision_ignore(decision);
            return TRUE;
        }),
        nullptr);
    g_signal_connect(web, "context-menu", G_CALLBACK(gtk_true), nullptr);
    gtk_container_add(GTK_CONTAINER(window_), view_);
    auto* bytes = g_resources_lookup_data("/typevoice/desktop.html", G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
    webkit_web_view_load_html(web, static_cast<const char*>(g_bytes_get_data(bytes, nullptr)), nullptr);
    g_bytes_unref(bytes);
    gtk_widget_show(view_);
    if (!cfg_->start_hidden) present();
    init_status_notifier();
    populate_audio_devices_async();
    health();
    health_timer_id_ = g_timeout_add_seconds(
        3,
        +[](gpointer data) -> gboolean {
            static_cast<MainWindow*>(data)->health();
            return G_SOURCE_CONTINUE;
        },
        this);
}

void MainWindow::shutdown() {
    if (!window_) return;
    if (health_timer_id_) g_source_remove(health_timer_id_);
    if (workers_timer_) g_source_remove(workers_timer_);
    stop_playback();
    workers_.clear();
    cleanup_status_notifier();
    ready_ = false;
    gtk_widget_destroy(window_);
    window_ = nullptr;
}

// Network and process queries run off-thread. Only their completion callbacks touch GTK.
void MainWindow::run(std::function<std::function<void()>()> work) {
    workers_.push_back(std::async(std::launch::async, std::move(work)));
    if (workers_timer_) return;
    workers_timer_ = g_timeout_add(
        30,
        +[](gpointer data) -> gboolean {
            auto* self = static_cast<MainWindow*>(data);
            auto& pending = self->workers_;
            for (size_t i = pending.size(); i-- > 0;) {
                if (pending[i].wait_for(std::chrono::seconds(0)) != std::future_status::ready) continue;
                auto done = pending[i].get();
                pending.erase(pending.begin() + i);
                done();
            }
            if (!pending.empty()) return G_SOURCE_CONTINUE;
            self->workers_timer_ = 0;
            return G_SOURCE_REMOVE;
        },
        this);
}

void MainWindow::present() { gtk_window_present(GTK_WINDOW(window_)); }
void MainWindow::toggle_visibility() {
    if (gtk_widget_get_visible(window_))
        gtk_widget_hide(window_);
    else
        present();
}

void MainWindow::send(const json& data) {
    if (!ready_) return;
    // Serialize values as JSON literals; the page renders text with textContent.
    auto message = "receive(" + data.dump(-1, ' ', true, json::error_handler_t::replace) + ")";
    webkit_web_view_evaluate_javascript(WEBKIT_WEB_VIEW(view_), message.c_str(), message.size(), nullptr,
                                        nullptr, nullptr, nullptr, nullptr);
}

void MainWindow::select_page(const char* page_name) { send({{"page", page_name}}); }
void MainWindow::toast(const std::string& message) { send({{"toast", message}}); }

void MainWindow::send_state() {
    if (!ready_) return;
    const auto& c = *cfg_;
    int state = recording(state_) ? 2 : state_ == UiState::Processing ? 3 : !checked_ ? 0 : online_ ? 1 : 4;
    const char* labels[] = {"正在连接…", "本地引擎就绪", "正在录音", "正在识别…",
                            "服务未连接，请检查模型文件或在偏好设置中重启服务。"};
    std::vector<std::string> names;
    size_t index = 0;
    for (const auto& dev : devices_) {
        if (dev.backend == c.backend && dev.id == c.device) index = names.size();
        names.push_back(dev.label);
    }
    auto sounds = themes_;
    sounds[0] = "内置提示音";
    send({{"state", state},
          {"status", labels[state]},
          {"backend", backend_},
          {"deviceName", device_name_},
          {"asrModel", asr_model_},
          {"polishModel", polish_model_},
          {"polishBackend", polishing_ ? polish_backend_ : ""},
          {"gpu", c.gpu},
          {"polish", c.polish},
          {"registered", true},
          {"managed", managed(c)},
          {"insert", !c.no_paste},
          {"hold", c.mode == "ptt"},
          {"mini", c.pinned},
          {"sound", c.sound_cue},
          {"saveAudio", c.save_audio},
          {"restoreClipboard", c.restore_clipboard},
          {"soundThemes", sounds},
          {"soundTheme", index_of(themes_, c.sound_theme)},
          {"key", index_of(keys, c.hotkey)},
          {"device", index},
          {"devices", names},
          {"language", index_of(languages, c.language)},
          {"keywords", persona_.keywords}});
}

void MainWindow::health() {
    if (probing_) return;
    probing_ = true;
    run([this, url = cfg_->server_url, local = managed(*cfg_), fetch = !persona_loaded_] {
        std::string body;
        bool ok = check_server_health(url, &body);
        json obj = json::parse(body, nullptr, false);
        if (!obj.is_object()) {
            obj = json::object();
            ok = false;
        }
        auto info = local ? local_polisher() : PolisherInfo{};
        PersonaState persona;
        bool loaded = ok && fetch && fetch_persona(url, persona);
        return [this, ok, local, info, obj = std::move(obj), loaded, persona = std::move(persona)] {
            probing_ = false;
            auto backend = obj.value("backend", "");
            auto ready = obj.value("polish_ready", obj.value("polish_enabled", false));
            const bool changed = !checked_ || online_ != ok || backend_ != backend || polishing_ != ready ||
                                 polish_pid_ != info.pid || (local && server_pid_ != obj.value("pid", 0)) || loaded;
            checked_ = true;
            online_ = ok;
            polishing_ = ready;
            backend_ = backend;
            device_name_ = obj.value("device", "");
            server_pid_ = local ? obj.value("pid", 0) : 0;
            asr_model_ = obj.value("asr_model", "Qwen3-ASR");
            polish_pid_ = info.pid;
            polish_model_ = info.pid ? info.model : "本地润色模型";
            polish_backend_ = info.pid ? info.backend : "external";
            if (!ok) persona_loaded_ = false;
            if (loaded && !writing_words_) {
                persona_ = std::move(persona);
                persona_loaded_ = true;
            }
            if (changed) send_state();
        };
    });
}

void MainWindow::populate_audio_devices_async() {
    if (refreshing_) return;
    refreshing_ = true;
    run([this] {
        auto devs = list_audio_devices();
        auto sounds = sound_themes();
        return [this, devs = std::move(devs), sounds = std::move(sounds)] {
            refreshing_ = false;
            devices_ = devs;
            themes_ = sounds;
            if (std::none_of(devices_.begin(), devices_.end(), [this](const auto& d) {
                    return d.id == cfg_->device && d.backend == cfg_->backend;
                }))
                devices_.push_back({cfg_->backend, cfg_->device, cfg_->device + "（未连接）"});
            ++menu_revision_;
            send_state();
        };
    });
}

void MainWindow::set_dictation_state(UiState state, const std::string& status) {
    state_ = state;
    if (state == UiState::Error && !status.empty()) toast(status);
    send_state();
}

void MainWindow::stop_playback() {
    if (playing_id_.empty()) return;
    ++playback_generation_;
    playing_id_.clear();
    if (ready_) send({{"playing", ""}});
}

void MainWindow::toggle_playback(const std::string& id) {
    if (id.empty() || recording(state_) || state_ == UiState::Processing) return;
    if (playing_id_ == id) return stop_playback();
    if (std::none_of(history_.begin(), history_.end(), [&](const auto& e) { return e.id == id; })) return;
    auto token = ++playback_generation_;
    playing_id_ = id;
    send({{"playing", id}});
    run([this, id, token] {
        bool ok = play_recording(id, playback_generation_, token);
        return [this, ok, token] {
            if (token != playback_generation_) return;
            stop_playback();
            if (!ok) toast("无法播放录音，请检查音频文件或输出设备。");
        };
    });
}

void MainWindow::add_entry(const HistoryEntry& entry, std::vector<int16_t> audio) {
    if (!append_history_file(entry)) {
        send({{"unsaved", entry.text}});
        toast("未能写入历史记录，请复制当前结果。");
        return;
    }
    history_.push_back(entry);
    if (audio.empty()) return send_history();
    run([this, id = entry.id, audio = std::move(audio)] {
        bool ok = save_recording(id, audio);
        return [this, id, ok] {
            if (std::none_of(history_.begin(), history_.end(), [&](const auto& e) { return e.id == id; })) {
                if (ok) remove_recording(id);
                return;
            }
            if (!ok) toast("文字已保存，录音写入失败，请检查磁盘空间和权限。");
            send_history();
        };
    });
}

void MainWindow::sync_training(bool open_folder) {
    open_training_ |= open_folder;
    if (training_busy_) {
        training_pending_ = true;
        return;
    }
    // Serialize snapshots so a slow write can never replace a newer one.
    training_busy_ = true;
    run([this, entries = history_] {
        bool ok = write_training_data(entries);
        return [this, ok] {
            training_busy_ = false;
            if (training_pending_) {
                training_pending_ = false;
                return sync_training();
            }
            if (!ok) toast("训练数据同步失败，请检查文档目录权限和磁盘空间。");
            else if (open_training_ && !open_directory(window_, training_directory()))
                toast("无法打开训练数据目录。");
            open_training_ = false;
        };
    });
}

void MainWindow::send_history() {
    if (!ready_) return;
    sync_training();
    auto corrections = read_corrections();
    json rows = json::array();
    auto stats = compute_stats(history_);
    for (auto it = history_.rbegin(); it != history_.rend() && rows.size() < 500; ++it) {
        const auto& e = *it;
        auto found = corrections.find(e.id);
        bool edited = found != corrections.end() && found->second.raw == e.raw_text;
        rows.push_back(
            json::array({e.date, e.timestamp, e.latency_ms, e.text, e.raw_text,
                         e.polish_status, e.id, edited ? found->second.polished : e.text, edited,
                         edited && found->second.remember, recording_seconds(e.id), e.asr_corrected_text,
                         read_polish_comparison(e.id, e.asr_corrected_text),
                         read_polish_comparison(e.id, e.asr_corrected_text, ComparisonSource::Teacher),
                         read_polish_comparison(e.id, e.raw_text, ComparisonSource::Replay)}));
    }
    send({{"history", std::move(rows)},
          {"chars", stats.total_chars},
          {"sessions", stats.total_sessions},
          {"latency", int(stats.avg_latency_ms + 0.5)}});
}

void MainWindow::save_words(std::string words, std::string id) {
    if (writing_words_ || !online_ || words.size() > 256000) {
        if (id.empty())
            toast("暂时无法更新词典，请稍后重试。");
        else
            send({{"correctionId", id}, {"correctionError", "纠错已保存，词典暂不可用。"}});
        return;
    }
    writing_words_ = true;
    run([this, url = cfg_->server_url, words = std::move(words), id] {
        PersonaState latest, updated;
        bool ok = fetch_persona(url, latest);
        latest.keywords = words;
        ok = ok && update_persona(url, latest, updated);
        return [this, id, ok, updated = std::move(updated)] {
            writing_words_ = false;
            if (ok) {
                persona_ = updated;
                send_state();
            }
            if (!id.empty())
                send({{"correctionId", id},
                      {"saved", ok},
                      {"correctionError", ok ? "" : "纠错已保存，词典更新失败。"}});
            else
                toast(ok ? "词典已更新" : "词典更新失败，请重试。");
        };
    });
}

void MainWindow::correct(std::string args, const std::string& action) {
    auto id = field(args);
    auto fail = [&](const std::string& error) { send({{"correctionId", id}, {"correctionError", error}}); };
    auto it = std::find_if(history_.begin(), history_.end(), [&](const auto& e) { return e.id == id; });
    if (it == history_.end() || id.empty()) return fail("记录已变化，请重新打开。");
    std::string remember, wrong, right;
    if (action == "correct") {
        remember = field(args);
        wrong = field(args);
        right = field(args);
        if (remember != "0" && remember != "1") return fail("记忆选项无效。");
        auto invalid = [](const std::string& s) {
            return s.empty() || count_utf8_chars(s) > 80 || s.find_first_of("\r\n\t,:") != s.npos ||
                   s.find("、") != s.npos || s.find("，") != s.npos || s.find("=>") != s.npos ||
                   s.find("->") != s.npos || s.find("→") != s.npos;
        };
        if ((!wrong.empty() || !right.empty()) && (invalid(wrong) || invalid(right) || wrong == right))
            return fail("请检查原词和正确写法。");
    }
    if (action != "clear-asr" && (args.find_first_not_of(" \t\r\n") == args.npos || count_utf8_chars(args) > 32000))
        return fail("请输入 1 至 32000 个字符。");
    if (action == "correct-asr" || action == "clear-asr") {
        if (action == "correct-asr" && (!recording_seconds(id) || it->raw_text.empty()))
            return fail("缺少录音或识别原文，无法保存逐字稿。");
        // Keep the verbatim label out of the displayed output, dictionary and polish memory.
        auto previous = it->asr_corrected_text;
        it->asr_corrected_text = action == "clear-asr" ? "" : decode_history_text(encode_history_text(args));
        if (!save_history_file(history_)) {
            it->asr_corrected_text = std::move(previous);
            return fail("保存逐字稿失败。");
        }
        send_history();
        return send({{"correctionId", id}, {"saved", true}});
    }
    if (action == "repolish") {
        if (!cfg_->polish || !polishing_) return fail("请检查润色服务。");
        run([this, url = cfg_->server_url, id, args = std::move(args)] {
            std::string text;
            bool ok = repolish_text_on_server(url, args, text);
            return [this, id, ok, text = std::move(text)] {
                send({{"correctionId", id},
                      {"preview", text},
                      {"correctionError", ok ? "" : "未获得可靠的润色结果，已保留原文。"}});
            };
        });
        return;
    }
    auto edits = read_corrections();
    HistoryEntry before = *it;
    if (it->raw_text.empty()) it->raw_text = it->text;
    auto found = edits.find(id);
    std::string first =
        found != edits.end() && found->second.raw == it->raw_text ? found->second.polished : it->text;
    it->text = args;
    if (!save_history_file(history_)) {
        *it = before;
        return fail("保存历史记录失败。");
    }
    if (!save_correction({id, it->raw_text, first, args, it->language, remember == "1"})) {
        *it = before;
        save_history_file(history_);
        return fail("无法保存纠错，请检查本机数据目录。");
    }
    send_history();
    if (before.text != args && append_correction_dataset(it->raw_text, first, args, it->language).empty())
        toast("纠错已保存，但训练样本未写入。");
    if (!wrong.empty()) {
        auto rule = wrong + " => " + right;
        if (("\n" + persona_.keywords + "\n").find("\n" + rule + "\n") == std::string::npos)
            return save_words(rule + "\n" + persona_.keywords, id);
    }
    send({{"correctionId", id}, {"saved", true}});
}

void MainWindow::remove_entry(const std::string& id) {
    if (id.empty() || std::none_of(history_.begin(), history_.end(), [&](const auto& e) { return e.id == id; })) return;
    if (id == playing_id_) stop_playback();
    auto* dialog =
        gtk_message_dialog_new(GTK_WINDOW(window_), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                               GTK_BUTTONS_OK_CANCEL, "删除这条历史、录音、润色对比及训练目录中的对应样本？独立的纠错日志和个人记忆会保留。");
    bool yes = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK;
    gtk_widget_destroy(dialog);
    if (!yes) return;
    auto updated = history_;
    std::erase_if(updated, [&](const auto& row) { return row.id == id; });
    if (!save_history_file(updated)) return toast("删除失败。");
    history_ = std::move(updated);
    const bool local_removed = remove_polish_comparison(id);
    const bool teacher_removed = remove_polish_comparison(id, ComparisonSource::Teacher);
    const bool replay_removed = remove_polish_comparison(id, ComparisonSource::Replay);
    if (!local_removed || !teacher_removed || !replay_removed) toast("记录已删除，润色对比未能清理。");
    if (!remove_recording(id)) toast("记录已删除，关联录音未能清理，请检查本地数据目录。");
    send_history();
}

void MainWindow::import_wav(bool sample) {
    std::string path;
    if (!sample) {
        auto* dialog =
            gtk_file_chooser_dialog_new("导入 WAV 音频", GTK_WINDOW(window_), GTK_FILE_CHOOSER_ACTION_OPEN,
                                        "取消", GTK_RESPONSE_CANCEL, "导入", GTK_RESPONSE_ACCEPT, nullptr);
        auto* filter = gtk_file_filter_new();
        gtk_file_filter_add_pattern(filter, "*.[wW][aA][vV]");
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);
        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
            gchar* value = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
            if (value) path = value;
            g_free(value);
        }
        gtk_widget_destroy(dialog);
        if (path.empty()) return;
    }
    stop_playback();
    std::vector<int16_t> pcm;
    std::string error;
    if (!read_wav(path, pcm, error)) return toast(error);
    import_(std::move(pcm));
}

void MainWindow::change_setting(const std::string& key, size_t index) {
    {
        std::lock_guard<std::mutex> lock(*cfg_mtx_);
        auto& c = *cfg_;
        if (key == "device" && index < devices_.size()) {
            c.backend = devices_[index].backend;
            c.device = devices_[index].id;
            ++menu_revision_;
        } else if (key == "key" && index < keys.size())
            c.hotkey = keys[index];
        else if (key == "language" && index < languages.size())
            c.language = languages[index];
        else if (key == "soundTheme" && index < themes_.size())
            c.sound_theme = themes_[index];
        else if (key == "saveAudio")
            c.save_audio = index;
        else if (key == "sound")
            c.sound_cue = index;
        else if (key == "hold")
            c.mode = index ? "ptt" : "toggle";
        else if (key == "mini")
            c.pinned = index;
        else if (key == "insert")
            c.no_paste = !index;
        else if (key == "restoreClipboard")
            c.restore_clipboard = index;
        else if (key == "gpu" && managed(c))
            c.gpu = index;
        else if (key == "polish")
            c.polish = index;
        else
            return;
        save_config_file(c);
    }
    if (key == "mini") hud_->pin(cfg_->pinned, on_toggle_record_);
    if (key == "key" || key == "hold") on_hotkey_changed_();
    if ((key == "gpu" || key == "polish") && managed(*cfg_)) return command("restart");
    send_state();
}

void MainWindow::command(const std::string& command_text) {
    auto args = command_text;
    auto key = field(args);
    if (key == "ready") {
        ready_ = true;
        send_state();
        send_history();
    } else if (key == "tray")
        gtk_widget_hide(window_);
    else if (key == "quit")
        gtk_main_quit();
    else if (key == "toggle")
        on_toggle_record_();
    else if (key == "file" || key == "sample")
        import_wav(key == "sample");
    else if (key == "play")
        toggle_playback(args);
    else if (key == "stop-playback")
        stop_playback();
    else if (key == "words")
        save_words(args);
    else if (key == "refresh")
        populate_audio_devices_async();
    else if (key == "preview-start" || key == "preview-stop") {
        if (!recording(state_))
            play_sound_cue(key == "preview-start" ? SoundCue::Start : SoundCue::Stop, cfg_->sound_theme);
    } else if (key == "copy" || key == "copy-comparison" || key == "copy-teacher" ||
               key == "copy-replay" || key == "copy-raw" || key == "copy-transcript" || key == "copy-first") {
        for (const auto& e : history_)
            if (e.id == args) {
                std::string text = e.text;
                if (key == "copy-raw") text = e.raw_text;
                else if (key == "copy-transcript") text = e.asr_corrected_text;
                else if (key == "copy-first") {
                    const auto edits = read_corrections();
                    auto found = edits.find(e.id);
                    if (found != edits.end() && found->second.raw == e.raw_text) text = found->second.polished;
                } else if (key != "copy") {
                    auto source = key == "copy-teacher" ? ComparisonSource::Teacher :
                                  key == "copy-replay" ? ComparisonSource::Replay : ComparisonSource::Local;
                    auto preview = read_polish_comparison(e.id, source == ComparisonSource::Replay ?
                                                          e.raw_text : e.asr_corrected_text, source);
                    if (preview.is_null()) return toast("对比内容已变化，请重新查看。");
                    text = preview.at("text").get<std::string>();
                }
                if (text.empty()) return toast("没有可复制的文本。");
                auto* clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
                gtk_clipboard_set_text(clipboard, text.c_str(), -1);
                gtk_clipboard_store(clipboard);
                toast("已复制");
                break;
            }
    } else if (key == "delete")
        remove_entry(args);
    else if (key == "repolish" || key == "correct" || key == "correct-asr" || key == "clear-asr")
        correct(std::move(args), key);
    else if (key == "training")
        sync_training(true);
    else if (key == "folder") {
        auto path = data_directory();
        g_mkdir_with_parents(path.c_str(), 0700);
        if (!open_directory(window_, path)) toast("无法打开数据目录。");
    } else if (key == "export") {
        auto* dialog =
            gtk_file_chooser_dialog_new("导出记录", GTK_WINDOW(window_), GTK_FILE_CHOOSER_ACTION_SAVE, "取消",
                                        GTK_RESPONSE_CANCEL, "导出", GTK_RESPONSE_ACCEPT, nullptr);
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), "Typevoice.md");
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
            gchar* name = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
            toast(name && export_history_markdown(history_, name) ? "已导出" : "导出失败");
            g_free(name);
        }
        gtk_widget_destroy(dialog);
    } else if (key == "resources" && !monitoring_) {
        monitoring_ = true;
        run([this, server = server_pid_, polisher = polish_pid_] {
            auto usage = resource_usage(server, polisher);
            return [this, usage] {
                monitoring_ = false;
                send({{"resources", usage}});
            };
        });
    } else if (key == "restart" && managed(*cfg_)) {
        online_ = checked_ = polishing_ = persona_loaded_ = false;
        backend_.clear();
        send_state();
        restart_();
    } else {
        size_t index = 0;
        auto result = std::from_chars(args.data(), args.data() + args.size(), index);
        if (result.ec == std::errc{} && result.ptr == args.data() + args.size()) change_setting(key, index);
    }
}
} // namespace typevoice
