#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <alsa/asoundlib.h>
#include <curl/curl.h>
#include <fcntl.h>
#include <gtk/gtk.h>
#include <pulse/error.h>
#include <pulse/simple.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kSampleRate = 16000;
constexpr int kFrameMs = 30;
constexpr int kFrameSamples = kSampleRate * kFrameMs / 1000;  // 480 samples
constexpr int kMinRecordMs = 200;
constexpr int kMaxRecordSec = 60;
constexpr int kDoubleTapMs = 360;

enum class UiState {
    Hidden,
    RecordingPTT,
    RecordingHandsFree,
    Processing,
    Done,
    Error,
};

struct Config {
    std::string backend = "pulse";  // "pulse" or "alsa"
    std::string device = "";        // e.g. "plughw:2,0" for ALSA USB mic
    std::string server_url = "http://127.0.0.1:8000/transcribe";
    std::string hotkey = "ralt";    // ralt, rctrl, f9, f8, super_r, caps
    std::string mode = "toggle";    // toggle (tap start / tap stop) or ptt (hold to speak)
    std::string language = "";      // empty = auto-detect
    bool polish = true;             // pass polish=true to server
    bool restore_clipboard = true;  // restore previous clipboard after paste
    bool no_paste = false;          // print/history only without auto-pasting
    bool start_hidden = false;      // start with main window hidden (for background autostart)
};

struct HistoryEntry {
    std::string timestamp;
    std::string language;
    std::string latency_ms;
    std::string text;
};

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

std::string current_time_str() {
    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_r(&now, &tm_now);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm_now);
    return buf;
}

std::string config_file_path() {
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.config/qwen3-typeless/config") : "";
}

std::string history_file_path() {
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.local/share/typevoice/history.tsv") : "";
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
      << "no_paste=" << (cfg.no_paste ? "true" : "false") << "\n";
}

void append_history_file(const HistoryEntry& e) {
    std::string path = history_file_path();
    if (path.empty()) return;
    ensure_parent_dir(path);
    std::ofstream f(path, std::ios::app);
    if (!f) return;
    std::string safe = e.text;
    std::replace(safe.begin(), safe.end(), '\t', ' ');
    std::replace(safe.begin(), safe.end(), '\n', ' ');
    f << e.timestamp << "\t" << e.language << "\t" << e.latency_ms << "\t" << safe << "\n";
}

std::vector<HistoryEntry> load_history_file() {
    std::vector<HistoryEntry> items;
    std::string path = history_file_path();
    if (path.empty()) return items;
    std::ifstream f(path);
    if (!f) return items;
    std::string line;
    while (std::getline(f, line)) {
        size_t p1 = line.find('\t');
        if (p1 == std::string::npos) continue;
        size_t p2 = line.find('\t', p1 + 1);
        if (p2 == std::string::npos) continue;
        size_t p3 = line.find('\t', p2 + 1);
        if (p3 == std::string::npos) continue;
        items.push_back({
            line.substr(0, p1),
            line.substr(p1 + 1, p2 - p1 - 1),
            line.substr(p2 + 1, p3 - p2 - 1),
            line.substr(p3 + 1),
        });
    }
    if (items.size() > 50) {
        items.erase(items.begin(), items.end() - 50);
    }
    return items;
}

size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

