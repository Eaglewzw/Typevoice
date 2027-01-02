#include "typevoice_core.h"
#include "../common/history_text.h"
#include "../common/json_string.h"

#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <alsa/asoundlib.h>
#include <curl/curl.h>
#include <fcntl.h>
#include <pulse/error.h>
#include <pulse/simple.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace typevoice {

namespace {

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string to_lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string config_file_path() {
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.config/qwen3-typeless/config") : "";
}

std::string history_file_path() {
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.local/share/typevoice/history.tsv") : "";
}

std::string lock_file_path() {
    const char* runtime_dir = std::getenv("XDG_RUNTIME_DIR");
    return runtime_dir
        ? (std::string(runtime_dir) + "/qwen3-typeless.lock")
        : ("/tmp/qwen3-typeless-" + std::to_string(getuid()) + ".lock");
}

void ensure_parent_dir(const std::string& file_path) {
    size_t slash = file_path.rfind('/');
    if (slash == std::string::npos) return;
    std::string dir = file_path.substr(0, slash);
    std::string cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur.push_back(dir[i]);
        if (dir[i] == '/' && cur.size() > 1) {
            mkdir(cur.c_str(), 0755);
        }
    }
    mkdir(dir.c_str(), 0755);
}

size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

std::string extract_json_number(const std::string& json, const std::string& key) {
    const std::string key_pat = "\"" + key + "\"";
    size_t pos = json.find(key_pat);
    if (pos == std::string::npos) return "";
    pos += key_pat.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    if (pos >= json.size() || json[pos] != ':') return "";
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    size_t end = json.find_first_of(",} \t\r\n", pos);
    if (end == std::string::npos) end = json.size();
    return json.substr(pos, end - pos);
}

bool is_focused_window_terminal(Display* dpy) {
    Window focus = None;
    int revert = 0;
    XGetInputFocus(dpy, &focus, &revert);
    if (focus == None || focus == PointerRoot) return false;

    Window cur = focus;
    for (int depth = 0; depth < 8 && cur != None; ++depth) {
        XClassHint hint{};
        if (XGetClassHint(dpy, cur, &hint)) {
            std::string cls = to_lower(hint.res_class ? hint.res_class : "");
            std::string name = to_lower(hint.res_name ? hint.res_name : "");
            if (hint.res_class) XFree(hint.res_class);
            if (hint.res_name) XFree(hint.res_name);

            static const char* const kTerminals[] = {
                "terminal", "kitty", "alacritty", "konsole", "wezterm",
                "xterm", "urxvt", "tilix", "terminator", "foot", "st-256color",
                "tmux", "warp", "ghostty", "sakura", "guake", "yakuake",
            };
            for (const char* t : kTerminals) {
                if (cls.find(t) != std::string::npos || name.find(t) != std::string::npos) {
                    return true;
                }
            }
            return false;
        }
        Window root = None, parent = None;
        Window* children = nullptr;
        unsigned int nchildren = 0;
        if (!XQueryTree(dpy, cur, &root, &parent, &children, &nchildren)) break;
        if (children) XFree(children);
        if (parent == root || parent == None) break;
        cur = parent;
    }
    return false;
}

std::vector<KeyCode> resolve_hotkey_codes(Display* dpy, const std::string& hotkey) {
    std::vector<KeySym> syms;
    std::string hk = to_lower(hotkey);
    if (hk == "ralt" || hk == "right_alt") {
        syms = {XK_Alt_R, XK_ISO_Level3_Shift};
    } else if (hk == "lalt") {
        syms = {XK_Alt_L};
    } else if (hk == "alt") {
        syms = {XK_Alt_L, XK_Alt_R, XK_ISO_Level3_Shift};
    } else if (hk == "rctrl" || hk == "right_ctrl") {
        syms = {XK_Control_R};
    } else if (hk == "f9") {
        syms = {XK_F9};
    } else if (hk == "f8") {
        syms = {XK_F8};
    } else if (hk == "super_r" || hk == "rsuper") {
        syms = {XK_Super_R};
    } else if (hk == "caps" || hk == "capslock") {
        syms = {XK_Caps_Lock};
    } else {
        KeySym ks = XStringToKeysym(hotkey.c_str());
        if (ks != NoSymbol) syms.push_back(ks);
    }

    std::vector<KeyCode> codes;
    for (KeySym ks : syms) {
        KeyCode kc = XKeysymToKeycode(dpy, ks);
        if (kc != 0 && std::find(codes.begin(), codes.end(), kc) == codes.end()) {
            codes.push_back(kc);
        }
    }
    return codes;
}

bool is_any_keycode_physically_down(Display* dpy, const std::vector<KeyCode>& codes) {
    char keys[32] = {};
    XQueryKeymap(dpy, keys);
    for (KeyCode kc : codes) {
        if ((keys[kc / 8] & (1 << (kc % 8))) != 0) return true;
    }
    return false;
}

}  // namespace

