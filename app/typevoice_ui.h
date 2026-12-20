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

// Crisp light frosted floating HUD pill (bottom-center, non-focus-stealing)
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
    std::chrono::steady_clock::time_point last_tick_{};
    double alpha_ = 0.0;
    double target_alpha_ = 0.0;
    bool hiding_ = false;
    double spinner_angle_ = 0.0;
    std::array<double, 12> bars_{};
    guint tick_id_ = 0;
};

// Airy light 3-column native GTK3 desktop window + Ubuntu GNOME top-right tray menu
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

    void set_dictation_state(UiState state, const std::string& status_msg = "");
    void add_entry_async(const HistoryEntry& entry);

private:
    void apply_css();
    std::string find_icon_path() const;
    static std::string hotkey_display_name(const std::string& hk);

    GtkWidget* build_sidebar();
    GtkWidget* build_home_page();
    GtkWidget* build_history_page();
    GtkWidget* build_persona_page();
    GtkWidget* build_settings_page();

    void select_page(const char* page_name);
    void refresh_home_dynamic();
    void refresh_history_list();
    void populate_audio_devices_async();
    void apply_audio_devices(std::vector<AudioDeviceInfo> devs);
    void sync_device_combo_selection();
    void update_engine_badge(bool online);
    void copy_text_with_feedback(const std::string& text, GtkWidget* btn);
    GtkWidget* create_history_row(const HistoryEntry& entry, bool compact = false);

    static gboolean on_window_delete(GtkWidget* widget, GdkEvent* event, gpointer data);
    static gboolean on_timer_tick(gpointer data);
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
    std::atomic<bool> health_check_in_flight_{false};
    std::atomic<bool> devices_refresh_in_flight_{false};
    bool updating_settings_ui_ = false;
    bool history_showing_empty_ = true;

    UiState ui_state_ = UiState::Hidden;
    std::chrono::steady_clock::time_point record_start_{};

    std::vector<HistoryEntry> history_;
    std::vector<AudioDeviceInfo> devices_;
    std::string search_query_;

    GtkWidget* window_ = nullptr;
    GtkWidget* stack_ = nullptr;
    GtkWidget* nav_home_btn_ = nullptr;
    GtkWidget* nav_history_btn_ = nullptr;
    GtkWidget* nav_persona_btn_ = nullptr;
    GtkWidget* nav_settings_btn_ = nullptr;

    // Sidebar status card
    GtkWidget* engine_dot_ = nullptr;
    GtkWidget* engine_label_ = nullptr;
    GtkWidget* sidebar_record_btn_ = nullptr;

    // Home page dynamic widgets
    GtkWidget* home_hotkey_cap_ = nullptr;
    GtkWidget* home_mode_desc_ = nullptr;
    GtkWidget* home_recent_box_ = nullptr;
    GtkWidget* stat_sessions_lbl_ = nullptr;
    GtkWidget* stat_chars_lbl_ = nullptr;
    GtkWidget* stat_latency_lbl_ = nullptr;
    GtkWidget* home_mic_lbl_ = nullptr;

    // History page widgets
    GtkWidget* search_entry_ = nullptr;
    GtkWidget* history_record_btn_ = nullptr;
    GtkWidget* export_btn_ = nullptr;
    GtkWidget* history_list_box_ = nullptr;

    // Settings page widgets
    GtkWidget* device_combo_ = nullptr;
    GtkWidget* hotkey_combo_ = nullptr;
    GtkWidget* mode_combo_ = nullptr;
    GtkWidget* lang_combo_ = nullptr;
    GtkWidget* paste_check_ = nullptr;
    GtkWidget* restore_clip_check_ = nullptr;
    GtkWidget* polish_check_ = nullptr;
    GtkWidget* sound_cue_check_ = nullptr;

    // User Dictionary widgets (technical style/app-rule details stay hidden in background)
    GtkWidget* dict_word_entry_ = nullptr;
    GtkWidget* dict_alias_entry_ = nullptr;
    GtkWidget* dict_user_flow_ = nullptr;
    GtkWidget* auto_kw_label_ = nullptr;
    GtkWidget* auto_kw_flow_ = nullptr;
    GtkWidget* persona_status_label_ = nullptr;
    PersonaState persona_cache_;

    void load_persona_async();
    void apply_persona_ui(const PersonaState& st);
    void save_dictionary_words(const std::vector<std::string>& words);

    guint ui_tick_id_ = 0;
    guint health_timer_id_ = 0;
    guint search_debounce_id_ = 0;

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

}  // namespace typevoice