std::string extract_json_string(const std::string& json, const std::string& key) {
    const std::string pattern = "\"" + key + "\":\"";
    size_t pos = json.find(pattern);
    if (pos == std::string::npos) return "";
    pos += pattern.size();
    std::string result;
    for (size_t i = pos; i < json.size(); ++i) {
        char c = json[i];
        if (c == '\\' && i + 1 < json.size()) {
            char next = json[++i];
            if (next == 'n') result.push_back('\n');
            else if (next == 't') result.push_back('\t');
            else if (next == 'r') result.push_back('\r');
            else if (next == 'u' && i + 4 < json.size()) {
                unsigned int cp = 0;
                try {
                    cp = std::stoul(json.substr(i + 1, 4), nullptr, 16);
                } catch (...) {
                    cp = '?';
                }
                i += 4;
                if (cp < 0x80) {
                    result.push_back(static_cast<char>(cp));
                } else if (cp < 0x800) {
                    result.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    result.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else {
                    result.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    result.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    result.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
            } else {
                result.push_back(next);
            }
        } else if (c == '"') {
            break;
        } else {
            result.push_back(c);
        }
    }
    return result;
}

std::string extract_json_number(const std::string& json, const std::string& key) {
    const std::string pattern = "\"" + key + "\":";
    size_t pos = json.find(pattern);
    if (pos == std::string::npos) return "";
    pos += pattern.size();
    size_t end = json.find_first_of(",}", pos);
    if (end == std::string::npos) return "";
    return json.substr(pos, end - pos);
}

bool check_server_health(const std::string& transcribe_url) {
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
    return res == CURLE_OK && code == 200 && resp.find("\"model_loaded\":true") != std::string::npos;
}

bool post_pcm_to_server(const Config& cfg, const std::vector<int16_t>& pcm, std::string& response) {
    response.clear();
    CURL* curl = curl_easy_init();
    if (!curl) return false;

    std::string url = cfg.server_url + "?sample_rate=" + std::to_string(kSampleRate)
                    + "&polish=" + (cfg.polish ? "true" : "false");
    if (!cfg.language.empty()) {
        url += "&language=" + cfg.language;
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, pcm.data());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(pcm.size() * sizeof(int16_t)));
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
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
                  << (res != CURLE_OK ? curl_easy_strerror(res) : ("HTTP " + std::to_string(http_code)))
                  << std::endl;
        return false;
    }
    return true;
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

            static const char* kTerminals[] = {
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

class AudioRecorder {
public:
    bool start(const Config& cfg, std::atomic<float>* live_rms) {
        stop_and_take();
        recording_.store(true);
        live_rms_ = live_rms;
        cfg_ = cfg;
        pcm_.clear();
        pcm_.reserve(kSampleRate * 10);
        thread_ = std::thread([this]() { run_loop(); });
        return true;
    }

    std::vector<int16_t> stop_and_take() {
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

    bool is_recording() const { return recording_.load(); }

private:
    void run_loop() {
        std::vector<int16_t> frame(kFrameSamples);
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
            attr.fragsize = kFrameSamples * sizeof(int16_t);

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

    void push_frame(const int16_t* data, size_t n, size_t max_samples) {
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

    Config cfg_;
    std::atomic<bool> recording_{false};
    std::atomic<float>* live_rms_ = nullptr;
    std::thread thread_;
    std::mutex mtx_;
    std::vector<int16_t> pcm_;
};

// Sleek Typeless-style bottom-center floating HUD pill
class HudOverlay {
public:
    static constexpr int kWinW = 340;
    static constexpr int kWinH = 68;

    void init() {
        win_ = gtk_window_new(GTK_WINDOW_POPUP);
        gtk_window_set_decorated(GTK_WINDOW(win_), FALSE);
        gtk_window_set_keep_above(GTK_WINDOW(win_), TRUE);
        gtk_window_set_accept_focus(GTK_WINDOW(win_), FALSE);
        gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win_), TRUE);
        gtk_window_set_skip_pager_hint(GTK_WINDOW(win_), TRUE);
        gtk_widget_set_app_paintable(win_, TRUE);
        gtk_widget_set_size_request(win_, kWinW, kWinH);

        GdkScreen* screen = gtk_widget_get_screen(win_);
        GdkVisual* visual = gdk_screen_get_rgba_visual(screen);
        if (visual) {
            gtk_widget_set_visual(win_, visual);
        }

        g_signal_connect(G_OBJECT(win_), "draw", G_CALLBACK(on_draw_cb), this);
        g_timeout_add(33, on_tick_cb, this);
    }

    void set_state(UiState st, const std::string& msg = "") {
        std::lock_guard<std::mutex> lk(mtx_);
        if ((st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) &&
            state_ != UiState::RecordingPTT && state_ != UiState::RecordingHandsFree) {
            rec_start_ = std::chrono::steady_clock::now();
            bars_.fill(0.0f);
        }
        state_ = st;
        status_msg_ = msg;
        if (st == UiState::Done || st == UiState::Error) {
            auto_hide_ticks_ = 36;
        } else {
            auto_hide_ticks_ = 0;
        }
    }

    void set_rms_source(std::atomic<float>* rms) { rms_src_ = rms; }

private:
    static gboolean on_tick_cb(gpointer data) {
        static_cast<HudOverlay*>(data)->tick();
        return G_SOURCE_CONTINUE;
    }

    void tick() {
        UiState st;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (auto_hide_ticks_ > 0) {
                --auto_hide_ticks_;
                if (auto_hide_ticks_ == 0) state_ = UiState::Hidden;
            }
            st = state_;
        }

        if (st == UiState::Hidden) {
            if (gtk_widget_get_visible(win_)) gtk_widget_hide(win_);
            return;
        }

        if (!gtk_widget_get_visible(win_)) {
            reposition();
            gtk_widget_show_all(win_);
        }

        float rms = rms_src_ ? rms_src_->load() : 0.0f;
        float level = std::min(1.0f, std::pow(rms * 16.0f, 0.75f));
        for (size_t i = 0; i + 1 < bars_.size(); ++i) {
            bars_[i] = bars_[i] * 0.35f + bars_[i + 1] * 0.65f;
        }
        bars_.back() = bars_.back() * 0.3f + level * 0.7f;
        phase_ += 0.22;
        gtk_widget_queue_draw(win_);
    }

    void reposition() {
        GdkDisplay* display = gdk_display_get_default();
        GdkMonitor* mon = gdk_display_get_primary_monitor(display);
        if (!mon) mon = gdk_display_get_monitor(display, 0);
        GdkRectangle geom{};
        gdk_monitor_get_geometry(mon, &geom);
        gtk_window_move(GTK_WINDOW(win_), geom.x + (geom.width - kWinW) / 2, geom.y + geom.height - kWinH - 44);
    }

    static gboolean on_draw_cb(GtkWidget* widget, cairo_t* cr, gpointer data) {
        static_cast<HudOverlay*>(data)->draw(widget, cr);
        return FALSE;
    }

    static void draw_rounded_pill(cairo_t* cr, double x, double y, double w, double h) {
        double r = h / 2.0;
        cairo_new_sub_path(cr);
        cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, M_PI / 2);
        cairo_arc(cr, x + r, y + r, r, M_PI / 2, 3 * M_PI / 2);
        cairo_close_path(cr);
    }

    void draw(GtkWidget* widget, cairo_t* cr) {
        const double w = gtk_widget_get_allocated_width(widget);
        const double h = gtk_widget_get_allocated_height(widget);

        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(cr, 0, 0, 0, 0);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

        const double pad_x = 12.0, pad_y = 8.0;
        const double pw = w - pad_x * 2.0, ph = h - pad_y * 2.0;
        const double cy = pad_y + ph / 2.0;

        for (int s = 3; s >= 1; --s) {
            draw_rounded_pill(cr, pad_x - s, pad_y + s * 1.4, pw + s * 2.0, ph);
            cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.10 * (4 - s) / 3.0);
            cairo_fill(cr);
        }

        draw_rounded_pill(cr, pad_x, pad_y, pw, ph);
        cairo_pattern_t* bg = cairo_pattern_create_linear(0, pad_y, 0, pad_y + ph);
        cairo_pattern_add_color_stop_rgba(bg, 0.0, 0.13, 0.13, 0.16, 0.96);
        cairo_pattern_add_color_stop_rgba(bg, 1.0, 0.08, 0.08, 0.10, 0.96);
        cairo_set_source(cr, bg);
        cairo_fill_preserve(cr);
        cairo_pattern_destroy(bg);

        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.16);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        UiState st;
        std::string msg;
        std::chrono::steady_clock::time_point rec_start;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            st = state_;
            msg = status_msg_;
            rec_start = rec_start_;
        }

        const double icon_x = pad_x + 26.0;
        if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
            double pulse = 0.5 + 0.5 * std::sin(phase_);
            cairo_arc(cr, icon_x, cy, 8.5 + pulse * 3.5, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 0.96, 0.25, 0.30, 0.18 + 0.14 * pulse);
            cairo_fill(cr);

            cairo_arc(cr, icon_x, cy, 5.5, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 0.98, 0.27, 0.32, 1.0);
            cairo_fill(cr);

            int elapsed = static_cast<int>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - rec_start).count());
            char tbuf[16];
            std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", elapsed / 60, elapsed % 60);

            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 13.0);
            cairo_set_source_rgba(cr, 0.96, 0.96, 0.98, 0.98);
            cairo_move_to(cr, icon_x + 17.0, cy + 4.5);
            cairo_show_text(cr, msg.c_str());

            cairo_select_font_face(cr, "Monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 11.5);
            cairo_set_source_rgba(cr, 0.68, 0.70, 0.76, 0.92);
            cairo_move_to(cr, icon_x + 90.0, cy + 4.0);
            cairo_show_text(cr, tbuf);

            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_width(cr, 3.0);
            const double start_x = pad_x + pw - 22.0 - static_cast<double>(bars_.size() - 1) * 6.0;
            for (size_t i = 0; i < bars_.size(); ++i) {
                double env = 0.55 + 0.45 * std::sin(M_PI * static_cast<double>(i) / static_cast<double>(bars_.size() - 1));
                double bh = std::max(3.5, bars_[i] * 24.0 * env);
                double bx = start_x + static_cast<double>(i) * 6.0;
                cairo_set_source_rgba(cr, 0.98, 0.36, 0.40, 0.55 + 0.45 * bars_[i]);
                cairo_move_to(cr, bx, cy - bh / 2.0);
                cairo_line_to(cr, bx, cy + bh / 2.0);
                cairo_stroke(cr);
            }
        } else if (st == UiState::Processing) {
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_width(cr, 2.5);
            cairo_arc(cr, icon_x, cy, 7.0, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 0.22, 0.74, 0.97, 0.22);
            cairo_stroke(cr);
            cairo_arc(cr, icon_x, cy, 7.0, phase_ * 1.8, phase_ * 1.8 + M_PI * 1.15);
            cairo_set_source_rgba(cr, 0.22, 0.74, 0.97, 0.98);
            cairo_stroke(cr);

            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 13.5);
            cairo_set_source_rgba(cr, 0.94, 0.96, 0.99, 0.98);
            cairo_move_to(cr, icon_x + 18.0, cy + 5.0);
            cairo_show_text(cr, msg.c_str());
        } else if (st == UiState::Done) {
            cairo_arc(cr, icon_x, cy, 8.0, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 0.13, 0.77, 0.37, 0.95);
            cairo_fill(cr);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_set_line_width(cr, 2.0);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
            cairo_move_to(cr, icon_x - 3.5, cy + 0.2);
            cairo_line_to(cr, icon_x - 0.8, cy + 3.0);
            cairo_line_to(cr, icon_x + 4.0, cy - 2.6);
            cairo_stroke(cr);

            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 13.0);
            cairo_set_source_rgba(cr, 0.94, 0.98, 0.95, 0.98);
            cairo_move_to(cr, icon_x + 18.0, cy + 4.5);
            cairo_show_text(cr, msg.c_str());
        } else if (st == UiState::Error) {
            cairo_arc(cr, icon_x, cy, 7.5, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 0.96, 0.62, 0.05, 0.95);
            cairo_fill(cr);
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 13.0);
            cairo_set_source_rgba(cr, 0.99, 0.95, 0.88, 0.98);
            cairo_move_to(cr, icon_x + 18.0, cy + 4.5);
            cairo_show_text(cr, msg.c_str());
        }
    }

    GtkWidget* win_ = nullptr;
    std::mutex mtx_;
    UiState state_ = UiState::Hidden;
    std::string status_msg_;
    int auto_hide_ticks_ = 0;
    std::chrono::steady_clock::time_point rec_start_{};
    std::atomic<float>* rms_src_ = nullptr;
    std::array<float, 16> bars_{};
    double phase_ = 0.0;
};

