#pragma once

#include "typevoice_core.h"

#include <gio/gio.h>
#include <gtk/gtk.h>

#include <array>
#include <future>
#include <nlohmann/json_fwd.hpp>
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace typevoice {

// Crisp light frosted floating HUD pill (bottom-center, non-focus-stealing)
class HudOverlay {
  public:
    HudOverlay() = default;
    ~HudOverlay();

    HudOverlay(const HudOverlay&) = delete;
    HudOverlay& operator=(const HudOverlay&) = delete;

    void init();
    void set_rms_source(std::atomic<float>* rms) { rms_source_ = rms; }
    void pin(bool enabled, std::function<void()> toggle);
    void set_state(UiState state, const std::string& label = "");

  private:
    static gboolean on_draw(GtkWidget* widget, cairo_t* cr, gpointer data);
    static gboolean on_tick(gpointer data);
    bool event(GdkEvent* e);
    bool pinned_ = false, dragging_ = false, down_ = false, hover_ = false;
    int x_ = 0, y_ = 0, start_x_ = 0, start_y_ = 0;
    std::function<void()> toggle_;
    guint hide_id_ = 0;
    void reposition();
    void draw_pill(cairo_t* cr, int w, int h);

    GtkWidget* window_ = nullptr;
    GtkWidget* drawing_area_ = nullptr;
    std::atomic<float>* rms_source_ = nullptr;

    UiState state_ = UiState::Hidden;
    std::string label_;

    std::chrono::steady_clock::time_point last_tick_{};
    double alpha_ = 0.0;
    double spinner_angle_ = 0.0;
    std::array<double, 12> bars_{};
    guint tick_id_ = 0;
};

// GTK native shell around the embedded Typevoice desktop page.
class MainWindow {
  public:
    ~MainWindow();
    void init(Config* cfg, std::mutex* mutex, HudOverlay* hud, std::function<void()> toggle,
              std::function<void()> reload_key, std::function<void()> restart,
              std::function<void(std::vector<int16_t>)> import_audio);
    void present();
    void toggle_visibility();
    void shutdown();
    void set_dictation_state(UiState state, const std::string& status = "");
    void add_entry(const HistoryEntry& entry, std::vector<int16_t> audio);
    void stop_playback();
    void toast(const std::string& message);

  private:
    void send(const nlohmann::json& data);
    void send_state();
    void send_history();
    void sync_training(bool open_folder = false);
    bool training_busy_ = false, training_pending_ = false, open_training_ = false;
    void select_page(const char* page_name);
    void command(const std::string& command);
    void correct(std::string args, const std::string& action);
    void change_setting(const std::string& key, size_t index);
    void save_words(std::string words, std::string correction_id = {});
    void populate_audio_devices_async();
    void health();
    void import_wav(bool sample);
    void remove_entry(const std::string& id);
    void toggle_playback(const std::string& id);
    std::atomic<unsigned> playback_generation_{0};
    std::string playing_id_;
    void run(std::function<std::function<void()>()> work);
    void init_status_notifier();
    void register_with_sni_watcher();
    void cleanup_status_notifier();
    GVariant* build_sni_icon_pixmap() const;

    Config* cfg_ = nullptr;
    std::mutex* cfg_mtx_ = nullptr;
    HudOverlay* hud_ = nullptr;
    std::function<void()> on_toggle_record_, on_hotkey_changed_, restart_;
    std::function<void(std::vector<int16_t>)> import_;
    std::vector<std::future<std::function<void()>>> workers_;
    GtkWidget* window_ = nullptr;
    GtkWidget* view_ = nullptr;
    guint health_timer_id_ = 0, workers_timer_ = 0;
    int server_pid_ = 0, polish_pid_ = 0;
    bool ready_ = false, probing_ = false, refreshing_ = false, monitoring_ = false;
    bool persona_loaded_ = false, online_ = false, checked_ = false, polishing_ = false, writing_words_ = false;
    std::string backend_, device_name_, polish_model_, polish_backend_, asr_model_;
    UiState state_ = UiState::Hidden;
    std::vector<AudioDeviceInfo> devices_{{"pulse", "", "系统默认麦克风"}};
    std::vector<std::string> themes_;
    std::vector<HistoryEntry> history_;
    PersonaState persona_;
    // D-Bus StatusNotifierItem + com.canonical.dbusmenu
    GDBusConnection* dbus_conn_ = nullptr;
    GDBusNodeInfo* sni_node_info_ = nullptr;
    GDBusNodeInfo* menu_node_info_ = nullptr;
    guint sni_reg_id_ = 0;
    guint menu_reg_id_ = 0;
    guint sni_name_id_ = 0;
    guint sni_watcher_id_ = 0;
    uint32_t menu_revision_ = 1;
};

} // namespace typevoice