// --- Utility & Config / History persistence ---

std::string current_time_str() {
    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_r(&now, &tm_now);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm_now);
    return buf;
}

std::string current_date_str() {
    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_r(&now, &tm_now);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm_now);
    return buf;
}

std::string unique_entry_id() {
    static std::atomic<int64_t> last_id{0};
    int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    int64_t prev = last_id.load(std::memory_order_relaxed);
    while (true) {
        int64_t next = (now_ms > prev) ? now_ms : (prev + 1);
        if (last_id.compare_exchange_weak(prev, next, std::memory_order_relaxed)) {
            return std::to_string(next);
        }
    }
}

int count_utf8_chars(const std::string& utf8) {
    int count = 0;
    for (unsigned char c : utf8) {
        if ((c & 0xC0) != 0x80) {
            ++count;
        }
    }
    return count;
}

void load_config_file(Config& cfg) {
    std::string path = config_file_path();
    if (path.empty()) return;
    std::ifstream f(path);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        std::string v = trim(line.substr(eq + 1));
        if (k == "backend") cfg.backend = v;
        else if (k == "device") cfg.device = v;
        else if (k == "server_url") cfg.server_url = v;
        else if (k == "hotkey") cfg.hotkey = v;
        else if (k == "mode") cfg.mode = v;
        else if (k == "language") cfg.language = v;
        else if (k == "polish") cfg.polish = (v == "1" || v == "true");
        else if (k == "restore_clipboard") cfg.restore_clipboard = (v == "1" || v == "true");
        else if (k == "no_paste") cfg.no_paste = (v == "1" || v == "true");
        else if (k == "start_hidden") cfg.start_hidden = (v == "1" || v == "true");
        else if (k == "save_audio") cfg.save_audio = (v == "1" || v == "true");
        else if (k == "sound_theme") cfg.sound_theme = v;
        else if (k == "pinned") cfg.pinned = (v == "1" || v == "true");
        else if (k == "gpu") cfg.gpu = (v == "1" || v == "true");
        else if (k == "sound_cue") cfg.sound_cue = (v == "1" || v == "true");
    }
}

void save_config_file(const Config& cfg) {
    std::string path = config_file_path();
    if (path.empty()) return;
    ensure_parent_dir(path);
    std::ofstream f(path);
    if (!f) return;
    f << "# Typevoice configuration\n"
      << "hotkey=" << cfg.hotkey << "\n"
      << "mode=" << cfg.mode << "\n"
      << "backend=" << cfg.backend << "\n"
      << "device=" << cfg.device << "\n"
      << "server_url=" << cfg.server_url << "\n"
      << "language=" << cfg.language << "\n"
      << "polish=" << (cfg.polish ? "true" : "false") << "\n"
      << "restore_clipboard=" << (cfg.restore_clipboard ? "true" : "false") << "\n"
      << "start_hidden=" << (cfg.start_hidden ? "true" : "false") << "\n"
      << "no_paste=" << (cfg.no_paste ? "true" : "false") << "\n"
      << "save_audio=" << (cfg.save_audio ? "true" : "false") << "\n"
      << "sound_theme=" << sanitize_tsv_field(cfg.sound_theme) << "\n"
      << "pinned=" << (cfg.pinned ? "true" : "false") << "\n"
      << "gpu=" << (cfg.gpu ? "true" : "false") << "\n"
      << "sound_cue=" << (cfg.sound_cue ? "true" : "false") << "\n";
}