// Dedicated Typeless-style Main Dashboard Window
class MainWindow {
public:
    void init(Config* cfg,
              std::mutex* cfg_mtx,
              std::atomic<float>* rms_src,
              std::function<void()> on_toggle_mic,
              std::function<void()> on_hotkey_changed) {
        cfg_ = cfg;
        cfg_mtx_ = cfg_mtx;
        rms_src_ = rms_src;
        on_toggle_mic_ = std::move(on_toggle_mic);
        on_hotkey_changed_ = std::move(on_hotkey_changed);

        apply_dark_css();

        win_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(win_), "Typevoice");
        gtk_window_set_default_size(GTK_WINDOW(win_), 540, 640);
        gtk_window_set_position(GTK_WINDOW(win_), GTK_WIN_POS_CENTER);
        gtk_widget_set_name(win_, "tv-window");

        // Closing window hides it to background so global hotkey keeps working
        g_signal_connect(G_OBJECT(win_), "delete-event", G_CALLBACK(on_delete_cb), this);

        GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
        gtk_container_set_border_width(GTK_CONTAINER(root), 20);
        gtk_container_add(GTK_CONTAINER(win_), root);

        // --- Header Row ---
        GtkWidget* header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_box_pack_start(GTK_BOX(root), header, FALSE, FALSE, 0);

