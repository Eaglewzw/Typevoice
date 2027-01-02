#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace typevoice {

constexpr int kSampleRate = 16000;
constexpr int kFrameMs = 30;
constexpr int kFrameSamples = kSampleRate * kFrameMs / 1000;  // 480 samples
constexpr int kMinRecordMs = 200;
constexpr int kMaxRecordSec = 180;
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
    std::string device = "";        // empty = default, or e.g. "plughw:2,0"
    std::string server_url = "http://127.0.0.1:8000/transcribe";
    std::string hotkey = "ralt";    // ralt, lalt, alt, rctrl, f9, f8, super_r, caps
    std::string mode = "toggle";    // toggle (tap start/stop) or ptt (hold)
    std::string language = "";      // empty = auto-detect
    bool polish = true;
    bool restore_clipboard = true;
    bool no_paste = false;
    bool start_hidden = false;
    bool sound_cue = true;
    bool save_audio = true;
    std::string sound_theme;
    bool pinned = false;
    bool gpu = true;
};

enum class SoundCue {
    Start,
    Stop,
    Cancel,
};

void play_sound_cue(SoundCue cue, const std::string& theme = "");
std::vector<std::string> sound_themes();

struct HistoryEntry {
    std::string id;          // unique id (epoch ms)
    std::string timestamp;   // HH:MM:SS
    std::string date;        // YYYY-MM-DD
    std::string language;
    std::string latency_ms;
    std::string text;
    std::string polish_status;
    std::string raw_text;    // original unpolished ASR transcript (for fine-tuning dataset)
    std::string asr_corrected_text; // verbatim transcript, empty until explicitly confirmed
};

struct AudioDeviceInfo {
    std::string backend;      // "pulse" or "alsa"
    std::string id;           // device string passed to --device
    std::string label;        // human-readable label
};

struct UsageStats {
    int total_sessions = 0;
    int total_chars = 0;
    double avg_latency_ms = 0.0;
};

struct PersonaState {
    bool auto_learn = true;
    std::string keywords;
    std::string auto_keywords;
    std::string style_profile;
    std::string app_rules;
    int history_count = 0;
};

// Utility & Config / History persistence
std::string current_time_str();
std::string current_date_str();
std::string unique_entry_id();
int count_utf8_chars(const std::string& utf8);

void load_config_file(Config& cfg);
void save_config_file(const Config& cfg);

std::vector<HistoryEntry> load_history_file();
bool save_history_file(const std::vector<HistoryEntry>& entries);
bool append_history_file(const HistoryEntry& entry);
bool export_history_markdown(const std::vector<HistoryEntry>& entries, const std::string& path);
UsageStats compute_stats(const std::vector<HistoryEntry>& entries);
std::string append_correction_dataset(const std::string& raw_text,
                                      const std::string& polished_text,
                                      const std::string& corrected_text,
                                      const std::string& language = "");

// Audio device enumeration (PulseAudio + ALSA)
std::vector<AudioDeviceInfo> list_audio_devices();

// HTTP ASR server communication
bool check_server_health(const std::string& transcribe_url, std::string* response = nullptr);
bool post_pcm_to_server(const Config& cfg,
                        const std::vector<int16_t>& pcm,
                        std::string& out_text,
                        std::string& out_language,
                        std::string& out_latency_ms,
                        const std::string& active_app = "",
                        std::string* out_raw_text = nullptr,
                        std::string* polish_status = nullptr);

bool repolish_text_on_server(const std::string& transcribe_url,
                             const std::string& input_text,
                             std::string& out_polished);

bool fetch_persona(const std::string& transcribe_url, PersonaState& out);
bool update_persona(const std::string& transcribe_url, const PersonaState& in, PersonaState& out);

// X11 paste, active app detection & single-instance lock
std::string get_active_app_name();
void inject_paste_shortcut();
int acquire_single_instance_lock();  // returns fd >= 0 on success, -1 if already running (signals the running instance)

// Real-time audio recorder (PulseAudio / ALSA)
class AudioRecorder {
public:
    AudioRecorder() = default;
    ~AudioRecorder();

    bool start(const Config& cfg, std::atomic<float>* live_rms);
    std::vector<int16_t> stop_and_take();
    bool is_recording() const { return recording_.load(); }

private:
    void run_loop();
    void push_frame(const int16_t* data, size_t n, size_t max_samples);

    Config cfg_;
    std::atomic<bool> recording_{false};
    std::atomic<float>* live_rms_ = nullptr;
    std::thread thread_;
    std::mutex mtx_;
    std::vector<int16_t> pcm_;
};

// Global X11 XInput2 hotkey watcher
class GlobalHotkeyWatcher {
public:
    struct Callbacks {
        std::function<void(UiState)> on_start_recording;
        std::function<void()> on_stop_recording;
        std::function<void()> on_cancel_recording;
    };

    GlobalHotkeyWatcher() = default;
    ~GlobalHotkeyWatcher();

    void start(Config* cfg, std::mutex* cfg_mtx, std::atomic<bool>* is_recording, Callbacks cbs);
    void request_reload_hotkey();
    void stop();

private:
    void thread_main();

    Config* cfg_ = nullptr;
    std::mutex* cfg_mtx_ = nullptr;
    std::atomic<bool>* is_recording_ = nullptr;
    Callbacks cbs_;
    std::atomic<bool> running_{false};
    std::atomic<bool> reload_hotkey_{false};
    std::thread thread_;
};

}  // namespace typevoice