std::vector<HistoryEntry> load_history_file() {
    std::vector<HistoryEntry> items;
    std::string path = history_file_path();
    if (path.empty()) return items;
    std::ifstream f(path);
    if (!f) return items;

    std::string line;
    size_t legacy_idx = 0;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        std::vector<size_t> tabs;
        size_t pos = 0;
        while (tabs.size() < 8) {
            size_t t = line.find('\t', pos);
            if (t == std::string::npos) break;
            tabs.push_back(t);
            pos = t + 1;
        }

        if (tabs.size() >= 6) {
            // Original seven fields, then optional polish status and confirmed transcript.
            HistoryEntry e;
            e.id = line.substr(0, tabs[0]);
            e.date = line.substr(tabs[0] + 1, tabs[1] - tabs[0] - 1);
            e.timestamp = line.substr(tabs[1] + 1, tabs[2] - tabs[1] - 1);
            e.language = line.substr(tabs[2] + 1, tabs[3] - tabs[2] - 1);
            e.latency_ms = line.substr(tabs[3] + 1, tabs[4] - tabs[3] - 1);
            e.text = decode_history_text(line.substr(tabs[4] + 1, tabs[5] - tabs[4] - 1));
            e.raw_text = decode_history_text(line.substr(tabs[5]+1, tabs.size() > 6 ? tabs[6]-tabs[5]-1 : std::string::npos));
            if (tabs.size() > 6)
                e.polish_status = line.substr(tabs[6]+1, tabs.size() > 7 ? tabs[7]-tabs[6]-1 : std::string::npos);
            if (tabs.size() > 7) e.asr_corrected_text = decode_history_text(line.substr(tabs[7]+1));
            if (e.id.empty()) e.id = "entry-" + std::to_string(++legacy_idx);
            items.push_back(std::move(e));
        } else if (tabs.size() >= 5) {
            // 6-field format: id, date, timestamp, language, latency_ms, text
            HistoryEntry e;
            e.id = line.substr(0, tabs[0]);
            e.date = line.substr(tabs[0] + 1, tabs[1] - tabs[0] - 1);
            e.timestamp = line.substr(tabs[1] + 1, tabs[2] - tabs[1] - 1);
            e.language = line.substr(tabs[2] + 1, tabs[3] - tabs[2] - 1);
            e.latency_ms = line.substr(tabs[3] + 1, tabs[4] - tabs[3] - 1);
            e.text = line.substr(tabs[4] + 1);
            if (e.id.empty()) e.id = "entry-" + std::to_string(++legacy_idx);
            items.push_back(std::move(e));
        } else if (tabs.size() >= 3) {
            // Legacy 4-field format: timestamp, language, latency_ms, text
            HistoryEntry e;
            e.id = "legacy-" + std::to_string(++legacy_idx);
            e.date = "";
            e.timestamp = line.substr(0, tabs[0]);
            e.language = line.substr(tabs[0] + 1, tabs[1] - tabs[0] - 1);
            e.latency_ms = line.substr(tabs[1] + 1, tabs[2] - tabs[1] - 1);
            e.text = line.substr(tabs[2] + 1);
            items.push_back(std::move(e));
        }
    }
    return items;
}

static bool write_history_row(int fd, const HistoryEntry& entry) {
    std::ostringstream f;
    f << sanitize_tsv_field(entry.id) << '\t'
      << sanitize_tsv_field(entry.date) << '\t'
      << sanitize_tsv_field(entry.timestamp) << '\t'
      << sanitize_tsv_field(entry.language) << '\t'
      << sanitize_tsv_field(entry.latency_ms) << '\t'
      << encode_history_text(entry.text) << '\t'
      << encode_history_text(entry.raw_text) << '\t'
      << sanitize_tsv_field(entry.polish_status);
    if (!entry.asr_corrected_text.empty()) f << '\t' << encode_history_text(entry.asr_corrected_text);
    f << '\n';
    const auto row = std::move(f).str();
    return write(fd, row.data(), row.size()) == static_cast<ssize_t>(row.size());
}

bool save_history_file(const std::vector<HistoryEntry>& entries) {
    auto path = history_file_path();
    if (path.empty()) return false;
    ensure_parent_dir(path);
    auto temp = path + ".XXXXXX";
    int fd = mkstemp(temp.data()); // private even when started outside the user service
    if (fd < 0) return false;
    bool ok = std::all_of(entries.begin(), entries.end(), [fd](const auto& e) { return write_history_row(fd, e); });
    if (close(fd) == 0 && ok && rename(temp.c_str(), path.c_str()) == 0) return true;
    unlink(temp.c_str());
    return false;
}

bool append_history_file(const HistoryEntry& entry) {
    auto path = history_file_path();
    if (path.empty()) return false;
    ensure_parent_dir(path);
    int fd = open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = write_history_row(fd, entry);
    return close(fd) == 0 && ok;
}

bool export_history_markdown(const std::vector<HistoryEntry>& entries, const std::string& path) {
    if (path.empty()) return false;
    ensure_parent_dir(path);
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;

    UsageStats stats = compute_stats(entries);
    f << "# Typevoice Dictation History\n\n";
    f << "- **Exported:** " << current_date_str() << " " << current_time_str() << "\n";
    f << "- **Total Sessions:** " << stats.total_sessions << "\n";
    f << "- **Total Characters:** " << stats.total_chars << "\n";
    f << "- **Average Latency:** " << std::fixed << std::setprecision(1)
      << stats.avg_latency_ms << " ms\n\n";
    f << "---\n\n";

    std::string last_date;
    for (const auto& e : entries) {
        const std::string& d = e.date.empty() ? std::string("Unknown Date") : e.date;
        if (d != last_date) {
            f << "## " << d << "\n\n";
            last_date = d;
        }
        f << "- **" << e.timestamp << "**";
        if (!e.language.empty() || !e.latency_ms.empty()) {
            f << " (";
            if (!e.language.empty()) f << e.language;
            if (!e.language.empty() && !e.latency_ms.empty()) f << ", ";
            if (!e.latency_ms.empty()) f << e.latency_ms << " ms";
            f << ")";
        }
        f << ": " << e.text << "\n";
    }
    return f.good();
}