        GtkWidget* title_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        GtkWidget* title_lbl = gtk_label_new("Typevoice");
        gtk_widget_set_name(title_lbl, "tv-title");
        gtk_widget_set_halign(title_lbl, GTK_ALIGN_START);
        GtkWidget* sub_lbl = gtk_label_new("Qwen3-ASR-1.7B · 本地低延迟语音听写");
        gtk_widget_set_name(sub_lbl, "tv-subtitle");
        gtk_widget_set_halign(sub_lbl, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(title_box), title_lbl, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(title_box), sub_lbl, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(header), title_box, TRUE, TRUE, 0);

        engine_badge_ = gtk_label_new("● 检测服务中...");
        gtk_widget_set_name(engine_badge_, "tv-badge-warn");
        gtk_widget_set_valign(engine_badge_, GTK_ALIGN_CENTER);
        gtk_box_pack_end(GTK_BOX(header), engine_badge_, FALSE, FALSE, 0);

        // --- Hero Dictation Control Card ---
        GtkWidget* hero = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
        gtk_widget_set_name(hero, "tv-hero-card");
        gtk_box_pack_start(GTK_BOX(root), hero, FALSE, FALSE, 0);

        mic_btn_ = gtk_button_new_with_label("● 开始说话");
        gtk_widget_set_name(mic_btn_, "tv-mic-btn");
        gtk_widget_set_size_request(mic_btn_, 126, 44);
        g_signal_connect(G_OBJECT(mic_btn_), "clicked", G_CALLBACK(on_mic_clicked_cb), this);
        gtk_box_pack_start(GTK_BOX(hero), mic_btn_, FALSE, FALSE, 0);

        GtkWidget* hero_info = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        state_lbl_ = gtk_label_new("就绪 · 轻按 Right Alt 开始说话，再按一次上屏");
        gtk_widget_set_name(state_lbl_, "tv-state-label");
        gtk_widget_set_halign(state_lbl_, GTK_ALIGN_START);
        gtk_label_set_ellipsize(GTK_LABEL(state_lbl_), PANGO_ELLIPSIZE_END);

        level_bar_ = gtk_progress_bar_new();
        gtk_widget_set_name(level_bar_, "tv-level-bar");
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(level_bar_), 0.0);

        gtk_box_pack_start(GTK_BOX(hero_info), state_lbl_, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hero_info), level_bar_, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hero), hero_info, TRUE, TRUE, 0);

        // --- Quick Settings Row ---
        GtkWidget* settings = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_name(settings, "tv-settings-row");
        gtk_box_pack_start(GTK_BOX(root), settings, FALSE, FALSE, 0);

        GtkWidget* mode_lbl = gtk_label_new("模式");
        gtk_widget_set_name(mode_lbl, "tv-dim-label");
        mode_combo_ = gtk_combo_box_text_new();
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode_combo_), "toggle", "按一下切换");
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode_combo_), "ptt", "按住说话");
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(mode_combo_), cfg_->mode.c_str());
        g_signal_connect(G_OBJECT(mode_combo_), "changed", G_CALLBACK(on_settings_changed_cb), this);

        GtkWidget* hk_lbl = gtk_label_new("热键");
        gtk_widget_set_name(hk_lbl, "tv-dim-label");
        hotkey_combo_ = gtk_combo_box_text_new();
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "ralt", "Right Alt");
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "rctrl", "Right Ctrl");
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "f9", "F9");
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "f8", "F8");
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "super_r", "Right Super");
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(hotkey_combo_), cfg_->hotkey.c_str());
        g_signal_connect(G_OBJECT(hotkey_combo_), "changed", G_CALLBACK(on_settings_changed_cb), this);

        paste_check_ = gtk_check_button_new_with_label("自动上屏");
        gtk_widget_set_name(paste_check_, "tv-check");
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(paste_check_), !cfg_->no_paste);
        g_signal_connect(G_OBJECT(paste_check_), "toggled", G_CALLBACK(on_settings_changed_cb), this);

        gtk_box_pack_start(GTK_BOX(settings), mode_lbl, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(settings), mode_combo_, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(settings), hk_lbl, FALSE, FALSE, 4);
        gtk_box_pack_start(GTK_BOX(settings), hotkey_combo_, FALSE, FALSE, 0);
        gtk_box_pack_end(GTK_BOX(settings), paste_check_, FALSE, FALSE, 0);

        // --- History Section Header ---
        GtkWidget* hist_hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* hist_title = gtk_label_new("听写记录");
        gtk_widget_set_name(hist_title, "tv-section-title");
        gtk_widget_set_halign(hist_title, GTK_ALIGN_START);
        GtkWidget* clear_btn = gtk_button_new_with_label("清空");
        gtk_widget_set_name(clear_btn, "tv-ghost-btn");
        g_signal_connect(G_OBJECT(clear_btn), "clicked", G_CALLBACK(on_clear_history_cb), this);
        gtk_box_pack_start(GTK_BOX(hist_hdr), hist_title, TRUE, TRUE, 0);
        gtk_box_pack_end(GTK_BOX(hist_hdr), clear_btn, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(root), hist_hdr, FALSE, FALSE, 0);

        // --- Scrollable History List ---
        GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_widget_set_name(scroll, "tv-scroll");

        history_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_container_add(GTK_CONTAINER(scroll), history_box_);
        gtk_box_pack_start(GTK_BOX(root), scroll, TRUE, TRUE, 0);

        // Load persisted history
        auto saved = load_history_file();
        if (saved.empty()) {
            show_empty_placeholder();
        } else {
            for (const auto& e : saved) {
                add_history_card(e, false);
            }
        }

        // Footer hint
        GtkWidget* footer = gtk_label_new("关闭窗口将最小化到后台继续监听热键 · Esc 可取消当前录音");
        gtk_widget_set_name(footer, "tv-footer");
        gtk_widget_set_halign(footer, GTK_ALIGN_CENTER);
        gtk_box_pack_end(GTK_BOX(root), footer, FALSE, FALSE, 0);

        // Periodic UI refresh for meter & server health
        g_timeout_add(60, on_meter_tick_cb, this);
        g_timeout_add(3000, on_health_tick_cb, this);
        trigger_health_check();

        if (!cfg_->start_hidden) {
            gtk_widget_show_all(win_);
        }
    }

    void present() {
        if (!win_) return;
        gtk_widget_show_all(win_);
        gtk_window_deiconify(GTK_WINDOW(win_));
        gtk_window_present(GTK_WINDOW(win_));
    }

    void set_dictation_state(UiState st, const std::string& detail = "") {
        auto* payload = new std::pair<UiState, std::string>(st, detail);
        g_idle_add([](gpointer d) -> gboolean {
            auto* ctx = static_cast<std::pair<MainWindow*, std::pair<UiState, std::string>*>*>(d);
            MainWindow* self = ctx->first;
            std::unique_ptr<std::pair<UiState, std::string>> p(ctx->second);
            delete ctx;
            self->apply_state_ui(p->first, p->second);
            return G_SOURCE_REMOVE;
        }, new std::pair<MainWindow*, std::pair<UiState, std::string>*>(this, payload));
    }

    void add_entry_async(const HistoryEntry& entry) {
        append_history_file(entry);
        auto* payload = new std::pair<MainWindow*, HistoryEntry>(this, entry);
        g_idle_add([](gpointer d) -> gboolean {
            std::unique_ptr<std::pair<MainWindow*, HistoryEntry>> p(
                static_cast<std::pair<MainWindow*, HistoryEntry>*>(d));
            p->first->add_history_card(p->second, true);
            return G_SOURCE_REMOVE;
        }, payload);
    }

