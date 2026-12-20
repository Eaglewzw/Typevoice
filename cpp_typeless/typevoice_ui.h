#pragma once

#include "typevoice_core.h"

#include <gio/gio.h>
#include <gtk/gtk.h>

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace typevoice {

// Floating bottom-center non-focus-stealing Acoustic HUD pill (360x72)
class HudOverlay {
public:
    HudOverlay() = default;
    ~HudOverlay();

    HudOverlay(const HudOverlay&) = delete;
    HudOverlay& operator=(const HudOverlay&) = delete;

    void init();
    void set_rms_source(std::atomic<float>* rms);
    void set_state(UiState state, const std::string& label = "");

private:
    static gboolean on_draw(GtkWidget* widget, cairo_t* cr, gpointer data);
    static gboolean on_tick(gpointer data);
    static gboolean on_apply_state(gpointer data);
    static gboolean on_auto_hide(gpointer data);

    void reposition();
    void draw_pill(cairo_t* cr, int w, int h);

    GtkWidget* window_ = nullptr;
    GtkWidget* drawing_area_ = nullptr;
    std::atomic<float>* rms_source_ = nullptr;

    std::mutex state_mtx_;
    UiState state_ = UiState::Hidden;
    std::string label_;
    uint64_t state_gen_ = 0;

    std::chrono::steady_clock::time_point record_start_{};
    double phase_ = 0.0;
    double spinner_angle_ = 0.0;
    std::array<double, 18> bars_{};
    guint tick_id_ = 0;
};

// Modern 2-pane native GTK3 studio window ("Midnight Acoustic Studio", 820x600)
class MainWindow {
public:
    MainWindow() = default;
    ~MainWindow();

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    void init(Config* cfg,
              std::mutex* cfg_mtx,
              std::atomic<float>* live_rms,
              std::function<void()> on_toggle_record,
              std::function<void()> on_hotkey_changed);

    void present();
    void toggle_visibility();
    void shutdown();

    // Thread-safe state & history updates (marshaled to GTK main thread)
    void set_dictation_state(UiState state, const std::string& status_msg = "");
    void add_entry_async(const HistoryEntry& entry);

private:
    // CSS & Icon helpers
    void apply_css();
    std::string find_icon_path() const;
    static std::string hotkey_display_name(const std::string& hk);

    // UI builders
    GtkWidget* build_sidebar();
    GtkWidget* build_home_page();
    GtkWidget* build_history_page();
    GtkWidget* build_settings_page();

    // Dynamic refreshers
    void select_page(const char* page_name);
    void refresh_metrics();
    void refresh_recent_list();
    void refresh_history_list();
    void populate_audio_devices();
    void update_hotkey_chip();
    void update_engine_badge(bool online);
    void copy_text_with_feedback(const std::string& text, GtkWidget* btn);
    GtkWidget* create_history_card(const HistoryEntry& entry, bool allow_delete);

    // Hero acoustic canvas drawing & animation
    static gboolean on_hero_draw(GtkWidget* widget, cairo_t* cr, gpointer data);
    static gboolean on_hero_tick(gpointer data);
    static gboolean on_window_delete(GtkWidget* widget, GdkEvent* event, gpointer data);
    static gboolean on_health_poll_timer(gpointer data);

    void trigger_health_check_async();
    void init_status_notifier();
    void register_with_sni_watcher();
    void cleanup_status_notifier();
    GVariant* build_sni_icon_pixmap() const;

    Config* cfg_ = nullptr;
    std::mutex* cfg_mtx_ = nullptr;
    std::atomic<float>* live_rms_ = nullptr;
    std::function<void()> on_toggle_record_;
    std::function<void()> on_hotkey_changed_;

    std::atomic<bool> alive_{true};
    std::atomic<bool> health_check_inflight_{false};
    bool suppress_settings_signals_ = false;

    // Dictation state (accessed on GTK main thread)
    UiState dictation_state_ = UiState::Hidden;
    std::chrono::steady_clock::time_point record_start_{};
    double hero_phase_ = 0.0;
    double hero_rms_smooth_ = 0.0;
    std::array<double, 28> hero_bars_{};

    // History data (accessed on GTK main thread)
    std::vector<HistoryEntry> history_;
    std::vector<AudioDeviceInfo> audio_devices_;

    // Main GTK widgets
    GtkWidget* window_ = nullptr;
    GtkWidget* stack_ = nullptr;

    // Sidebar widgets
    GtkWidget* nav_home_btn_ = nullptr;
    GtkWidget* nav_history_btn_ = nullptr;
    GtkWidget* nav_settings_btn_ = nullptr;
    GtkWidget* engine_status_label_ = nullptr;
    GtkWidget* hotkey_chip_label_ = nullptr;

    // Home page widgets
    GtkWidget* hero_canvas_ = nullptr;
    GtkWidget* record_btn_ = nullptr;
    GtkWidget* status_label_ = nullptr;
    GtkWidget* timer_label_ = nullptr;
    GtkWidget* metric_chars_val_ = nullptr;
    GtkWidget* metric_sessions_val_ = nullptr;
    GtkWidget* metric_latency_val_ = nullptr;
    GtkWidget* recent_list_box_ = nullptr;

    // History page widgets
    GtkWidget* search_entry_ = nullptr;
    GtkWidget* export_feedback_label_ = nullptr;
    GtkWidget* history_list_box_ = nullptr;
    GtkWidget* history_count_label_ = nullptr;

    // Settings page widgets
    GtkWidget* mode_combo_ = nullptr;
    GtkWidget* hotkey_combo_ = nullptr;
    GtkWidget* lang_combo_ = nullptr;
    GtkWidget* device_combo_ = nullptr;
    GtkWidget* auto_paste_check_ = nullptr;
    GtkWidget* restore_clip_check_ = nullptr;
    GtkWidget* polish_check_ = nullptr;
    GtkWidget* settings_saved_label_ = nullptr;

    guint hero_tick_id_ = 0;
    guint health_poll_id_ = 0;
    guint export_clear_id_ = 0;
    guint saved_clear_id_ = 0;

    // D-Bus org.kde.StatusNotifierItem (Ubuntu GNOME top-right tray)
    GDBusConnection* dbus_conn_ = nullptr;
    GDBusNodeInfo* sni_node_info_ = nullptr;
    guint sni_reg_id_ = 0;
    guint sni_watcher_id_ = 0;
};

}  // namespace typevoice