UsageStats compute_stats(const std::vector<HistoryEntry>& entries) {
    UsageStats stats;
    stats.total_sessions = static_cast<int>(entries.size());
    double latency_sum = 0.0;
    int latency_count = 0;

    for (const auto& e : entries) {
        stats.total_chars += count_utf8_chars(e.text);
        if (!e.latency_ms.empty()) {
            try {
                double v = std::stod(e.latency_ms);
                if (std::isfinite(v) && v >= 0.0) {
                    latency_sum += v;
                    ++latency_count;
                }
            } catch (...) {
                // Ignore non-numeric latency values
            }
        }
    }
    if (latency_count > 0) {
        stats.avg_latency_ms = latency_sum / static_cast<double>(latency_count);
    }
    return stats;
}

// --- Audio device enumeration (PulseAudio + ALSA) ---

std::vector<AudioDeviceInfo> list_audio_devices() {
    std::vector<AudioDeviceInfo> devices;
    devices.push_back({"pulse", "", "系统默认麦克风 (PulseAudio)"});

    // PulseAudio sources via pactl
    if (FILE* pipe = popen("pactl list short sources 2>/dev/null", "r")) {
        char buf[1024];
        while (std::fgets(buf, sizeof(buf), pipe)) {
            std::string line = trim(buf);
            if (line.empty()) continue;
            size_t t1 = line.find('\t');
            if (t1 == std::string::npos) continue;
            size_t t2 = line.find('\t', t1 + 1);
            std::string name = (t2 == std::string::npos)
                ? trim(line.substr(t1 + 1))
                : trim(line.substr(t1 + 1, t2 - t1 - 1));
            if (name.empty()) continue;
            if (name.find(".monitor") != std::string::npos) continue;
            devices.push_back({"pulse", name, "PulseAudio: " + name});
        }
        pclose(pipe);
    }

    // ALSA capture devices via snd_card_next / snd_ctl_open / snd_ctl_pcm_next_device
    int card = -1;
    while (snd_card_next(&card) >= 0 && card >= 0) {
        std::string ctl_name = "hw:" + std::to_string(card);
        snd_ctl_t* ctl = nullptr;
        if (snd_ctl_open(&ctl, ctl_name.c_str(), 0) < 0 || !ctl) {
            continue;
        }

        snd_ctl_card_info_t* card_info = nullptr;
        snd_ctl_card_info_alloca(&card_info);
        std::string card_name = "Card " + std::to_string(card);
        if (snd_ctl_card_info(ctl, card_info) >= 0) {
            const char* name = snd_ctl_card_info_get_name(card_info);
            if (name && name[0] != '\0') {
                card_name = name;
            }
        }

        int dev = -1;
        while (snd_ctl_pcm_next_device(ctl, &dev) >= 0 && dev >= 0) {
            snd_pcm_info_t* pcm_info = nullptr;
            snd_pcm_info_alloca(&pcm_info);
            snd_pcm_info_set_device(pcm_info, static_cast<unsigned int>(dev));
            snd_pcm_info_set_subdevice(pcm_info, 0);
            snd_pcm_info_set_stream(pcm_info, SND_PCM_STREAM_CAPTURE);
            if (snd_ctl_pcm_info(ctl, pcm_info) >= 0) {
                std::string id = "plughw:" + std::to_string(card) + "," + std::to_string(dev);
                std::string label = "ALSA: " + card_name + " (" + id + ")";
                devices.push_back({"alsa", id, label});
            }
        }

        snd_ctl_close(ctl);
    }

    return devices;
}

// --- HTTP ASR server communication ---