private:
    static void apply_dark_css() {
        const char* css = R"CSS(
            #tv-window {
                background-color: #0D1117;
                color: #E6EDF3;
            }
            #tv-title {
                font-size: 20px;
                font-weight: 700;
                color: #F0F6FC;
            }
            #tv-subtitle {
                font-size: 12px;
                color: #8B949E;
            }
            #tv-badge-ok {
                background-color: rgba(34, 197, 94, 0.16);
                color: #4ADE80;
                border: 1px solid rgba(34, 197, 94, 0.35);
                border-radius: 14px;
                padding: 4px 12px;
                font-size: 12px;
                font-weight: 600;
            }
            #tv-badge-warn {
                background-color: rgba(245, 158, 11, 0.16);
                color: #FBBF24;
                border: 1px solid rgba(245, 158, 11, 0.35);
                border-radius: 14px;
                padding: 4px 12px;
                font-size: 12px;
                font-weight: 600;
            }
            #tv-hero-card {
                background-color: #161B22;
                border: 1px solid #30363D;
                border-radius: 14px;
                padding: 16px;
            }
            #tv-mic-btn {
                background-image: none;
                background-color: #238636;
                color: #FFFFFF;
                border: none;
                border-radius: 22px;
                font-weight: 700;
                font-size: 13px;
            }
            #tv-mic-btn:hover {
                background-color: #2EA043;
            }
            #tv-mic-btn-rec {
                background-image: none;
                background-color: #DA3633;
                color: #FFFFFF;
                border: none;
                border-radius: 22px;
                font-weight: 700;
                font-size: 13px;
            }
            #tv-state-label {
                font-size: 13px;
                font-weight: 600;
                color: #E6EDF3;
            }
            #tv-level-bar trough {
                min-height: 8px;
                border-radius: 4px;
                background-color: #21262D;
            }
            #tv-level-bar progress {
                min-height: 8px;
                border-radius: 4px;
                background-color: #FA4452;
            }
            #tv-settings-row {
                background-color: #161B22;
                border: 1px solid #262C36;
                border-radius: 10px;
                padding: 10px 14px;
            }
            #tv-dim-label, #tv-footer {
                font-size: 12px;
                color: #8B949E;
            }
            #tv-check {
                color: #C9D1D9;
                font-size: 12px;
            }
            #tv-section-title {
                font-size: 14px;
                font-weight: 700;
                color: #C9D1D9;
            }
            #tv-ghost-btn {
                background-image: none;
                background-color: transparent;
                color: #8B949E;
                border: 1px solid #30363D;
                border-radius: 6px;
                padding: 2px 10px;
                font-size: 12px;
            }
            #tv-ghost-btn:hover {
                color: #E6EDF3;
                border-color: #58A6FF;
            }
            #tv-hist-card {
                background-color: #161B22;
                border: 1px solid #262C36;
                border-radius: 10px;
                padding: 12px 14px;
            }
            #tv-hist-meta {
                font-size: 11px;
                color: #8B949E;
            }
            #tv-hist-text {
                font-size: 14px;
                color: #F0F6FC;
            }
        )CSS";
        GtkCssProvider* provider = gtk_css_provider_new();
        gtk_css_provider_load_from_data(provider, css, -1, nullptr);
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(provider);
    }

    static gboolean on_delete_cb(GtkWidget* w, GdkEvent*, gpointer) {
        gtk_widget_hide(w);
        return TRUE;  // keep running in background
    }

    static void on_mic_clicked_cb(GtkButton*, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->on_toggle_mic_) self->on_toggle_mic_();
    }

    static void on_settings_changed_cb(GtkWidget*, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        const char* mode_id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(self->mode_combo_));
        const char* hk_id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(self->hotkey_combo_));
        bool auto_paste = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->paste_check_));
        bool hk_changed = false;
        {
            std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
            if (mode_id) self->cfg_->mode = mode_id;
            if (hk_id && self->cfg_->hotkey != hk_id) {
                self->cfg_->hotkey = hk_id;
                hk_changed = true;
            }
            self->cfg_->no_paste = !auto_paste;
            save_config_file(*self->cfg_);
        }
        if (hk_changed && self->on_hotkey_changed_) {
            self->on_hotkey_changed_();
        }
        self->apply_state_ui(UiState::Hidden, "");
    }

    static void on_clear_history_cb(GtkButton*, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        GList* children = gtk_container_get_children(GTK_CONTAINER(self->history_box_));
        for (GList* it = children; it != nullptr; it = it->next) {
            gtk_widget_destroy(GTK_WIDGET(it->data));
        }
        g_list_free(children);
        std::string path = history_file_path();
        if (!path.empty()) std::ofstream(path, std::ios::trunc);
        self->empty_lbl_ = nullptr;
        self->show_empty_placeholder();
        gtk_widget_show_all(self->history_box_);
    }

    static gboolean on_meter_tick_cb(gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->win_ && gtk_widget_get_visible(self->win_)) {
            float rms = self->rms_src_ ? self->rms_src_->load() : 0.0f;
            double frac = std::min(1.0, std::pow(static_cast<double>(rms) * 14.0, 0.75));
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(self->level_bar_), frac);
        }
        return G_SOURCE_CONTINUE;
    }

    static gboolean on_health_tick_cb(gpointer data) {
        static_cast<MainWindow*>(data)->trigger_health_check();
        return G_SOURCE_CONTINUE;
    }

    void trigger_health_check() {
        std::string url;
        {
            std::lock_guard<std::mutex> lk(*cfg_mtx_);
            url = cfg_->server_url;
        }
        std::thread([this, url]() {
            bool ok = check_server_health(url);
            g_idle_add([](gpointer d) -> gboolean {
                std::unique_ptr<std::pair<MainWindow*, bool>> p(
                    static_cast<std::pair<MainWindow*, bool>*>(d));
                if (p->second) {
                    gtk_label_set_text(GTK_LABEL(p->first->engine_badge_), "● GPU 引擎就绪");
                    gtk_widget_set_name(p->first->engine_badge_, "tv-badge-ok");
                } else {
                    gtk_label_set_text(GTK_LABEL(p->first->engine_badge_), "● 服务未连接");
                    gtk_widget_set_name(p->first->engine_badge_, "tv-badge-warn");
                }
                return G_SOURCE_REMOVE;
            }, new std::pair<MainWindow*, bool>(this, ok));
        }).detach();
    }

    void apply_state_ui(UiState st, const std::string& detail) {
        std::string hk, mode;
        {
            std::lock_guard<std::mutex> lk(*cfg_mtx_);
            hk = cfg_->hotkey;
            mode = cfg_->mode;
        }
        if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
            gtk_button_set_label(GTK_BUTTON(mic_btn_), "■ 停止说话");
            gtk_widget_set_name(mic_btn_, "tv-mic-btn-rec");
            gtk_label_set_text(GTK_LABEL(state_lbl_), "正在聆听... 再按一次热键或点击按钮结束上屏");
        } else if (st == UiState::Processing) {
            gtk_button_set_label(GTK_BUTTON(mic_btn_), "◌ 识别中...");
            gtk_widget_set_name(mic_btn_, "tv-mic-btn");
            gtk_label_set_text(GTK_LABEL(state_lbl_), "正在通过 Qwen3-ASR-1.7B 识别...");
        } else {
            gtk_button_set_label(GTK_BUTTON(mic_btn_), "● 开始说话");
            gtk_widget_set_name(mic_btn_, "tv-mic-btn");
            std::string hint = (mode == "toggle")
                ? ("就绪 · 轻按 [" + hk + "] 开始说话，再按一次上屏")
                : ("就绪 · 按住 [" + hk + "] 说话，松开上屏");
            if (!detail.empty()) hint = detail;
            gtk_label_set_text(GTK_LABEL(state_lbl_), hint.c_str());
        }
    }

    void show_empty_placeholder() {
        if (empty_lbl_) return;
        empty_lbl_ = gtk_label_new("还没有听写记录，轻按 Right Alt 试说一句话吧");
        gtk_widget_set_name(empty_lbl_, "tv-dim-label");
        gtk_widget_set_margin_top(empty_lbl_, 40);
        gtk_box_pack_start(GTK_BOX(history_box_), empty_lbl_, FALSE, FALSE, 0);
    }

    void add_history_card(const HistoryEntry& e, bool prepend) {
        if (empty_lbl_) {
            gtk_widget_destroy(empty_lbl_);
            empty_lbl_ = nullptr;
        }

        GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_widget_set_name(card, "tv-hist-card");

        GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        std::string meta = e.timestamp;
        if (!e.language.empty()) meta += " · " + e.language;
        if (!e.latency_ms.empty()) meta += " · " + e.latency_ms + "ms";
        GtkWidget* meta_lbl = gtk_label_new(meta.c_str());
        gtk_widget_set_name(meta_lbl, "tv-hist-meta");
        gtk_widget_set_halign(meta_lbl, GTK_ALIGN_START);

        GtkWidget* copy_btn = gtk_button_new_with_label("复制");
        gtk_widget_set_name(copy_btn, "tv-ghost-btn");
        auto* text_copy = new std::string(e.text);
        g_signal_connect_data(
            G_OBJECT(copy_btn), "clicked",
            G_CALLBACK(+[](GtkButton* btn, gpointer data) {
                auto* s = static_cast<std::string*>(data);
                GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
                gtk_clipboard_set_text(cb, s->c_str(), static_cast<gint>(s->size()));
                gtk_button_set_label(btn, "已复制");
            }),
            text_copy,
            [](gpointer data, GClosure*) { delete static_cast<std::string*>(data); },
            static_cast<GConnectFlags>(0));

        gtk_box_pack_start(GTK_BOX(top), meta_lbl, TRUE, TRUE, 0);
        gtk_box_pack_end(GTK_BOX(top), copy_btn, FALSE, FALSE, 0);

        GtkWidget* text_lbl = gtk_label_new(e.text.c_str());
        gtk_widget_set_name(text_lbl, "tv-hist-text");
        gtk_widget_set_halign(text_lbl, GTK_ALIGN_START);
        gtk_label_set_line_wrap(GTK_LABEL(text_lbl), TRUE);
        gtk_label_set_xalign(GTK_LABEL(text_lbl), 0.0f);
        gtk_label_set_selectable(GTK_LABEL(text_lbl), TRUE);

        gtk_box_pack_start(GTK_BOX(card), top, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(card), text_lbl, FALSE, FALSE, 0);

        gtk_box_pack_start(GTK_BOX(history_box_), card, FALSE, FALSE, 0);
        if (prepend) {
            gtk_box_reorder_child(GTK_BOX(history_box_), card, 0);
        }
        gtk_widget_show_all(card);
    }

    Config* cfg_ = nullptr;
    std::mutex* cfg_mtx_ = nullptr;
    std::atomic<float>* rms_src_ = nullptr;
    std::function<void()> on_toggle_mic_;
    std::function<void()> on_hotkey_changed_;

    GtkWidget* win_ = nullptr;
    GtkWidget* engine_badge_ = nullptr;
    GtkWidget* mic_btn_ = nullptr;
    GtkWidget* state_lbl_ = nullptr;
    GtkWidget* level_bar_ = nullptr;
    GtkWidget* mode_combo_ = nullptr;
    GtkWidget* hotkey_combo_ = nullptr;
    GtkWidget* paste_check_ = nullptr;
    GtkWidget* history_box_ = nullptr;
    GtkWidget* empty_lbl_ = nullptr;
};