bool check_server_health(const std::string& transcribe_url, std::string* response) {
    std::string health_url = transcribe_url;
    size_t pos = health_url.rfind("/transcribe");
    if (pos != std::string::npos) {
        health_url.replace(pos, std::strlen("/transcribe"), "/health");
    }
    CURL* curl = curl_easy_init();
    if (!curl) return false;
    std::string resp;
    curl_easy_setopt(curl, CURLOPT_URL, health_url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 2L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
    CURLcode res = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(curl);
    if (response) *response = resp;
    return res == CURLE_OK && code == 200 &&
           (resp.find("\"model_loaded\":true") != std::string::npos || resp.find("\"status\":\"ok\"") != std::string::npos);
}

bool post_pcm_to_server(const Config& cfg,
                        const std::vector<int16_t>& pcm,
                        std::string& out_text,
                        std::string& out_language,
                        std::string& out_latency_ms,
                        const std::string& active_app,
                        std::string* out_raw_text, std::string* polish_status) {
    out_text.clear();
    out_language.clear();
    out_latency_ms.clear();

    CURL* curl = curl_easy_init();
    if (!curl) return false;

    std::string url = cfg.server_url + "?sample_rate=" + std::to_string(kSampleRate)
                    + "&polish=" + (cfg.polish ? "true" : "false");
    if (!cfg.language.empty()) {
        char* escaped = curl_easy_escape(curl, cfg.language.c_str(),
                                         static_cast<int>(cfg.language.size()));
        if (escaped) {
            url += "&language=";
            url += escaped;
            curl_free(escaped);
        } else {
            url += "&language=" + cfg.language;
        }
    }
    if (!active_app.empty()) {
        char* escaped = curl_easy_escape(curl, active_app.c_str(),
                                         static_cast<int>(active_app.size()));
        if (escaped) {
            url += "&app=";
            url += escaped;
            curl_free(escaped);
        }
    }

    std::string response;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, pcm.data());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE,
                     static_cast<long>(pcm.size() * sizeof(int16_t)));
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 300L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);

    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/octet-stream");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK || http_code != 200) {
        std::cerr << "[Typevoice] ASR request failed: "
                  << (res != CURLE_OK ? curl_easy_strerror(res)
                                      : ("HTTP " + std::to_string(http_code)))
                  << std::endl;
        return false;
    }

    out_text = extract_json_string_field(response, "text");
    out_language = extract_json_string_field(response, "language");
    out_latency_ms = extract_json_number(response, "elapsed_ms");
    if (polish_status) *polish_status = extract_json_string_field(response, "polish_status");
    if (out_raw_text) {
        *out_raw_text = extract_json_string_field(response, "raw_text");
    }
    return true;
}

namespace {

std::string replace_endpoint(const std::string& transcribe_url, const std::string& endpoint) {
    std::string url = transcribe_url;
    size_t pos = url.rfind("/transcribe");
    if (pos != std::string::npos) {
        url.replace(pos, std::strlen("/transcribe"), endpoint);
    } else {
        url += endpoint;
    }
    return url;
}

void parse_persona_json(const std::string& resp, PersonaState& out) {
    out.auto_learn = (resp.find("\"auto_learn\":false") == std::string::npos);
    out.keywords = extract_json_string_field(resp, "keywords");
    out.auto_keywords = extract_json_string_field(resp, "auto_keywords");
    out.style_profile = extract_json_string_field(resp, "style_profile");
    out.app_rules = extract_json_string_field(resp, "app_rules");
    std::string cnt = extract_json_number(resp, "history_count");
    out.history_count = cnt.empty() ? 0 : std::atoi(cnt.c_str());
}

}  // namespace

bool fetch_persona(const std::string& transcribe_url, PersonaState& out) {
    CURL* curl = curl_easy_init();
    if (!curl) return false;
    std::string url = replace_endpoint(transcribe_url, "/persona");
    std::string resp;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 3L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
    CURLcode res = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(curl);
    if (res != CURLE_OK || code != 200) return false;
    parse_persona_json(resp, out);
    return true;
}

bool update_persona(const std::string& transcribe_url, const PersonaState& in, PersonaState& out) {
    CURL* curl = curl_easy_init();
    if (!curl) return false;
    std::string url = replace_endpoint(transcribe_url, "/persona");
    std::string payload = std::string("{\"auto_learn\":") + (in.auto_learn ? "true" : "false")
                        + ",\"keywords\":\"" + json_escape(in.keywords)
                        + "\",\"style_profile\":\"" + json_escape(in.style_profile)
                        + "\",\"app_rules\":\"" + json_escape(in.app_rules) + "\"}";
    std::string resp;
    struct curl_slist* headers = curl_slist_append(nullptr, "Content-Type: application/json");
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
    CURLcode res = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (res != CURLE_OK || code != 200) return false;
    parse_persona_json(resp, out);
    return true;
}

bool repolish_text_on_server(const std::string& transcribe_url,
                             const std::string& input_text,
                             std::string& out_polished) {
    CURL* curl = curl_easy_init();
    if (!curl) return false;
    std::string url = replace_endpoint(transcribe_url, "/repolish");
    std::string payload = std::string("{\"text\":\"") + json_escape(input_text) + "\"}";
    std::string resp;
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 95L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);

    CURLcode res = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (res != CURLE_OK || code != 200) return false;
    std::string cleaned = extract_json_string_field(resp, "text");
    if (cleaned.empty() || resp.find("\"polish_applied\":false") != std::string::npos) return false;
    out_polished = std::move(cleaned);
    return true;
}