struct PastePayload {
    std::string text;
    bool restore_clipboard = true;
    bool no_paste = false;
};

gboolean paste_on_main_thread(gpointer data) {
    std::unique_ptr<PastePayload> p(static_cast<PastePayload*>(data));
    if (p->no_paste) {
        std::cout << "[Typevoice] Output: " << p->text << std::endl;
        return G_SOURCE_REMOVE;
    }

    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    std::string prev_clip;
    bool had_prev = false;
    if (p->restore_clipboard) {
        gchar* old = gtk_clipboard_wait_for_text(cb);
        if (old) {
            prev_clip = old;
            had_prev = true;
            g_free(old);
        }
    }

    gtk_clipboard_set_text(cb, p->text.c_str(), static_cast<gint>(p->text.size()));
    gtk_clipboard_store(cb);

    g_timeout_add(35, [](gpointer) -> gboolean {
        inject_paste_shortcut();
        return G_SOURCE_REMOVE;
    }, nullptr);

    if (had_prev) {
        auto* restore_str = new std::string(std::move(prev_clip));
        g_timeout_add(300, [](gpointer d) -> gboolean {
            std::unique_ptr<std::string> s(static_cast<std::string*>(d));
            GtkClipboard* c = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
            gtk_clipboard_set_text(c, s->c_str(), static_cast<gint>(s->size()));
            return G_SOURCE_REMOVE;
        }, restore_str);
    }

    return G_SOURCE_REMOVE;
}