std::string append_correction_dataset(const std::string& raw_text,
                                      const std::string& polished_text,
                                      const std::string& corrected_text,
                                      const std::string& language) {
    if (corrected_text.empty()) return "";

    std::string dir;
    const char* home = std::getenv("HOME");
    if (const char* custom = std::getenv("TYPEVOICE_CORRECTIONS_DIR"); custom && *custom) {
        dir = custom;
    } else if (home) {
        auto project = std::string(home) + "/Python/Qwen3-ASR/TypevoiceDesktop";
        dir = access(project.c_str(), W_OK) == 0 ? project + "/data/corrections"
              : std::string(home) + "/.local/share/typevoice/corrections";
    } else return "";

    std::string path = dir + "/corrections.jsonl";
    ensure_parent_dir(path);

    std::string src_input = raw_text.empty() ? polished_text : raw_text;
    std::string ts = current_date_str() + " " + current_time_str();
    std::string line = std::string("{\"id\":\"") + json_escape(unique_entry_id())
        + "\",\"timestamp\":\"" + json_escape(ts)
        + "\",\"language\":\"" + json_escape(language)
        + "\",\"raw_text\":\"" + json_escape(raw_text)
        + "\",\"polished_text\":\"" + json_escape(polished_text)
        + "\",\"corrected_text\":\"" + json_escape(corrected_text)
        + "\",\"messages\":[{\"role\":\"user\",\"content\":\"" + json_escape(src_input)
        + "\"},{\"role\":\"assistant\",\"content\":\"" + json_escape(corrected_text)
        + "\"}]}\n";

    std::ofstream f(path, std::ios::app);
    if (!f) return "";
    f << line;
    f.flush();
    return f.good() ? path : "";
}

// --- X11 paste, active app detection & single-instance lock ---

std::string get_active_app_name() {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return "";
    Window focus = None;
    int revert_to = 0;
    XGetInputFocus(dpy, &focus, &revert_to);
    std::string result;
    Window cur = focus;
    while (cur != None && cur != PointerRoot) {
        XClassHint hint{};
        if (XGetClassHint(dpy, cur, &hint)) {
            std::string cls = hint.res_class ? hint.res_class : "";
            std::string name = hint.res_name ? hint.res_name : "";
            if (hint.res_class) XFree(hint.res_class);
            if (hint.res_name) XFree(hint.res_name);
            result = !cls.empty() ? to_lower(cls) : to_lower(name);
            break;
        }
        Window root = None, parent = None;
        Window* children = nullptr;
        unsigned int nchildren = 0;
        if (!XQueryTree(dpy, cur, &root, &parent, &children, &nchildren)) break;
        if (children) XFree(children);
        if (parent == root || parent == None) break;
        cur = parent;
    }
    XCloseDisplay(dpy);
    return result;
}

void inject_paste_shortcut() {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return;

    bool is_term = is_focused_window_terminal(dpy);
    KeyCode kc_ctrl = XKeysymToKeycode(dpy, XK_Control_L);
    KeyCode kc_shift = XKeysymToKeycode(dpy, XK_Shift_L);
    KeyCode kc_v = XKeysymToKeycode(dpy, XK_v);

    KeyCode kc_ralt = XKeysymToKeycode(dpy, XK_Alt_R);
    if (kc_ralt) XTestFakeKeyEvent(dpy, kc_ralt, False, CurrentTime);

    XTestFakeKeyEvent(dpy, kc_ctrl, True, CurrentTime);
    if (is_term) XTestFakeKeyEvent(dpy, kc_shift, True, CurrentTime);
    XTestFakeKeyEvent(dpy, kc_v, True, CurrentTime);
    XTestFakeKeyEvent(dpy, kc_v, False, CurrentTime);
    if (is_term) XTestFakeKeyEvent(dpy, kc_shift, False, CurrentTime);
    XTestFakeKeyEvent(dpy, kc_ctrl, False, CurrentTime);
    XFlush(dpy);
    XCloseDisplay(dpy);
}

int acquire_single_instance_lock() {
    std::string path = lock_file_path();
    int fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        std::ifstream f(path);
        pid_t pid = 0;
        if (f >> pid && pid > 1) {
            int activation = 0;
            f >> activation;
            kill(pid, activation == SIGUSR2 ? SIGUSR2 : SIGUSR1);
        }
        close(fd);
        return -1;
    }
    std::string pid_str = std::to_string(getpid()) + " " + std::to_string(SIGUSR2) + "\n";
    if (ftruncate(fd, 0) == 0) {
        ssize_t ignored = write(fd, pid_str.c_str(), pid_str.size());
        (void)ignored;
    }
    return fd;
}

// --- AudioRecorder ---

AudioRecorder::~AudioRecorder() {
    stop_and_take();
}

bool AudioRecorder::start(const Config& cfg, std::atomic<float>* live_rms) {
    stop_and_take();
    recording_.store(true);
    live_rms_ = live_rms;
    cfg_ = cfg;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        pcm_.clear();
        pcm_.reserve(static_cast<size_t>(kSampleRate) * 10);
    }
    thread_ = std::thread([this]() { run_loop(); });
    return true;
}

std::vector<int16_t> AudioRecorder::stop_and_take() {
    recording_.store(false);
    if (thread_.joinable()) {
        thread_.join();
    }
    if (live_rms_) live_rms_->store(0.0f);
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<int16_t> out;
    out.swap(pcm_);
    return out;
}

void AudioRecorder::run_loop() {
    std::vector<int16_t> frame(static_cast<size_t>(kFrameSamples));
    const size_t max_samples = static_cast<size_t>(kSampleRate) * kMaxRecordSec;

    if (cfg_.backend == "alsa") {
        snd_pcm_t* handle = nullptr;
        const std::string dev = cfg_.device.empty() ? "default" : cfg_.device;
        int err = snd_pcm_open(&handle, dev.c_str(), SND_PCM_STREAM_CAPTURE, 0);
        if (err < 0) {
            std::cerr << "[ALSA] Cannot open '" << dev << "': " << snd_strerror(err) << std::endl;
            recording_.store(false);
            return;
        }
        err = snd_pcm_set_params(
            handle, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
            1, kSampleRate, 1, 100000);
        if (err < 0) {
            std::cerr << "[ALSA] set_params failed: " << snd_strerror(err) << std::endl;
            snd_pcm_close(handle);
            recording_.store(false);
            return;
        }
        while (recording_.load()) {
            snd_pcm_sframes_t n = snd_pcm_readi(handle, frame.data(), kFrameSamples);
            if (n == -EPIPE) {
                snd_pcm_prepare(handle);
                continue;
            }
            if (n <= 0) break;
            push_frame(frame.data(), static_cast<size_t>(n), max_samples);
        }
        snd_pcm_close(handle);
    } else {
        pa_sample_spec ss{};
        ss.format = PA_SAMPLE_S16LE;
        ss.rate = kSampleRate;
        ss.channels = 1;
        pa_buffer_attr attr{};
        attr.maxlength = static_cast<uint32_t>(-1);
        attr.fragsize = static_cast<uint32_t>(kFrameSamples * sizeof(int16_t));

        int err = 0;
        const char* dev = cfg_.device.empty() ? nullptr : cfg_.device.c_str();
        pa_simple* pa = pa_simple_new(
            nullptr, "typevoice", PA_STREAM_RECORD, dev,
            "dictation", &ss, nullptr, &attr, &err);
        if (!pa) {
            std::cerr << "[PulseAudio] Open failed: " << pa_strerror(err) << std::endl;
            recording_.store(false);
            return;
        }
        while (recording_.load()) {
            if (pa_simple_read(pa, frame.data(), frame.size() * sizeof(int16_t), &err) < 0) {
                break;
            }
            push_frame(frame.data(), frame.size(), max_samples);
        }
        pa_simple_free(pa);
    }
}

void AudioRecorder::push_frame(const int16_t* data, size_t n, size_t max_samples) {
    if (n == 0) return;
    double sum_sq = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double v = static_cast<double>(data[i]) / 32768.0;
        sum_sq += v * v;
    }
    float rms = static_cast<float>(std::sqrt(sum_sq / static_cast<double>(n)));
    if (live_rms_) live_rms_->store(rms);

    std::lock_guard<std::mutex> lk(mtx_);
    if (pcm_.size() + n <= max_samples) {
        pcm_.insert(pcm_.end(), data, data + n);
    }
}

// --- GlobalHotkeyWatcher ---

GlobalHotkeyWatcher::~GlobalHotkeyWatcher() {
    stop();
}

void GlobalHotkeyWatcher::start(Config* cfg,
                                std::mutex* cfg_mtx,
                                std::atomic<bool>* is_recording,
                                Callbacks cbs) {
    stop();
    cfg_ = cfg;
    cfg_mtx_ = cfg_mtx;
    is_recording_ = is_recording;
    cbs_ = std::move(cbs);
    reload_hotkey_.store(false);
    running_.store(true);
    thread_ = std::thread([this]() { thread_main(); });
}

void GlobalHotkeyWatcher::request_reload_hotkey() {
    reload_hotkey_.store(true);
}

void GlobalHotkeyWatcher::stop() {
    running_.store(false);
    if (thread_.joinable()) {
        thread_.join();
    }
}