std::vector<KeyCode> resolve_hotkey_codes(Display* dpy, const std::string& hotkey) {
    std::vector<KeySym> syms;
    std::string hk = to_lower(hotkey);
    if (hk == "ralt" || hk == "right_alt") {
        syms = {XK_Alt_R, XK_ISO_Level3_Shift};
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

std::atomic<bool> g_quit{false};
MainWindow* g_main_win = nullptr;

void on_signal(int) {
    g_quit.store(true);
    g_idle_add([](gpointer) -> gboolean {
        gtk_main_quit();
        return G_SOURCE_REMOVE;
    }, nullptr);
}

void on_sigusr1(int) {
    g_idle_add([](gpointer) -> gboolean {
        if (g_main_win) g_main_win->present();
        return G_SOURCE_REMOVE;
    }, nullptr);
}

std::string lock_file_path() {
    const char* runtime_dir = std::getenv("XDG_RUNTIME_DIR");
    return runtime_dir
        ? (std::string(runtime_dir) + "/qwen3-typeless.lock")
        : ("/tmp/qwen3-typeless-" + std::to_string(getuid()) + ".lock");
}

int acquire_single_instance_lock() {
    std::string path = lock_file_path();
    int fd = open(path.c_str(), O_CREAT | O_RDWR, 0600);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        // Notify existing instance to raise its main window
        std::ifstream f(path);
        pid_t pid = 0;
        if (f >> pid && pid > 1) {
            kill(pid, SIGUSR1);
        }
        close(fd);
        return -1;
    }
    std::string pid_str = std::to_string(getpid()) + "\n";
    if (ftruncate(fd, 0) == 0) {
        ssize_t ignored = write(fd, pid_str.c_str(), pid_str.size());
        (void)ignored;
    }
    return fd;
}

bool is_any_keycode_physically_down(Display* dpy, const std::vector<KeyCode>& codes) {
    char keys[32] = {};
    XQueryKeymap(dpy, keys);
    for (KeyCode kc : codes) {
        if ((keys[kc / 8] & (1 << (kc % 8))) != 0) return true;
    }
    return false;
}

void print_usage(const char* prog) {
    std::cout << "Typevoice: Local Voice Dictation App (X11 + GTK3)\n\n"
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
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGUSR1, on_sigusr1);

    std::mutex cfg_mtx;
    std::atomic<float> live_rms{0.0f};
    std::atomic<bool> reload_hotkey{false};

    HudOverlay hud;
    hud.init();
    hud.set_rms_source(&live_rms);

    AudioRecorder recorder;
    MainWindow main_win;
    g_main_win = &main_win;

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

        std::thread([snap, pcm = std::move(pcm), &hud, &main_win]() {
            std::string resp;
            if (!post_pcm_to_server(snap, pcm, resp)) {
                hud.set_state(UiState::Error, "服务未连接");
                main_win.set_dictation_state(UiState::Error, "服务未连接，请确认 qwen3-asr-server 正在运行");
                return;
            }
            std::string text = extract_json_string(resp, "text");
            std::string lang = extract_json_string(resp, "language");
            std::string ms = extract_json_number(resp, "elapsed_ms");
            if (text.empty()) {
                hud.set_state(UiState::Hidden);
                main_win.set_dictation_state(UiState::Hidden);
                return;
            }
            std::cout << "[Typevoice] (" << ms << "ms) " << text << std::endl;
            hud.set_state(UiState::Done, "已输入");
            main_win.set_dictation_state(UiState::Hidden);
            main_win.add_entry_async({current_time_str(), lang, ms, text});

            auto* payload = new PastePayload{text, snap.restore_clipboard, snap.no_paste};
            g_idle_add(paste_on_main_thread, payload);
        }).detach();
    };

    auto toggle_recording_from_ui = [&]() {
        if (!recorder.is_recording()) {
            Config snap;
            {
                std::lock_guard<std::mutex> lk(cfg_mtx);
                snap = cfg;
            }
            recorder.start(snap, &live_rms);
            hud.set_state(UiState::RecordingHandsFree, "聆听中");
            main_win.set_dictation_state(UiState::RecordingHandsFree);
        } else {
            auto pcm = recorder.stop_and_take();
            finish_and_transcribe(std::move(pcm));
        }
    };

    main_win.init(&cfg, &cfg_mtx, &live_rms, toggle_recording_from_ui, [&]() {
        reload_hotkey.store(true);
    });

    // XInput2 global hotkey listener thread
    std::thread x11_thread([&]() {
        Display* dpy = XOpenDisplay(nullptr);
        if (!dpy) {
            std::cerr << "[Typevoice] Cannot open X11 display." << std::endl;
            g_quit.store(true);
            return;
        }

        int xi_opcode = 0, event = 0, error = 0;
        if (!XQueryExtension(dpy, "XInputExtension", &xi_opcode, &event, &error)) {
            std::cerr << "[Typevoice] XInput2 extension not available." << std::endl;
            XCloseDisplay(dpy);
            g_quit.store(true);
            return;
        }

        std::string cur_hotkey;
        {
            std::lock_guard<std::mutex> lk(cfg_mtx);
            cur_hotkey = cfg.hotkey;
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
        bool hands_free = false;
        auto last_press_time = Clock::time_point{};
        auto last_quick_release_time = Clock::time_point{};

        while (!g_quit.load()) {
            if (reload_hotkey.exchange(false)) {
                std::lock_guard<std::mutex> lk(cfg_mtx);
                target_codes = resolve_hotkey_codes(dpy, cfg.hotkey);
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

            if (evtype == XI_RawKeyPress && kc == esc_code && recorder.is_recording()) {
                recorder.stop_and_take();
                hands_free = false;
                hud.set_state(UiState::Hidden);
                main_win.set_dictation_state(UiState::Hidden);
                continue;
            }

            bool is_target = std::find(target_codes.begin(), target_codes.end(), kc) != target_codes.end();
            if (!is_target) continue;

            Config snap;
            {
                std::lock_guard<std::mutex> lk(cfg_mtx);
                snap = cfg;
            }
            auto now = Clock::now();

            if (snap.mode == "toggle") {
                if (evtype == XI_RawKeyPress && !key_down) {
                    key_down = true;
                    if (!recorder.is_recording()) {
                        recorder.start(snap, &live_rms);
                        hud.set_state(UiState::RecordingHandsFree, "聆听中");
                        main_win.set_dictation_state(UiState::RecordingHandsFree);
                    } else {
                        auto pcm = recorder.stop_and_take();
                        finish_and_transcribe(std::move(pcm));
                    }
                } else if (evtype == XI_RawKeyRelease && key_down) {
                    if (is_any_keycode_physically_down(dpy, target_codes)) continue;
                    key_down = false;
                }
            } else {
                if (evtype == XI_RawKeyPress && !key_down) {
                    key_down = true;
                    if (hands_free) {
                        hands_free = false;
                        auto pcm = recorder.stop_and_take();
                        finish_and_transcribe(std::move(pcm));
                    } else {
                        auto since_quick = std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - last_quick_release_time).count();
                        last_press_time = now;
                        if (since_quick > 0 && since_quick <= kDoubleTapMs) {
                            hands_free = true;
                            recorder.start(snap, &live_rms);
                            hud.set_state(UiState::RecordingHandsFree, "免提聆听");
                            main_win.set_dictation_state(UiState::RecordingHandsFree);
                        } else {
                            recorder.start(snap, &live_rms);
                            hud.set_state(UiState::RecordingPTT, "聆听中");
                            main_win.set_dictation_state(UiState::RecordingPTT);
                        }
                    }
                } else if (evtype == XI_RawKeyRelease && key_down) {
                    if (is_any_keycode_physically_down(dpy, target_codes)) continue;
                    key_down = false;
                    if (!hands_free && recorder.is_recording()) {
                        auto held_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - last_press_time).count();
                        auto pcm = recorder.stop_and_take();
                        if (held_ms < 260) {
                            last_quick_release_time = now;
                            hud.set_state(UiState::Hidden);
                            main_win.set_dictation_state(UiState::Hidden);
                        } else {
                            last_quick_release_time = Clock::time_point{};
                            finish_and_transcribe(std::move(pcm));
                        }
                    }
                }
            }
        }
        XCloseDisplay(dpy);
    });

    gtk_main();
    g_quit.store(true);
    if (x11_thread.joinable()) x11_thread.join();
    recorder.stop_and_take();
    curl_global_cleanup();
    close(lock_fd);
    return 0;
}