void GlobalHotkeyWatcher::thread_main() {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        std::cerr << "[Typevoice] Cannot open X11 display." << std::endl;
        running_.store(false);
        return;
    }

    int xi_opcode = 0, event = 0, error = 0;
    if (!XQueryExtension(dpy, "XInputExtension", &xi_opcode, &event, &error)) {
        std::cerr << "[Typevoice] XInput2 extension not available." << std::endl;
        XCloseDisplay(dpy);
        running_.store(false);
        return;
    }

    std::string cur_hotkey;
    if (cfg_ && cfg_mtx_) {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        cur_hotkey = cfg_->hotkey;
    }
    auto target_codes = resolve_hotkey_codes(dpy, cur_hotkey);
    KeyCode esc_code = XKeysymToKeycode(dpy, XK_Escape);

    Window root = DefaultRootWindow(dpy);
    XIEventMask evmask{};
    unsigned char mask_bits[XIMaskLen(XI_LASTEVENT)] = {0};
    evmask.deviceid = XIAllMasterDevices;
    evmask.mask_len = sizeof(mask_bits);
    evmask.mask = mask_bits;
    XISetMask(mask_bits, XI_RawKeyPress);
    XISetMask(mask_bits, XI_RawKeyRelease);
    XISelectEvents(dpy, root, &evmask, 1);
    XSync(dpy, False);

    using Clock = std::chrono::steady_clock;
    bool key_down = false;
    bool chord = false;
    bool hands_free = false;
    auto last_press_time = Clock::time_point{};
    auto last_quick_release_time = Clock::time_point{};

    while (running_.load()) {
        if (reload_hotkey_.exchange(false)) {
            if (cfg_ && cfg_mtx_) {
                std::lock_guard<std::mutex> lk(*cfg_mtx_);
                target_codes = resolve_hotkey_codes(dpy, cfg_->hotkey);
            }
            key_down = false;
            hands_free = false;
        }
        if (XPending(dpy) == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.xcookie.type != GenericEvent || ev.xcookie.extension != xi_opcode) continue;
        if (!XGetEventData(dpy, &ev.xcookie)) continue;

        int evtype = ev.xcookie.evtype;
        auto* raw = static_cast<XIRawEvent*>(ev.xcookie.data);
        KeyCode kc = static_cast<KeyCode>(raw->detail);
        XFreeEventData(dpy, &ev.xcookie);

        bool recording = is_recording_ ? is_recording_->load() : false;

        if (evtype == XI_RawKeyPress && kc == esc_code && recording) {
            hands_free = false;
            key_down = false;
            if (cbs_.on_cancel_recording) cbs_.on_cancel_recording();
            continue;
        }

        bool is_target = std::find(target_codes.begin(), target_codes.end(), kc) != target_codes.end();
        if (!is_target) {
            if (key_down && evtype == XI_RawKeyPress) chord = true;
            continue;
        }

        std::string mode = "toggle";
        if (cfg_ && cfg_mtx_) {
            std::lock_guard<std::mutex> lk(*cfg_mtx_);
            mode = cfg_->mode;
        }
        auto now = Clock::now();

        if (mode == "toggle") {
            if (evtype == XI_RawKeyPress && !key_down) {
                key_down = true;
                chord = false;
            } else if (evtype == XI_RawKeyRelease && key_down) {
                if (is_any_keycode_physically_down(dpy, target_codes)) continue;
                key_down = false;
                if (chord) continue;
                if (!recording && cbs_.on_start_recording) cbs_.on_start_recording(UiState::RecordingHandsFree);
                else if (recording && cbs_.on_stop_recording) cbs_.on_stop_recording();
            }
        } else {
            // PTT + double-tap hands-free mode
            if (evtype == XI_RawKeyPress && !key_down) {
                key_down = true;
                if (hands_free) {
                    hands_free = false;
                    if (cbs_.on_stop_recording) cbs_.on_stop_recording();
                } else {
                    auto since_quick = (last_quick_release_time != Clock::time_point{})
                        ? std::chrono::duration_cast<std::chrono::milliseconds>(
                              now - last_quick_release_time).count()
                        : -1;
                    last_press_time = now;
                    if (since_quick > 0 && since_quick <= kDoubleTapMs) {
                        hands_free = true;
                        if (cbs_.on_start_recording) {
                            cbs_.on_start_recording(UiState::RecordingHandsFree);
                        }
                    } else {
                        if (cbs_.on_start_recording) {
                            cbs_.on_start_recording(UiState::RecordingPTT);
                        }
                    }
                }
            } else if (evtype == XI_RawKeyRelease && key_down) {
                if (is_any_keycode_physically_down(dpy, target_codes)) continue;
                key_down = false;
                if (!hands_free) {
                    auto held_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        now - last_press_time).count();
                    if (held_ms < 260) {
                        last_quick_release_time = now;
                        if (cbs_.on_cancel_recording) cbs_.on_cancel_recording();
                    } else {
                        last_quick_release_time = Clock::time_point{};
                        if (cbs_.on_stop_recording) cbs_.on_stop_recording();
                    }
                }
            }
        }
    }

    XCloseDisplay(dpy);
}

}  // namespace typevoice
