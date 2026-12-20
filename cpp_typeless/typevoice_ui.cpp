#include "typevoice_ui.h"

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <memory>
#include <sstream>
#include <thread>

namespace typevoice {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kHudWidth = 360;
constexpr int kHudHeight = 72;

void cairo_rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
    double rad = std::min(r, std::min(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rad, y + rad, rad, -kPi * 0.5, 0.0);
    cairo_arc(cr, x + w - rad, y + h - rad, rad, 0.0, kPi * 0.5);
    cairo_arc(cr, x + rad, y + h - rad, rad, kPi * 0.5, kPi);
    cairo_arc(cr, x + rad, y + rad, rad, kPi, kPi * 1.5);
    cairo_close_path(cr);
}

std::string format_mmss(int total_sec) {
    if (total_sec < 0) total_sec = 0;
    int m = total_sec / 60;
    int s = total_sec % 60;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", m, s);
    return buf;
}

std::string to_lower_ascii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

void draw_pango_text(cairo_t* cr,
                     const std::string& text,
                     const char* font_desc_str,
                     double x,
                     double y,
                     double r,
                     double g,
                     double b,
                     double a,
                     bool center_y = true) {
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_from_string(font_desc_str);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text.c_str(), -1);

    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    double dy = center_y ? (y - th * 0.5) : y;

    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_move_to(cr, x, dy);
    pango_cairo_show_layout(cr, layout);

    pango_font_description_free(desc);
    g_object_unref(layout);
}

gboolean on_draw_fallback_brand_icon(GtkWidget* /*widget*/, cairo_t* cr, gpointer /*data*/) {
    // 32x32 Midnight Acoustic emblem fallback when PNG icon is not installed yet
    cairo_rounded_rect(cr, 1.0, 1.0, 30.0, 30.0, 8.0);
    cairo_pattern_t* bg = cairo_pattern_create_linear(0, 0, 32, 32);
    cairo_pattern_add_color_stop_rgba(bg, 0.0, 0.09, 0.14, 0.25, 1.0);
    cairo_pattern_add_color_stop_rgba(bg, 1.0, 0.14, 0.16, 0.34, 1.0);
    cairo_set_source(cr, bg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(bg);

    cairo_pattern_t* rim = cairo_pattern_create_linear(0, 0, 32, 32);
    cairo_pattern_add_color_stop_rgba(rim, 0.0, 0.133, 0.827, 0.933, 0.85);
    cairo_pattern_add_color_stop_rgba(rim, 1.0, 0.388, 0.400, 0.945, 0.85);
    cairo_set_source(cr, rim);
    cairo_set_line_width(cr, 1.2);
    cairo_stroke(cr);
    cairo_pattern_destroy(rim);

    // 5 crisp acoustic bars
    const double heights[5] = {8.0, 14.0, 19.0, 14.0, 8.0};
    cairo_pattern_t* bar_pat = cairo_pattern_create_linear(6, 16, 26, 16);
    cairo_pattern_add_color_stop_rgba(bar_pat, 0.0, 0.133, 0.827, 0.933, 1.0);
    cairo_pattern_add_color_stop_rgba(bar_pat, 1.0, 0.388, 0.400, 0.945, 1.0);
    cairo_set_source(cr, bar_pat);
    for (int i = 0; i < 5; ++i) {
        double bx = 7.5 + i * 4.0;
        double bh = heights[i];
        cairo_rounded_rect(cr, bx, 16.0 - bh * 0.5, 2.2, bh, 1.1);
        cairo_fill(cr);
    }
    cairo_pattern_destroy(bar_pat);
    return FALSE;
}

const char* kStudioCss = R"CSS(
window.tv-window {
    background-color: #0B101B;
    color: #E2E8F0;
    font-family: "Inter", "Noto Sans CJK SC", "Ubuntu", "Cantarell", sans-serif;
}

.tv-sidebar {
    background-color: #090D16;
    border-right: 1px solid rgba(148, 163, 184, 0.11);
}

.tv-brand-title {
    font-size: 16px;
    font-weight: 700;
    color: #F8FAFC;
    letter-spacing: 0.2px;
}

.tv-brand-sub {
    font-size: 11px;
    font-weight: 500;
    color: #22D3EE;
    letter-spacing: 0.6px;
}

button.tv-nav-btn {
    background-image: none;
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 10px;
    padding: 10px 14px;
    color: #94A3B8;
    font-size: 13.5px;
    font-weight: 500;
    box-shadow: none;
    transition: all 140ms ease;
}

button.tv-nav-btn:hover {
    background-color: rgba(30, 41, 59, 0.65);
    color: #E2E8F0;
}

button.tv-nav-btn.tv-nav-active {
    background-image: linear-gradient(135deg, rgba(34, 211, 238, 0.14), rgba(99, 102, 241, 0.18));
    border: 1px solid rgba(34, 211, 238, 0.34);
    color: #F8FAFC;
    font-weight: 600;
}

.tv-sidebar-status {
    background-color: #111827;
    border: 1px solid rgba(148, 163, 184, 0.12);
    border-radius: 12px;
    padding: 11px 12px;
}

.tv-status-online {
    color: #10B981;
    font-size: 12px;
    font-weight: 600;
}

.tv-status-offline {
    color: #F43F5E;
    font-size: 12px;
    font-weight: 600;
}

.tv-hotkey-chip {
    background-color: rgba(99, 102, 241, 0.16);
    border: 1px solid rgba(99, 102, 241, 0.36);
    border-radius: 6px;
    padding: 3px 8px;
    color: #C7D2FE;
    font-size: 11px;
    font-family: "JetBrains Mono", "Ubuntu Mono", monospace;
    font-weight: 600;
}

.tv-page {
    background-color: #0B101B;
}

.tv-page-title {
    font-size: 20px;
    font-weight: 700;
    color: #F8FAFC;
}

.tv-page-subtitle {
    font-size: 12.5px;
    color: #64748B;
}

.tv-section-title {
    font-size: 13.5px;
    font-weight: 600;
    color: #CBD5E1;
}

.tv-hero-card {
    background-image: linear-gradient(160deg, #111827 0%, #0E1525 100%);
    border: 1px solid rgba(34, 211, 238, 0.22);
    border-radius: 16px;
    padding: 16px 20px;
}

.tv-metric-card {
    background-color: #111827;
    border: 1px solid rgba(148, 163, 184, 0.11);
    border-radius: 14px;
    padding: 14px 16px;
}

.tv-metric-label {
    font-size: 11.5px;
    font-weight: 500;
    color: #94A3B8;
}

.tv-metric-val {
    font-size: 22px;
    font-weight: 700;
    color: #F8FAFC;
}

.tv-metric-val-cyan {
    color: #22D3EE;
}

.tv-metric-val-indigo {
    color: #818CF8;
}

.tv-metric-val-emerald {
    color: #10B981;
}

.tv-status-pill {
    font-size: 13px;
    color: #94A3B8;
    font-weight: 500;
}

.tv-timer-pill {
    background-color: rgba(15, 23, 42, 0.85);
    border: 1px solid rgba(148, 163, 184, 0.16);
    border-radius: 8px;
    padding: 4px 10px;
    color: #22D3EE;
    font-family: "JetBrains Mono", "Ubuntu Mono", monospace;
    font-size: 13px;
    font-weight: 600;
}

button.tv-record-btn {
    background-image: linear-gradient(135deg, #06B6D4 0%, #6366F1 100%);
    border: none;
    border-radius: 12px;
    padding: 10px 22px;
    color: #FFFFFF;
    font-size: 14px;
    font-weight: 700;
    box-shadow: 0 4px 16px rgba(34, 211, 238, 0.25);
}

button.tv-record-btn:hover {
    background-image: linear-gradient(135deg, #22D3EE 0%, #818CF8 100%);
}

button.tv-record-btn.tv-recording {
    background-image: linear-gradient(135deg, #F43F5E 0%, #6366F1 100%);
    box-shadow: 0 4px 18px rgba(244, 63, 94, 0.35);
}

button.tv-record-btn:disabled {
    opacity: 0.55;
}

.tv-entry-card {
    background-color: #111827;
    border: 1px solid rgba(148, 163, 184, 0.10);
    border-radius: 12px;
    padding: 12px 15px;
}

.tv-entry-card:hover {
    border-color: rgba(34, 211, 238, 0.26);
    background-color: #141D2F;
}

.tv-entry-meta {
    font-size: 11.5px;
    color: #64748B;
    font-family: "JetBrains Mono", "Ubuntu Mono", monospace;
}

.tv-entry-text {
    font-size: 13.5px;
    color: #E2E8F0;
}

button.tv-ghost-btn {
    background-image: none;
    background-color: rgba(30, 41, 59, 0.72);
    border: 1px solid rgba(148, 163, 184, 0.16);
    border-radius: 8px;
    padding: 4px 11px;
    color: #CBD5E1;
    font-size: 12px;
    font-weight: 500;
    box-shadow: none;
}

button.tv-ghost-btn:hover {
    background-color: rgba(34, 211, 238, 0.14);
    border-color: rgba(34, 211, 238, 0.42);
    color: #22D3EE;
}

button.tv-danger-btn {
    background-image: none;
    background-color: rgba(244, 63, 94, 0.10);
    border: 1px solid rgba(244, 63, 94, 0.28);
    border-radius: 8px;
    padding: 4px 11px;
    color: #FDA4AF;
    font-size: 12px;
    font-weight: 500;
    box-shadow: none;
}

button.tv-danger-btn:hover {
    background-color: rgba(244, 63, 94, 0.22);
    border-color: rgba(244, 63, 94, 0.55);
    color: #FFFFFF;
}

.tv-settings-card {
    background-color: #111827;
    border: 1px solid rgba(148, 163, 184, 0.12);
    border-radius: 14px;
    padding: 18px 20px;
}

.tv-field-label {
    font-size: 13px;
    font-weight: 600;
    color: #CBD5E1;
}

.tv-field-hint {
    font-size: 11.5px;
    color: #64748B;
}

entry.tv-search {
    background-color: #111827;
    border: 1px solid rgba(148, 163, 184, 0.20);
    border-radius: 10px;
    padding: 7px 12px;
    color: #F8FAFC;
    font-size: 13px;
    caret-color: #22D3EE;
}

entry.tv-search:focus {
    border-color: #22D3EE;
    box-shadow: 0 0 0 1px rgba(34, 211, 238, 0.35);
}

combobox button.combo {
    background-image: none;
    background-color: #0B101B;
    border: 1px solid rgba(148, 163, 184, 0.22);
    border-radius: 8px;
    color: #F8FAFC;
    padding: 6px 10px;
}

combobox button.combo:hover {
    border-color: rgba(34, 211, 238, 0.45);
}

checkbutton {
    color: #E2E8F0;
    font-size: 13px;
}

.tv-feedback-ok {
    color: #10B981;
    font-size: 12px;
    font-weight: 600;
}

.tv-empty-hint {
    color: #64748B;
    font-size: 13px;
    padding: 24px 12px;
}

scrolledwindow,
viewport {
    background-color: transparent;
    border: none;
}

menu,
.menu,
.context-menu {
    background-color: #0F172A;
    border: 1px solid rgba(148, 163, 184, 0.22);
    border-radius: 10px;
    padding: 4px;
    color: #E2E8F0;
}

menuitem {
    border-radius: 6px;
    padding: 6px 10px;
    color: #E2E8F0;
}

menuitem:hover {
    background-color: rgba(34, 211, 238, 0.16);
    color: #F8FAFC;
}

separator {
    background-color: rgba(148, 163, 184, 0.12);
    min-height: 1px;
}

scrollbar {
    background-color: transparent;
    border: none;
}

scrollbar slider {
    background-color: rgba(148, 163, 184, 0.24);
    border-radius: 999px;
    min-width: 6px;
    min-height: 24px;
}

scrollbar slider:hover {
    background-color: rgba(34, 211, 238, 0.48);
}
)CSS";

}  // namespace

// ============================================================================
// HudOverlay
// ============================================================================

HudOverlay::~HudOverlay() {
    if (tick_id_ != 0) {
        g_source_remove(tick_id_);
        tick_id_ = 0;
    }
    if (window_) {
        gtk_widget_destroy(window_);
        window_ = nullptr;
    }
}

void HudOverlay::init() {
    window_ = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_window_set_title(GTK_WINDOW(window_), "Typevoice HUD");
    gtk_window_set_default_size(GTK_WINDOW(window_), kHudWidth, kHudHeight);
    gtk_window_set_resizable(GTK_WINDOW(window_), FALSE);
    gtk_window_set_decorated(GTK_WINDOW(window_), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(window_), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(window_), FALSE);
    gtk_window_set_focus_on_map(GTK_WINDOW(window_), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window_), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(window_), TRUE);
    gtk_window_set_type_hint(GTK_WINDOW(window_), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
    gtk_window_stick(GTK_WINDOW(window_));
    gtk_widget_set_app_paintable(window_, TRUE);

    GdkScreen* screen = gtk_widget_get_screen(window_);
    GdkVisual* visual = gdk_screen_get_rgba_visual(screen);
    if (visual) {
        gtk_widget_set_visual(window_, visual);
    }

    drawing_area_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(drawing_area_, kHudWidth, kHudHeight);
    gtk_container_add(GTK_CONTAINER(window_), drawing_area_);
    g_signal_connect(drawing_area_, "draw", G_CALLBACK(HudOverlay::on_draw), this);

    bars_.fill(0.15);
    tick_id_ = g_timeout_add(33, HudOverlay::on_tick, this);
}

void HudOverlay::set_rms_source(std::atomic<float>* rms) {
    rms_source_ = rms;
}

void HudOverlay::set_state(UiState state, const std::string& label) {
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        state_ = state;
        label_ = label;
        ++state_gen_;
    }
    g_idle_add(HudOverlay::on_apply_state, this);
}

void HudOverlay::reposition() {
    if (!window_) return;
    GdkDisplay* display = gdk_display_get_default();
    if (!display) return;
    GdkMonitor* mon = gdk_display_get_primary_monitor(display);
    if (!mon) mon = gdk_display_get_monitor(display, 0);
    if (!mon) return;

    GdkRectangle wa{};
    gdk_monitor_get_workarea(mon, &wa);
    int x = wa.x + (wa.width - kHudWidth) / 2;
    int y = wa.y + wa.height - kHudHeight - 34;
    gtk_window_move(GTK_WINDOW(window_), x, y);
}

struct AutoHidePayload {
    HudOverlay* hud;
    uint64_t expected_gen;
};

gboolean HudOverlay::on_auto_hide(gpointer data) {
    std::unique_ptr<AutoHidePayload> p(static_cast<AutoHidePayload*>(data));
    bool should_hide = false;
    {
        std::lock_guard<std::mutex> lk(p->hud->state_mtx_);
        if (p->hud->state_gen_ == p->expected_gen) {
            p->hud->state_ = UiState::Hidden;
            should_hide = true;
        }
    }
    if (should_hide && p->hud->window_) {
        gtk_widget_hide(p->hud->window_);
    }
    return G_SOURCE_REMOVE;
}

gboolean HudOverlay::on_apply_state(gpointer data) {
    auto* self = static_cast<HudOverlay*>(data);
    UiState st;
    uint64_t gen;
    {
        std::lock_guard<std::mutex> lk(self->state_mtx_);
        st = self->state_;
        gen = self->state_gen_;
    }

    if (!self->window_) return G_SOURCE_REMOVE;

    if (st == UiState::Hidden) {
        gtk_widget_hide(self->window_);
        return G_SOURCE_REMOVE;
    }

    if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
        self->record_start_ = std::chrono::steady_clock::now();
    }

    self->reposition();
    gtk_widget_show_all(self->window_);
    if (self->drawing_area_) {
        gtk_widget_queue_draw(self->drawing_area_);
    }

    if (st == UiState::Done) {
        g_timeout_add(1300, HudOverlay::on_auto_hide, new AutoHidePayload{self, gen});
    } else if (st == UiState::Error) {
        g_timeout_add(2600, HudOverlay::on_auto_hide, new AutoHidePayload{self, gen});
    }
    return G_SOURCE_REMOVE;
}

gboolean HudOverlay::on_tick(gpointer data) {
    auto* self = static_cast<HudOverlay*>(data);
    UiState st;
    {
        std::lock_guard<std::mutex> lk(self->state_mtx_);
        st = self->state_;
    }
    if (st == UiState::Hidden || !self->window_ || !gtk_widget_get_visible(self->window_)) {
        return G_SOURCE_CONTINUE;
    }

    self->phase_ += 0.14;
    self->spinner_angle_ += 0.19;

    if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
        float raw_rms = self->rms_source_ ? self->rms_source_->load() : 0.0f;
        double norm = std::min(1.0, std::pow(static_cast<double>(raw_rms) * 8.5, 0.68));
        constexpr int kBars = 18;
        double mid = (kBars - 1) * 0.5;
        for (int i = 0; i < kBars; ++i) {
            double dist = std::abs(i - mid) / mid;  // 0 at center, 1 at edge
            double envelope = std::cos(dist * kPi * 0.44);
            double wave = 0.55 + 0.45 * std::sin(self->phase_ * 1.45 - dist * 4.2 + (i % 3) * 0.7);
            double target = std::clamp(0.14 + (0.12 + 0.86 * norm) * envelope * wave, 0.12, 1.0);
            self->bars_[static_cast<size_t>(i)] =
                self->bars_[static_cast<size_t>(i)] * 0.56 + target * 0.44;
        }
    }

    if (self->drawing_area_) {
        gtk_widget_queue_draw(self->drawing_area_);
    }
    return G_SOURCE_CONTINUE;
}

gboolean HudOverlay::on_draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
    auto* self = static_cast<HudOverlay*>(data);
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);
    self->draw_pill(cr, w, h);
    return FALSE;
}

void HudOverlay::draw_pill(cairo_t* cr, int w, int h) {
    // Clear transparent canvas
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
    cairo_paint(cr);
    cairo_restore(cr);

    UiState st;
    std::string lbl;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        st = state_;
        lbl = label_;
    }

    const double pad = 7.0;
    const double px = pad;
    const double py = pad;
    const double pw = static_cast<double>(w) - pad * 2.0;
    const double ph = static_cast<double>(h) - pad * 2.0;
    const double radius = ph * 0.5;

    // Outer ambient rim glow
    cairo_save(cr);
    cairo_rounded_rect(cr, px - 1.5, py - 1.5, pw + 3.0, ph + 3.0, radius + 1.5);
    if (st == UiState::Done) {
        cairo_set_source_rgba(cr, 0.063, 0.725, 0.506, 0.28);
    } else if (st == UiState::Error) {
        cairo_set_source_rgba(cr, 0.957, 0.247, 0.369, 0.28);
    } else {
        cairo_pattern_t* glow = cairo_pattern_create_linear(px, py, px + pw, py + ph);
        cairo_pattern_add_color_stop_rgba(glow, 0.0, 0.133, 0.827, 0.933, 0.26);
        cairo_pattern_add_color_stop_rgba(glow, 1.0, 0.388, 0.400, 0.945, 0.26);
        cairo_set_source(cr, glow);
        cairo_set_line_width(cr, 4.0);
        cairo_stroke(cr);
        cairo_pattern_destroy(glow);
        goto after_glow;
    }
    cairo_set_line_width(cr, 4.0);
    cairo_stroke(cr);
after_glow:
    cairo_restore(cr);

    // Deep midnight glass pill fill
    cairo_rounded_rect(cr, px, py, pw, ph, radius);
    cairo_pattern_t* bg = cairo_pattern_create_linear(px, py, px, py + ph);
    cairo_pattern_add_color_stop_rgba(bg, 0.0, 0.067, 0.098, 0.165, 0.94);
    cairo_pattern_add_color_stop_rgba(bg, 1.0, 0.043, 0.063, 0.106, 0.96);
    cairo_set_source(cr, bg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(bg);

    // Crisp rim stroke
    if (st == UiState::Done) {
        cairo_set_source_rgba(cr, 0.063, 0.725, 0.506, 0.78);
    } else if (st == UiState::Error) {
        cairo_set_source_rgba(cr, 0.957, 0.247, 0.369, 0.78);
    } else {
        cairo_pattern_t* rim = cairo_pattern_create_linear(px, py, px + pw, py);
        cairo_pattern_add_color_stop_rgba(rim, 0.0, 0.133, 0.827, 0.933, 0.72);
        cairo_pattern_add_color_stop_rgba(rim, 0.55, 0.388, 0.400, 0.945, 0.62);
        cairo_pattern_add_color_stop_rgba(rim, 1.0, 0.133, 0.827, 0.933, 0.52);
        cairo_set_source(cr, rim);
        cairo_set_line_width(cr, 1.4);
        cairo_stroke(cr);
        cairo_pattern_destroy(rim);
        goto after_rim;
    }
    cairo_set_line_width(cr, 1.4);
    cairo_stroke(cr);
after_rim:

    const double cy = py + ph * 0.5;

    if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
        // 1. Breathing cyan-to-indigo halo dot
        const double dot_x = px + 26.0;
        double pulse = 0.5 + 0.5 * std::sin(phase_ * 1.15);
        cairo_arc(cr, dot_x, cy, 8.5 + pulse * 4.5, 0.0, 2.0 * kPi);
        cairo_set_source_rgba(cr, 0.133, 0.827, 0.933, 0.14 + 0.14 * (1.0 - pulse));
        cairo_fill(cr);

        cairo_arc(cr, dot_x, cy, 6.2 + pulse * 1.6, 0.0, 2.0 * kPi);
        cairo_set_source_rgba(cr, 0.388, 0.400, 0.945, 0.32);
        cairo_fill(cr);

        cairo_pattern_t* core = cairo_pattern_create_radial(dot_x - 1.2, cy - 1.2, 0.5, dot_x, cy, 5.2);
        cairo_pattern_add_color_stop_rgba(core, 0.0, 0.72, 0.97, 1.0, 1.0);
        cairo_pattern_add_color_stop_rgba(core, 0.55, 0.133, 0.827, 0.933, 1.0);
        cairo_pattern_add_color_stop_rgba(core, 1.0, 0.388, 0.400, 0.945, 1.0);
        cairo_arc(cr, dot_x, cy, 4.8, 0.0, 2.0 * kPi);
        cairo_set_source(cr, core);
        cairo_fill(cr);
        cairo_pattern_destroy(core);

        // 2. Live mm:ss timer + subtle status text
        int elapsed_sec = static_cast<int>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - record_start_)
                .count());
        draw_pango_text(cr, format_mmss(elapsed_sec), "Monospace Bold 11.5",
                        px + 45.0, cy - 7.5, 0.97, 0.98, 0.99, 0.98, true);
        std::string sub = lbl.empty() ? (st == UiState::RecordingHandsFree ? "免提聆听" : "聆听中") : lbl;
        draw_pango_text(cr, sub, "Sans 8.5",
                        px + 45.0, cy + 9.5, 0.58, 0.64, 0.72, 0.95, true);

        // 3. 18-bar smooth rounded symmetric cyan-to-indigo waveform
        constexpr int kBars = 18;
        const double wave_x0 = px + 118.0;
        const double wave_w = pw - 138.0;
        const double step = wave_w / static_cast<double>(kBars);
        const double bar_w = std::max(3.2, step * 0.48);
        const double max_bar_h = ph - 20.0;

        cairo_pattern_t* wf = cairo_pattern_create_linear(wave_x0, cy, wave_x0 + wave_w, cy);
        cairo_pattern_add_color_stop_rgba(wf, 0.0, 0.133, 0.827, 0.933, 0.96);
        cairo_pattern_add_color_stop_rgba(wf, 0.5, 0.310, 0.620, 0.960, 0.98);
        cairo_pattern_add_color_stop_rgba(wf, 1.0, 0.388, 0.400, 0.945, 0.96);
        cairo_set_source(cr, wf);

        for (int i = 0; i < kBars; ++i) {
            double bh = std::max(4.5, bars_[static_cast<size_t>(i)] * max_bar_h);
            double bx = wave_x0 + i * step + (step - bar_w) * 0.5;
            double by = cy - bh * 0.5;
            cairo_rounded_rect(cr, bx, by, bar_w, bh, bar_w * 0.5);
            cairo_fill(cr);
        }
        cairo_pattern_destroy(wf);
    } else if (st == UiState::Processing) {
        // Rotating electric-cyan spinner arc
        const double sx = px + 112.0;
        const double sr = 11.5;

        cairo_arc(cr, sx, cy, sr, 0.0, 2.0 * kPi);
        cairo_set_source_rgba(cr, 0.388, 0.400, 0.945, 0.24);
        cairo_set_line_width(cr, 3.0);
        cairo_stroke(cr);

        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_arc(cr, sx, cy, sr, spinner_angle_, spinner_angle_ + kPi * 1.35);
        cairo_set_source_rgba(cr, 0.133, 0.827, 0.933, 0.98);
        cairo_set_line_width(cr, 3.0);
        cairo_stroke(cr);

        std::string text = lbl.empty() ? "识别中..." : lbl;
        draw_pango_text(cr, text, "Sans Bold 11.5",
                        sx + 24.0, cy, 0.92, 0.95, 0.99, 0.98, true);
    } else if (st == UiState::Done) {
        // Emerald glowing badge with crisp checkmark
        const double cx = px + 124.0;
        cairo_arc(cr, cx, cy, 13.0, 0.0, 2.0 * kPi);
        cairo_set_source_rgba(cr, 0.063, 0.725, 0.506, 0.20);
        cairo_fill(cr);

        cairo_arc(cr, cx, cy, 10.5, 0.0, 2.0 * kPi);
        cairo_set_source_rgba(cr, 0.063, 0.725, 0.506, 0.95);
        cairo_set_line_width(cr, 1.8);
        cairo_stroke(cr);

        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_move_to(cr, cx - 4.8, cy + 0.4);
        cairo_line_to(cr, cx - 1.2, cy + 4.0);
        cairo_line_to(cr, cx + 5.2, cy - 3.6);
        cairo_set_source_rgba(cr, 0.204, 0.827, 0.600, 1.0);
        cairo_set_line_width(cr, 2.4);
        cairo_stroke(cr);

        std::string text = lbl.empty() ? "已输入" : lbl;
        draw_pango_text(cr, text, "Sans Bold 11.5",
                        cx + 22.0, cy, 0.88, 0.99, 0.94, 0.98, true);
    } else if (st == UiState::Error) {
        const double cx = px + 36.0;
        cairo_arc(cr, cx, cy, 11.0, 0.0, 2.0 * kPi);
        cairo_set_source_rgba(cr, 0.957, 0.247, 0.369, 0.22);
        cairo_fill(cr);

        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr, cx - 4.0, cy - 4.0);
        cairo_line_to(cr, cx + 4.0, cy + 4.0);
        cairo_move_to(cr, cx + 4.0, cy - 4.0);
        cairo_line_to(cr, cx - 4.0, cy + 4.0);
        cairo_set_source_rgba(cr, 0.98, 0.44, 0.52, 1.0);
        cairo_set_line_width(cr, 2.2);
        cairo_stroke(cr);

        std::string text = lbl.empty() ? "服务未连接" : lbl;
        draw_pango_text(cr, text, "Sans Bold 10.5",
                        cx + 20.0, cy, 0.99, 0.82, 0.85, 0.98, true);
    }
}

// ============================================================================
// MainWindow
// ============================================================================

MainWindow::~MainWindow() {
    shutdown();
}

void MainWindow::shutdown() {
    alive_.store(false);
    if (hero_tick_id_ != 0) {
        g_source_remove(hero_tick_id_);
        hero_tick_id_ = 0;
    }
    if (health_poll_id_ != 0) {
        g_source_remove(health_poll_id_);
        health_poll_id_ = 0;
    }
    if (export_clear_id_ != 0) {
        g_source_remove(export_clear_id_);
        export_clear_id_ = 0;
    }
    if (saved_clear_id_ != 0) {
        g_source_remove(saved_clear_id_);
        saved_clear_id_ = 0;
    }
    cleanup_status_notifier();
}

void MainWindow::apply_css() {
    GtkCssProvider* provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, kStudioCss, -1, nullptr);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}

std::string MainWindow::find_icon_path() const {
    const char* candidates[] = {
        "/usr/share/icons/hicolor/256x256/apps/typevoice.png",
        "/usr/share/pixmaps/typevoice.png",
        "./assets/typevoice-icon.png",
        "../assets/typevoice-icon.png",
    };
    for (const char* path : candidates) {
        if (g_file_test(path, G_FILE_TEST_EXISTS)) {
            return path;
        }
    }
    return "";
}

std::string MainWindow::hotkey_display_name(const std::string& hk) {
    if (hk == "ralt" || hk == "right_alt") return "Right Alt";
    if (hk == "rctrl" || hk == "right_ctrl") return "Right Ctrl";
    if (hk == "f9") return "F9";
    if (hk == "f8") return "F8";
    if (hk == "super_r" || hk == "rsuper") return "Right Super";
    if (hk == "caps" || hk == "capslock") return "Caps Lock";
    return hk.empty() ? "Right Alt" : hk;
}

void MainWindow::init(Config* cfg,
                      std::mutex* cfg_mtx,
                      std::atomic<float>* live_rms,
                      std::function<void()> on_toggle_record,
                      std::function<void()> on_hotkey_changed) {
    cfg_ = cfg;
    cfg_mtx_ = cfg_mtx;
    live_rms_ = live_rms;
    on_toggle_record_ = std::move(on_toggle_record);
    on_hotkey_changed_ = std::move(on_hotkey_changed);

    hero_bars_.fill(0.14);
    history_ = load_history_file();

    apply_css();

    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window_), "Typevoice — Local Acoustic Studio");
    gtk_window_set_default_size(GTK_WINDOW(window_), 820, 600);
    gtk_widget_set_size_request(window_, 720, 520);
    gtk_window_set_resizable(GTK_WINDOW(window_), TRUE);
    gtk_window_set_position(GTK_WINDOW(window_), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(window_), "tv-window");

    std::string icon_path = find_icon_path();
    if (!icon_path.empty()) {
        gtk_window_set_icon_from_file(GTK_WINDOW(window_), icon_path.c_str(), nullptr);
    }

    g_signal_connect(window_, "delete-event", G_CALLBACK(MainWindow::on_window_delete), this);

    // 2-pane studio root
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_container_add(GTK_CONTAINER(window_), root);

    GtkWidget* sidebar = build_sidebar();
    gtk_box_pack_start(GTK_BOX(root), sidebar, FALSE, FALSE, 0);

    stack_ = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack_), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack_), 180);
    gtk_box_pack_start(GTK_BOX(root), stack_, TRUE, TRUE, 0);

    gtk_stack_add_named(GTK_STACK(stack_), build_home_page(), "home");
    gtk_stack_add_named(GTK_STACK(stack_), build_history_page(), "history");
    gtk_stack_add_named(GTK_STACK(stack_), build_settings_page(), "settings");

    select_page("home");
    refresh_metrics();
    refresh_recent_list();
    refresh_history_list();
    update_hotkey_chip();

    // 30 FPS acoustic hero animation
    hero_tick_id_ = g_timeout_add(33, MainWindow::on_hero_tick, this);

    // Immediate health check + 3s polling
    trigger_health_check_async();
    health_poll_id_ = g_timeout_add_seconds(3, MainWindow::on_health_poll_timer, this);

    // Register Ubuntu GNOME top-right System Tray icon (D-Bus StatusNotifierItem)
    init_status_notifier();

    bool start_hidden = false;
    if (cfg_ && cfg_mtx_) {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        start_hidden = cfg_->start_hidden;
    }
    if (!start_hidden) {
        gtk_widget_show_all(window_);
    } else {
        gtk_widget_realize(window_);
    }
}

void MainWindow::present() {
    if (!window_) return;
    gtk_widget_show_all(window_);
    gtk_window_deiconify(GTK_WINDOW(window_));
    gtk_window_present(GTK_WINDOW(window_));
}

void MainWindow::toggle_visibility() {
    if (!window_) return;
    if (gtk_widget_get_visible(window_)) {
        gtk_widget_hide(window_);
    } else {
        present();
    }
}

namespace {

const char* kSniIntrospectionXml = R"XML(
<node>
  <interface name="org.kde.StatusNotifierItem">
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="WindowId" type="u" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconThemePath" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="OverlayIconName" type="s" access="read"/>
    <property name="OverlayIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionIconName" type="s" access="read"/>
    <property name="AttentionIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionMovieName" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <method name="ContextMenu">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="Activate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="SecondaryActivate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="Scroll">
      <arg name="delta" type="i" direction="in"/>
      <arg name="orientation" type="s" direction="in"/>
    </method>
    <signal name="NewTitle"/>
    <signal name="NewIcon"/>
    <signal name="NewAttentionIcon"/>
    <signal name="NewOverlayIcon"/>
    <signal name="NewToolTip"/>
    <signal name="NewStatus">
      <arg name="status" type="s"/>
    </signal>
  </interface>
</node>
)XML";

}  // namespace

GVariant* MainWindow::build_sni_icon_pixmap() const {
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("a(iiay)"));

    std::string icon_path = find_icon_path();
    if (!icon_path.empty()) {
        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(icon_path.c_str(), 32, 32, TRUE, nullptr);
        if (pb) {
            int w = gdk_pixbuf_get_width(pb);
            int h = gdk_pixbuf_get_height(pb);
            int n_ch = gdk_pixbuf_get_n_channels(pb);
            int stride = gdk_pixbuf_get_rowstride(pb);
            const guchar* pixels = gdk_pixbuf_get_pixels(pb);

            // StatusNotifierItem expects network-byte-order ARGB32 (A, R, G, B)
            std::vector<uint8_t> argb(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
            for (int y = 0; y < h; ++y) {
                const guchar* row = pixels + y * stride;
                for (int x = 0; x < w; ++x) {
                    const guchar* px = row + x * n_ch;
                    size_t dst = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
                    argb[dst + 0] = (n_ch >= 4) ? px[3] : 255;
                    argb[dst + 1] = px[0];
                    argb[dst + 2] = px[1];
                    argb[dst + 3] = px[2];
                }
            }
            GVariant* bytes = g_variant_new_fixed_array(
                G_VARIANT_TYPE_BYTE, argb.data(), argb.size(), sizeof(uint8_t));
            g_variant_builder_add(&builder, "(ii@ay)", w, h, bytes);
            g_object_unref(pb);
            return g_variant_builder_end(&builder);
        }
    }

    // Fallback: render a crisp 32x32 Midnight Acoustic emblem via Cairo
    constexpr int kSize = 32;
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, kSize, kSize);
    cairo_t* cr = cairo_create(surf);
    on_draw_fallback_brand_icon(nullptr, cr, nullptr);
    cairo_destroy(cr);
    cairo_surface_flush(surf);

    const unsigned char* data = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    std::vector<uint8_t> argb(static_cast<size_t>(kSize * kSize * 4));
    for (int y = 0; y < kSize; ++y) {
        const auto* row = reinterpret_cast<const uint32_t*>(data + y * stride);
        for (int x = 0; x < kSize; ++x) {
            uint32_t p = row[x];  // native-endian premultiplied ARGB
            uint8_t a = static_cast<uint8_t>((p >> 24) & 0xFF);
            uint8_t r = static_cast<uint8_t>((p >> 16) & 0xFF);
            uint8_t g = static_cast<uint8_t>((p >> 8) & 0xFF);
            uint8_t b = static_cast<uint8_t>(p & 0xFF);
            size_t dst = static_cast<size_t>((y * kSize + x) * 4);
            argb[dst + 0] = a;
            argb[dst + 1] = r;
            argb[dst + 2] = g;
            argb[dst + 3] = b;
        }
    }
    cairo_surface_destroy(surf);

    GVariant* bytes = g_variant_new_fixed_array(
        G_VARIANT_TYPE_BYTE, argb.data(), argb.size(), sizeof(uint8_t));
    g_variant_builder_add(&builder, "(ii@ay)", kSize, kSize, bytes);
    return g_variant_builder_end(&builder);
}

void MainWindow::register_with_sni_watcher() {
    if (!dbus_conn_) return;
    const char* unique_name = g_dbus_connection_get_unique_name(dbus_conn_);
    if (!unique_name) return;

    g_dbus_connection_call(
        dbus_conn_,
        "org.kde.StatusNotifierWatcher",
        "/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher",
        "RegisterStatusNotifierItem",
        g_variant_new("(s)", unique_name),
        nullptr,
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        nullptr,
        nullptr,
        nullptr);
}

void MainWindow::init_status_notifier() {
    GError* err = nullptr;
    dbus_conn_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
    if (!dbus_conn_) {
        if (err) g_error_free(err);
        return;
    }

    sni_node_info_ = g_dbus_node_info_new_for_xml(kSniIntrospectionXml, &err);
    if (!sni_node_info_) {
        if (err) g_error_free(err);
        cleanup_status_notifier();
        return;
    }

    static const GDBusInterfaceVTable kSniVtable = {
        // method_call
        +[](GDBusConnection* /*conn*/,
            const gchar* /*sender*/,
            const gchar* /*object_path*/,
            const gchar* /*interface_name*/,
            const gchar* method_name,
            GVariant* /*parameters*/,
            GDBusMethodInvocation* invocation,
            gpointer user_data) {
            auto* self = static_cast<MainWindow*>(user_data);
            std::string method(method_name ? method_name : "");
            if (method == "Activate" || method == "SecondaryActivate" || method == "ContextMenu") {
                if (self && self->alive_.load()) {
                    self->toggle_visibility();
                }
            }
            g_dbus_method_invocation_return_value(invocation, nullptr);
        },
        // get_property
        +[](GDBusConnection* /*conn*/,
            const gchar* /*sender*/,
            const gchar* /*object_path*/,
            const gchar* /*interface_name*/,
            const gchar* property_name,
            GError** /*error*/,
            gpointer user_data) -> GVariant* {
            auto* self = static_cast<MainWindow*>(user_data);
            std::string prop(property_name ? property_name : "");
            if (prop == "Category") return g_variant_new_string("ApplicationStatus");
            if (prop == "Id") return g_variant_new_string("typevoice");
            if (prop == "Title") return g_variant_new_string("Typevoice");
            if (prop == "Status") return g_variant_new_string("Active");
            if (prop == "WindowId") return g_variant_new_uint32(0);
            if (prop == "IconName") return g_variant_new_string("typevoice");
            if (prop == "IconThemePath") {
                if (g_file_test("/usr/share/icons/hicolor/256x256/apps/typevoice.png", G_FILE_TEST_EXISTS)) {
                    return g_variant_new_string("/usr/share/icons/hicolor/256x256/apps");
                }
                if (g_file_test("/usr/share/pixmaps/typevoice.png", G_FILE_TEST_EXISTS)) {
                    return g_variant_new_string("/usr/share/pixmaps");
                }
                return g_variant_new_string("");
            }
            if (prop == "IconPixmap") {
                return self ? self->build_sni_icon_pixmap()
                            : g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0);
            }
            if (prop == "OverlayIconName") return g_variant_new_string("");
            if (prop == "OverlayIconPixmap") {
                return g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0);
            }
            if (prop == "AttentionIconName") return g_variant_new_string("");
            if (prop == "AttentionIconPixmap") {
                return g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0);
            }
            if (prop == "AttentionMovieName") return g_variant_new_string("");
            if (prop == "ToolTip") {
                GVariant* empty_px = g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0);
                return g_variant_new("(s@a(iiay)ss)",
                                     "typevoice",
                                     empty_px,
                                     "Typevoice",
                                     "本地 GPU 实时语音听写 — 点击显示/隐藏窗口");
            }
            if (prop == "ItemIsMenu") return g_variant_new_boolean(FALSE);
            if (prop == "Menu") return g_variant_new_object_path("/NO_DBUSMENU");
            return nullptr;
        },
        // set_property
        nullptr,
        {nullptr},
    };

    sni_reg_id_ = g_dbus_connection_register_object(
        dbus_conn_,
        "/StatusNotifierItem",
        sni_node_info_->interfaces[0],
        &kSniVtable,
        this,
        nullptr,
        &err);
    if (sni_reg_id_ == 0) {
        if (err) g_error_free(err);
        cleanup_status_notifier();
        return;
    }

    // Watch StatusNotifierWatcher so we automatically register (and re-register on GNOME Shell restart)
    sni_watcher_id_ = g_bus_watch_name_on_connection(
        dbus_conn_,
        "org.kde.StatusNotifierWatcher",
        G_BUS_NAME_WATCHER_FLAGS_NONE,
        +[](GDBusConnection* /*conn*/, const gchar* /*name*/, const gchar* /*owner*/, gpointer data) {
            auto* self = static_cast<MainWindow*>(data);
            if (self && self->alive_.load()) {
                self->register_with_sni_watcher();
            }
        },
        nullptr,
        this,
        nullptr);
}

void MainWindow::cleanup_status_notifier() {
    if (sni_watcher_id_ != 0) {
        g_bus_unwatch_name(sni_watcher_id_);
        sni_watcher_id_ = 0;
    }
    if (dbus_conn_ && sni_reg_id_ != 0) {
        g_dbus_connection_unregister_object(dbus_conn_, sni_reg_id_);
        sni_reg_id_ = 0;
    }
    if (sni_node_info_) {
        g_dbus_node_info_unref(sni_node_info_);
        sni_node_info_ = nullptr;
    }
    if (dbus_conn_) {
        g_object_unref(dbus_conn_);
        dbus_conn_ = nullptr;
    }
}

gboolean MainWindow::on_window_delete(GtkWidget* widget, GdkEvent* /*event*/, gpointer /*data*/) {
    // Hide to background so global hotkey keeps working
    gtk_widget_hide(widget);
    return TRUE;
}

GtkWidget* MainWindow::build_sidebar() {
    GtkWidget* sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_size_request(sidebar, 196, -1);
    gtk_style_context_add_class(gtk_widget_get_style_context(sidebar), "tv-sidebar");
    gtk_container_set_border_width(GTK_CONTAINER(sidebar), 14);

    // Brand header: 32x32 icon + title + subtitle
    GtkWidget* brand_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_top(brand_row, 4);
    gtk_widget_set_margin_bottom(brand_row, 14);

    std::string icon_path = find_icon_path();
    bool loaded_icon = false;
    if (!icon_path.empty()) {
        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(icon_path.c_str(), 32, 32, TRUE, nullptr);
        if (pb) {
            GtkWidget* img = gtk_image_new_from_pixbuf(pb);
            gtk_box_pack_start(GTK_BOX(brand_row), img, FALSE, FALSE, 0);
            g_object_unref(pb);
            loaded_icon = true;
        }
    }
    if (!loaded_icon) {
        GtkWidget* fallback_icon = gtk_drawing_area_new();
        gtk_widget_set_size_request(fallback_icon, 32, 32);
        g_signal_connect(fallback_icon, "draw", G_CALLBACK(on_draw_fallback_brand_icon), nullptr);
        gtk_box_pack_start(GTK_BOX(brand_row), fallback_icon, FALSE, FALSE, 0);
    }

    GtkWidget* brand_text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    GtkWidget* title_lbl = gtk_label_new("Typevoice");
    gtk_widget_set_halign(title_lbl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title_lbl), "tv-brand-title");

    GtkWidget* sub_lbl = gtk_label_new("Local Studio");
    gtk_widget_set_halign(sub_lbl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub_lbl), "tv-brand-sub");

    gtk_box_pack_start(GTK_BOX(brand_text), title_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brand_text), sub_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brand_row), brand_text, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(sidebar), brand_row, FALSE, FALSE, 0);

    // 3 navigation buttons
    auto make_nav_btn = [&](const char* label, const char* page_name) -> GtkWidget* {
        GtkWidget* btn = gtk_button_new_with_label(label);
        gtk_widget_set_halign(btn, GTK_ALIGN_FILL);
        GtkWidget* child = gtk_bin_get_child(GTK_BIN(btn));
        if (child) gtk_widget_set_halign(child, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(btn), "tv-nav-btn");
        g_object_set_data(G_OBJECT(btn), "tv-page", const_cast<char*>(page_name));
        g_signal_connect(btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
            auto* self = static_cast<MainWindow*>(data);
            const char* page = static_cast<const char*>(g_object_get_data(G_OBJECT(b), "tv-page"));
            if (page) self->select_page(page);
        }), this);
        return btn;
    };

    nav_home_btn_ = make_nav_btn("🎙  听写工作台", "home");
    nav_history_btn_ = make_nav_btn("☰  全部记录", "history");
    nav_settings_btn_ = make_nav_btn("⚙  设置与外设", "settings");

    gtk_box_pack_start(GTK_BOX(sidebar), nav_home_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sidebar), nav_history_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sidebar), nav_settings_btn_, FALSE, FALSE, 0);

    // Spacer
    GtkWidget* spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(sidebar), spacer, TRUE, TRUE, 0);

    // Bottom GPU engine status card + active hotkey chip
    GtkWidget* status_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(status_card), "tv-sidebar-status");

    engine_status_label_ = gtk_label_new("● 检测引擎中...");
    gtk_widget_set_halign(engine_status_label_, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(engine_status_label_), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(engine_status_label_), "tv-status-offline");

    hotkey_chip_label_ = gtk_label_new("热键: Right Alt");
    gtk_widget_set_halign(hotkey_chip_label_, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(hotkey_chip_label_), "tv-hotkey-chip");

    gtk_box_pack_start(GTK_BOX(status_card), engine_status_label_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status_card), hotkey_chip_label_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sidebar), status_card, FALSE, FALSE, 0);

    return sidebar;
}

void MainWindow::select_page(const char* page_name) {
    if (!stack_) return;
    gtk_stack_set_visible_child_name(GTK_STACK(stack_), page_name);

    auto set_active = [](GtkWidget* btn, bool active) {
        if (!btn) return;
        GtkStyleContext* ctx = gtk_widget_get_style_context(btn);
        if (active) {
            gtk_style_context_add_class(ctx, "tv-nav-active");
        } else {
            gtk_style_context_remove_class(ctx, "tv-nav-active");
        }
    };

    std::string p(page_name);
    set_active(nav_home_btn_, p == "home");
    set_active(nav_history_btn_, p == "history");
    set_active(nav_settings_btn_, p == "settings");
}

GtkWidget* MainWindow::build_home_page() {
    GtkWidget* scroller = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);

    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_style_context_add_class(gtk_widget_get_style_context(page), "tv-page");
    gtk_container_set_border_width(GTK_CONTAINER(page), 22);
    gtk_container_add(GTK_CONTAINER(scroller), page);

    // Header
    GtkWidget* header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget* title = gtk_label_new("听写工作台");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "tv-page-title");
    GtkWidget* subtitle = gtk_label_new("本地 GPU 实时语音听写 · 零云端上传 · 毫秒级上屏");
    gtk_widget_set_halign(subtitle, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(subtitle), "tv-page-subtitle");
    gtk_box_pack_start(GTK_BOX(header), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(header), subtitle, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), header, FALSE, FALSE, 0);

    // Signature Acoustic Hero Card
    GtkWidget* hero = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_style_context_add_class(gtk_widget_get_style_context(hero), "tv-hero-card");

    hero_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(hero_canvas_, -1, 128);
    g_signal_connect(hero_canvas_, "draw", G_CALLBACK(MainWindow::on_hero_draw), this);
    gtk_box_pack_start(GTK_BOX(hero), hero_canvas_, FALSE, FALSE, 0);

    // Hero bottom control bar
    GtkWidget* ctrl_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);

    record_btn_ = gtk_button_new_with_label("●  开始听写");
    gtk_style_context_add_class(gtk_widget_get_style_context(record_btn_), "tv-record-btn");
    g_signal_connect(record_btn_, "clicked", G_CALLBACK(+[](GtkButton* /*b*/, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->on_toggle_record_) self->on_toggle_record_();
    }), this);

    status_label_ = gtk_label_new("就绪 · 按全局热键或点击按钮开始");
    gtk_widget_set_halign(status_label_, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(status_label_), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(status_label_), "tv-status-pill");

    timer_label_ = gtk_label_new("00:00");
    gtk_style_context_add_class(gtk_widget_get_style_context(timer_label_), "tv-timer-pill");

    gtk_box_pack_start(GTK_BOX(ctrl_row), record_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ctrl_row), status_label_, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(ctrl_row), timer_label_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hero), ctrl_row, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(page), hero, FALSE, FALSE, 0);

    // 3 Metric Cards Row
    GtkWidget* metrics_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_set_homogeneous(GTK_BOX(metrics_row), TRUE);

    auto make_metric = [](const char* label, const char* accent_cls, GtkWidget** out_val) -> GtkWidget* {
        GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_style_context_add_class(gtk_widget_get_style_context(card), "tv-metric-card");

        GtkWidget* lbl = gtk_label_new(label);
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(lbl), "tv-metric-label");

        GtkWidget* val = gtk_label_new("0");
        gtk_widget_set_halign(val, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(val), "tv-metric-val");
        gtk_style_context_add_class(gtk_widget_get_style_context(val), accent_cls);

        gtk_box_pack_start(GTK_BOX(card), lbl, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(card), val, FALSE, FALSE, 0);
        *out_val = val;
        return card;
    };

    gtk_box_pack_start(GTK_BOX(metrics_row),
                       make_metric("累计字数", "tv-metric-val-cyan", &metric_chars_val_),
                       TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(metrics_row),
                       make_metric("听写次数", "tv-metric-val-indigo", &metric_sessions_val_),
                       TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(metrics_row),
                       make_metric("平均延迟", "tv-metric-val-emerald", &metric_latency_val_),
                       TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(page), metrics_row, FALSE, FALSE, 0);

    // Recent 5 entries section
    GtkWidget* recent_hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* recent_title = gtk_label_new("最近听写");
    gtk_widget_set_halign(recent_title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(recent_title), "tv-section-title");

    GtkWidget* view_all_btn = gtk_button_new_with_label("查看全部 →");
    gtk_style_context_add_class(gtk_widget_get_style_context(view_all_btn), "tv-ghost-btn");
    g_signal_connect(view_all_btn, "clicked", G_CALLBACK(+[](GtkButton* /*b*/, gpointer data) {
        static_cast<MainWindow*>(data)->select_page("history");
    }), this);

    gtk_box_pack_start(GTK_BOX(recent_hdr), recent_title, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(recent_hdr), view_all_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), recent_hdr, FALSE, FALSE, 0);

    recent_list_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(page), recent_list_box_, FALSE, FALSE, 0);

    return scroller;
}

GtkWidget* MainWindow::build_history_page() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_style_context_add_class(gtk_widget_get_style_context(page), "tv-page");
    gtk_container_set_border_width(GTK_CONTAINER(page), 22);

    // Header row
    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget* title_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget* title = gtk_label_new("全部记录");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "tv-page-title");

    history_count_label_ = gtk_label_new("共 0 条听写记录");
    gtk_widget_set_halign(history_count_label_, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(history_count_label_), "tv-page-subtitle");

    gtk_box_pack_start(GTK_BOX(title_col), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(title_col), history_count_label_, FALSE, FALSE, 0);

    export_feedback_label_ = gtk_label_new("");
    gtk_widget_set_halign(export_feedback_label_, GTK_ALIGN_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(export_feedback_label_), "tv-feedback-ok");

    gtk_box_pack_start(GTK_BOX(hdr), title_col, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(hdr), export_feedback_label_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), hdr, FALSE, FALSE, 0);

    // Top toolbar: SearchEntry + Export Markdown + Clear All
    GtkWidget* toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    search_entry_ = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(search_entry_), "搜索听写内容、日期或语种...");
    gtk_style_context_add_class(gtk_widget_get_style_context(search_entry_), "tv-search");
    g_signal_connect(search_entry_, "search-changed", G_CALLBACK(+[](GtkSearchEntry* /*e*/, gpointer data) {
        static_cast<MainWindow*>(data)->refresh_history_list();
    }), this);

    GtkWidget* export_btn = gtk_button_new_with_label("导出 Markdown");
    gtk_style_context_add_class(gtk_widget_get_style_context(export_btn), "tv-ghost-btn");
    g_signal_connect(export_btn, "clicked", G_CALLBACK(+[](GtkButton* /*b*/, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        const char* home = std::getenv("HOME");
        std::string out_path = (home ? std::string(home) : "/tmp") + "/Typevoice_history.md";
        bool ok = export_history_markdown(self->history_, out_path);
        if (self->export_feedback_label_) {
            gtk_label_set_text(GTK_LABEL(self->export_feedback_label_),
                               ok ? "已导出至 ~/Typevoice_history.md" : "导出失败");
            if (self->export_clear_id_ != 0) {
                g_source_remove(self->export_clear_id_);
            }
            self->export_clear_id_ = g_timeout_add(3500, +[](gpointer d) -> gboolean {
                auto* s = static_cast<MainWindow*>(d);
                if (s->export_feedback_label_) {
                    gtk_label_set_text(GTK_LABEL(s->export_feedback_label_), "");
                }
                s->export_clear_id_ = 0;
                return G_SOURCE_REMOVE;
            }, self);
        }
    }), this);

    GtkWidget* clear_btn = gtk_button_new_with_label("清空全部");
    gtk_style_context_add_class(gtk_widget_get_style_context(clear_btn), "tv-danger-btn");
    g_signal_connect(clear_btn, "clicked", G_CALLBACK(+[](GtkButton* /*b*/, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        self->history_.clear();
        save_history_file(self->history_);
        self->refresh_metrics();
        self->refresh_recent_list();
        self->refresh_history_list();
    }), this);

    gtk_box_pack_start(GTK_BOX(toolbar), search_entry_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), export_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), clear_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), toolbar, FALSE, FALSE, 0);

    // Scrollable list of history cards
    GtkWidget* scroller = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    history_list_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 9);
    gtk_container_add(GTK_CONTAINER(scroller), history_list_box_);
    gtk_box_pack_start(GTK_BOX(page), scroller, TRUE, TRUE, 0);

    return page;
}

GtkWidget* MainWindow::build_settings_page() {
    GtkWidget* scroller = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);

    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_style_context_add_class(gtk_widget_get_style_context(page), "tv-page");
    gtk_container_set_border_width(GTK_CONTAINER(page), 22);
    gtk_container_add(GTK_CONTAINER(scroller), page);

    // Header
    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget* title_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget* title = gtk_label_new("设置与外设");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "tv-page-title");
    GtkWidget* sub = gtk_label_new("修改立即自动保存并即时生效");
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "tv-page-subtitle");
    gtk_box_pack_start(GTK_BOX(title_col), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(title_col), sub, FALSE, FALSE, 0);

    settings_saved_label_ = gtk_label_new("");
    gtk_widget_set_halign(settings_saved_label_, GTK_ALIGN_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(settings_saved_label_), "tv-feedback-ok");

    gtk_box_pack_start(GTK_BOX(hdr), title_col, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(hdr), settings_saved_label_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), hdr, FALSE, FALSE, 0);

    // Grouped form card
    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "tv-settings-card");

    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 14);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 18);

    auto make_label_col = [](const char* title_str, const char* hint_str) -> GtkWidget* {
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        GtkWidget* l1 = gtk_label_new(title_str);
        gtk_widget_set_halign(l1, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(l1), "tv-field-label");
        GtkWidget* l2 = gtk_label_new(hint_str);
        gtk_widget_set_halign(l2, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(l2), "tv-field-hint");
        gtk_box_pack_start(GTK_BOX(box), l1, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), l2, FALSE, FALSE, 0);
        return box;
    };

    Config snap;
    if (cfg_ && cfg_mtx_) {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        snap = *cfg_;
    }

    auto flash_saved = [](MainWindow* self) {
        if (!self->settings_saved_label_) return;
        gtk_label_set_text(GTK_LABEL(self->settings_saved_label_), "✓ 已保存");
        if (self->saved_clear_id_ != 0) {
            g_source_remove(self->saved_clear_id_);
        }
        self->saved_clear_id_ = g_timeout_add(2000, +[](gpointer d) -> gboolean {
            auto* s = static_cast<MainWindow*>(d);
            if (s->settings_saved_label_) {
                gtk_label_set_text(GTK_LABEL(s->settings_saved_label_), "");
            }
            s->saved_clear_id_ = 0;
            return G_SOURCE_REMOVE;
        }, self);
    };

    suppress_settings_signals_ = true;

    // Row 0: Trigger Mode
    mode_combo_ = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode_combo_), "toggle", "按一下切换 (Toggle)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode_combo_), "ptt", "按住说话 (Push-to-Talk)");
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(mode_combo_), snap.mode.c_str())) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(mode_combo_), 0);
    }
    gtk_widget_set_hexpand(mode_combo_, TRUE);
    gtk_grid_attach(GTK_GRID(grid), make_label_col("触发模式", "选择按一下开关或长按说话"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), mode_combo_, 1, 0, 1, 1);

    // Row 1: Global Hotkey
    hotkey_combo_ = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "ralt", "Right Alt");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "rctrl", "Right Ctrl");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "f9", "F9");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "f8", "F8");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "super_r", "Right Super");
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(hotkey_combo_), snap.hotkey.c_str())) {
        if (!snap.hotkey.empty()) {
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_),
                                      snap.hotkey.c_str(),
                                      hotkey_display_name(snap.hotkey).c_str());
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(hotkey_combo_), snap.hotkey.c_str());
        } else {
            gtk_combo_box_set_active(GTK_COMBO_BOX(hotkey_combo_), 0);
        }
    }
    gtk_widget_set_hexpand(hotkey_combo_, TRUE);
    gtk_grid_attach(GTK_GRID(grid), make_label_col("全局热键", "任意窗口下均可一键呼出听写"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), hotkey_combo_, 1, 1, 1, 1);

    // Row 2: Recognition Language
    lang_combo_ = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "", "自动识别 (52 种语言)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Chinese", "中文 (Chinese)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "English", "English");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Cantonese", "粤语 (Cantonese)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Japanese", "日本語 (Japanese)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Korean", "한국어 (Korean)");
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(lang_combo_), snap.language.c_str())) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(lang_combo_), 0);
    }
    gtk_widget_set_hexpand(lang_combo_, TRUE);
    gtk_grid_attach(GTK_GRID(grid), make_label_col("识别语种", "默认自动检测中英日韩等 52 种语言"), 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), lang_combo_, 1, 2, 1, 1);

    // Row 3: Audio Input Device + Refresh button
    GtkWidget* dev_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    device_combo_ = gtk_combo_box_text_new();
    gtk_widget_set_hexpand(device_combo_, TRUE);
    GtkWidget* refresh_btn = gtk_button_new_with_label("刷新设备");
    gtk_style_context_add_class(gtk_widget_get_style_context(refresh_btn), "tv-ghost-btn");
    gtk_box_pack_start(GTK_BOX(dev_row), device_combo_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(dev_row), refresh_btn, FALSE, FALSE, 0);

    gtk_grid_attach(GTK_GRID(grid), make_label_col("录音外设", "支持 PulseAudio / PipeWire 与 ALSA 麦克风"), 0, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), dev_row, 1, 3, 1, 1);

    gtk_box_pack_start(GTK_BOX(card), grid, FALSE, FALSE, 0);

    // Separator
    GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_margin_top(sep, 4);
    gtk_widget_set_margin_bottom(sep, 4);
    gtk_box_pack_start(GTK_BOX(card), sep, FALSE, FALSE, 0);

    // Checkboxes
    auto_paste_check_ = gtk_check_button_new_with_label("自动粘贴到当前光标");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(auto_paste_check_), !snap.no_paste);

    restore_clip_check_ = gtk_check_button_new_with_label("粘贴后恢复原剪贴板");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(restore_clip_check_), snap.restore_clipboard);

    polish_check_ = gtk_check_button_new_with_label("AI 润色（需服务端开启）");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(polish_check_), snap.polish);

    gtk_box_pack_start(GTK_BOX(card), auto_paste_check_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), restore_clip_check_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), polish_check_, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(page), card, FALSE, FALSE, 0);

    populate_audio_devices();
    suppress_settings_signals_ = false;

    // Wire signals (auto-save immediately)
    g_signal_connect(mode_combo_, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->suppress_settings_signals_ || !self->cfg_ || !self->cfg_mtx_) return;
        const char* id = gtk_combo_box_get_active_id(cb);
        if (!id) return;
        Config updated;
        {
            std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
            self->cfg_->mode = id;
            updated = *self->cfg_;
        }
        save_config_file(updated);
        if (self->settings_saved_label_) {
            gtk_label_set_text(GTK_LABEL(self->settings_saved_label_), "✓ 已保存");
        }
    }), this);

    g_signal_connect(hotkey_combo_, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->suppress_settings_signals_ || !self->cfg_ || !self->cfg_mtx_) return;
        const char* id = gtk_combo_box_get_active_id(cb);
        if (!id) return;
        Config updated;
        {
            std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
            self->cfg_->hotkey = id;
            updated = *self->cfg_;
        }
        save_config_file(updated);
        self->update_hotkey_chip();
        if (self->on_hotkey_changed_) self->on_hotkey_changed_();
        if (self->settings_saved_label_) {
            gtk_label_set_text(GTK_LABEL(self->settings_saved_label_), "✓ 热键已更新并保存");
        }
    }), this);

    g_signal_connect(lang_combo_, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->suppress_settings_signals_ || !self->cfg_ || !self->cfg_mtx_) return;
        const char* id = gtk_combo_box_get_active_id(cb);
        Config updated;
        {
            std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
            self->cfg_->language = id ? id : "";
            updated = *self->cfg_;
        }
        save_config_file(updated);
        if (self->settings_saved_label_) {
            gtk_label_set_text(GTK_LABEL(self->settings_saved_label_), "✓ 已保存");
        }
    }), this);

    g_signal_connect(device_combo_, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->suppress_settings_signals_ || !self->cfg_ || !self->cfg_mtx_) return;
        int idx = gtk_combo_box_get_active(cb);
        if (idx < 0 || static_cast<size_t>(idx) >= self->audio_devices_.size()) return;
        const auto& dev = self->audio_devices_[static_cast<size_t>(idx)];
        Config updated;
        {
            std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
            self->cfg_->backend = dev.backend;
            self->cfg_->device = dev.id;
            updated = *self->cfg_;
        }
        save_config_file(updated);
        if (self->settings_saved_label_) {
            gtk_label_set_text(GTK_LABEL(self->settings_saved_label_), "✓ 外设已保存");
        }
    }), this);

    g_signal_connect(refresh_btn, "clicked", G_CALLBACK(+[](GtkButton* /*b*/, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        self->suppress_settings_signals_ = true;
        self->populate_audio_devices();
        self->suppress_settings_signals_ = false;
        if (self->settings_saved_label_) {
            gtk_label_set_text(GTK_LABEL(self->settings_saved_label_), "已刷新外设列表");
        }
    }), this);

    g_signal_connect(auto_paste_check_, "toggled", G_CALLBACK(+[](GtkToggleButton* tb, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->suppress_settings_signals_ || !self->cfg_ || !self->cfg_mtx_) return;
        Config updated;
        {
            std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
            self->cfg_->no_paste = !gtk_toggle_button_get_active(tb);
            updated = *self->cfg_;
        }
        save_config_file(updated);
    }), this);

    g_signal_connect(restore_clip_check_, "toggled", G_CALLBACK(+[](GtkToggleButton* tb, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->suppress_settings_signals_ || !self->cfg_ || !self->cfg_mtx_) return;
        Config updated;
        {
            std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
            self->cfg_->restore_clipboard = gtk_toggle_button_get_active(tb);
            updated = *self->cfg_;
        }
        save_config_file(updated);
    }), this);

    g_signal_connect(polish_check_, "toggled", G_CALLBACK(+[](GtkToggleButton* tb, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        if (self->suppress_settings_signals_ || !self->cfg_ || !self->cfg_mtx_) return;
        Config updated;
        {
            std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
            self->cfg_->polish = gtk_toggle_button_get_active(tb);
            updated = *self->cfg_;
        }
        save_config_file(updated);
    }), this);

    (void)flash_saved;
    return scroller;
}

void MainWindow::populate_audio_devices() {
    if (!device_combo_) return;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(device_combo_));
    audio_devices_ = list_audio_devices();
    if (audio_devices_.empty()) {
        audio_devices_.push_back({"pulse", "", "PulseAudio 默认输入设备"});
    }

    std::string cur_backend = "pulse";
    std::string cur_device;
    if (cfg_ && cfg_mtx_) {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        cur_backend = cfg_->backend;
        cur_device = cfg_->device;
    }

    int active_idx = 0;
    for (size_t i = 0; i < audio_devices_.size(); ++i) {
        const auto& dev = audio_devices_[i];
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(device_combo_), dev.label.c_str());
        if (dev.backend == cur_backend && dev.id == cur_device) {
            active_idx = static_cast<int>(i);
        }
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(device_combo_), active_idx);
}

void MainWindow::update_hotkey_chip() {
    if (!hotkey_chip_label_ || !cfg_ || !cfg_mtx_) return;
    std::string hk;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        hk = cfg_->hotkey;
    }
    std::string chip = "热键: " + hotkey_display_name(hk);
    gtk_label_set_text(GTK_LABEL(hotkey_chip_label_), chip.c_str());
}

void MainWindow::update_engine_badge(bool online) {
    if (!engine_status_label_) return;
    GtkStyleContext* ctx = gtk_widget_get_style_context(engine_status_label_);
    if (online) {
        gtk_label_set_text(GTK_LABEL(engine_status_label_), "● Qwen3-ASR 就绪");
        gtk_style_context_remove_class(ctx, "tv-status-offline");
        gtk_style_context_add_class(ctx, "tv-status-online");
    } else {
        gtk_label_set_text(GTK_LABEL(engine_status_label_), "● 服务未连接");
        gtk_style_context_remove_class(ctx, "tv-status-online");
        gtk_style_context_add_class(ctx, "tv-status-offline");
    }
}

void MainWindow::trigger_health_check_async() {
    if (!alive_.load() || !cfg_ || !cfg_mtx_) return;
    if (health_check_inflight_.exchange(true)) return;

    std::string url;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        url = cfg_->server_url;
    }

    std::thread([this, url]() {
        bool ok = check_server_health(url);
        health_check_inflight_.store(false);
        if (!alive_.load()) return;

        struct HealthPayload {
            MainWindow* win;
            bool online;
        };
        g_idle_add(+[](gpointer data) -> gboolean {
            std::unique_ptr<HealthPayload> p(static_cast<HealthPayload*>(data));
            if (p->win && p->win->alive_.load()) {
                p->win->update_engine_badge(p->online);
            }
            return G_SOURCE_REMOVE;
        }, new HealthPayload{this, ok});
    }).detach();
}

gboolean MainWindow::on_health_poll_timer(gpointer data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self->alive_.load()) return G_SOURCE_REMOVE;
    self->trigger_health_check_async();
    return G_SOURCE_CONTINUE;
}

void MainWindow::set_dictation_state(UiState state, const std::string& status_msg) {
    struct StatePayload {
        MainWindow* win;
        UiState state;
        std::string msg;
    };
    g_idle_add(+[](gpointer data) -> gboolean {
        std::unique_ptr<StatePayload> p(static_cast<StatePayload*>(data));
        MainWindow* self = p->win;
        if (!self || !self->alive_.load()) return G_SOURCE_REMOVE;

        self->dictation_state_ = p->state;
        if (p->state == UiState::RecordingPTT || p->state == UiState::RecordingHandsFree) {
            self->record_start_ = std::chrono::steady_clock::now();
            if (self->record_btn_) {
                gtk_button_set_label(GTK_BUTTON(self->record_btn_), "■  停止并上屏");
                gtk_widget_set_sensitive(self->record_btn_, TRUE);
                gtk_style_context_add_class(gtk_widget_get_style_context(self->record_btn_), "tv-recording");
            }
            if (self->status_label_) {
                std::string text = p->msg.empty()
                    ? (p->state == UiState::RecordingHandsFree ? "正在免提聆听..." : "正在聆听...")
                    : p->msg;
                gtk_label_set_text(GTK_LABEL(self->status_label_), text.c_str());
            }
        } else if (p->state == UiState::Processing) {
            if (self->record_btn_) {
                gtk_button_set_label(GTK_BUTTON(self->record_btn_), "◌  识别中...");
                gtk_widget_set_sensitive(self->record_btn_, FALSE);
                gtk_style_context_remove_class(gtk_widget_get_style_context(self->record_btn_), "tv-recording");
            }
            if (self->status_label_) {
                gtk_label_set_text(GTK_LABEL(self->status_label_),
                                   p->msg.empty() ? "本地 GPU 正在转写..." : p->msg.c_str());
            }
        } else if (p->state == UiState::Error) {
            if (self->record_btn_) {
                gtk_button_set_label(GTK_BUTTON(self->record_btn_), "●  开始听写");
                gtk_widget_set_sensitive(self->record_btn_, TRUE);
                gtk_style_context_remove_class(gtk_widget_get_style_context(self->record_btn_), "tv-recording");
            }
            if (self->status_label_) {
                gtk_label_set_text(GTK_LABEL(self->status_label_),
                                   p->msg.empty() ? "服务未连接" : p->msg.c_str());
            }
            if (self->timer_label_) {
                gtk_label_set_text(GTK_LABEL(self->timer_label_), "00:00");
            }
        } else {
            if (self->record_btn_) {
                gtk_button_set_label(GTK_BUTTON(self->record_btn_), "●  开始听写");
                gtk_widget_set_sensitive(self->record_btn_, TRUE);
                gtk_style_context_remove_class(gtk_widget_get_style_context(self->record_btn_), "tv-recording");
            }
            if (self->status_label_) {
                gtk_label_set_text(GTK_LABEL(self->status_label_),
                                   p->msg.empty() ? "就绪 · 按全局热键或点击按钮开始" : p->msg.c_str());
            }
            if (self->timer_label_) {
                gtk_label_set_text(GTK_LABEL(self->timer_label_), "00:00");
            }
        }
        return G_SOURCE_REMOVE;
    }, new StatePayload{this, state, status_msg});
}

void MainWindow::add_entry_async(const HistoryEntry& entry) {
    struct EntryPayload {
        MainWindow* win;
        HistoryEntry entry;
    };
    g_idle_add(+[](gpointer data) -> gboolean {
        std::unique_ptr<EntryPayload> p(static_cast<EntryPayload*>(data));
        MainWindow* self = p->win;
        if (!self || !self->alive_.load()) return G_SOURCE_REMOVE;

        self->history_.insert(self->history_.begin(), p->entry);
        append_history_file(p->entry);
        self->refresh_metrics();
        self->refresh_recent_list();
        self->refresh_history_list();
        return G_SOURCE_REMOVE;
    }, new EntryPayload{this, entry});
}

void MainWindow::refresh_metrics() {
    UsageStats stats = compute_stats(history_);
    if (metric_chars_val_) {
        gtk_label_set_text(GTK_LABEL(metric_chars_val_), std::to_string(stats.total_chars).c_str());
    }
    if (metric_sessions_val_) {
        gtk_label_set_text(GTK_LABEL(metric_sessions_val_), std::to_string(stats.total_sessions).c_str());
    }
    if (metric_latency_val_) {
        if (stats.total_sessions > 0 && stats.avg_latency_ms > 0.0) {
            std::ostringstream oss;
            oss << static_cast<int>(std::round(stats.avg_latency_ms)) << " ms";
            gtk_label_set_text(GTK_LABEL(metric_latency_val_), oss.str().c_str());
        } else {
            gtk_label_set_text(GTK_LABEL(metric_latency_val_), "—");
        }
    }
}

void MainWindow::copy_text_with_feedback(const std::string& text, GtkWidget* btn) {
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(cb, text.c_str(), static_cast<gint>(text.size()));
    gtk_clipboard_store(cb);

    if (btn) {
        gtk_button_set_label(GTK_BUTTON(btn), "已复制 ✓");
        g_object_ref(btn);
        g_timeout_add(1400, +[](gpointer d) -> gboolean {
            GtkWidget* b = static_cast<GtkWidget*>(d);
            if (GTK_IS_BUTTON(b)) {
                gtk_button_set_label(GTK_BUTTON(b), "复制");
            }
            g_object_unref(b);
            return G_SOURCE_REMOVE;
        }, btn);
    }
}

GtkWidget* MainWindow::create_history_card(const HistoryEntry& entry, bool allow_delete) {
    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "tv-entry-card");

    // Top metadata + action buttons row
    GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    std::ostringstream meta;
    if (!entry.date.empty()) meta << entry.date << " ";
    meta << entry.timestamp;
    if (!entry.language.empty()) meta << "  ·  " << entry.language;
    if (!entry.latency_ms.empty()) meta << "  ·  " << entry.latency_ms << " ms";

    GtkWidget* meta_lbl = gtk_label_new(meta.str().c_str());
    gtk_widget_set_halign(meta_lbl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(meta_lbl), "tv-entry-meta");
    gtk_box_pack_start(GTK_BOX(top), meta_lbl, TRUE, TRUE, 0);

    // Copy button
    GtkWidget* copy_btn = gtk_button_new_with_label("复制");
    gtk_style_context_add_class(gtk_widget_get_style_context(copy_btn), "tv-ghost-btn");
    g_object_set_data_full(G_OBJECT(copy_btn), "tv-copy-text",
                           g_strdup(entry.text.c_str()), g_free);
    g_signal_connect(copy_btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
        auto* self = static_cast<MainWindow*>(data);
        const char* txt = static_cast<const char*>(g_object_get_data(G_OBJECT(b), "tv-copy-text"));
        if (txt) self->copy_text_with_feedback(txt, GTK_WIDGET(b));
    }), this);
    gtk_box_pack_end(GTK_BOX(top), copy_btn, FALSE, FALSE, 0);

    if (allow_delete) {
        GtkWidget* del_btn = gtk_button_new_with_label("删除");
        gtk_style_context_add_class(gtk_widget_get_style_context(del_btn), "tv-danger-btn");
        g_object_set_data_full(G_OBJECT(del_btn), "tv-del-id",
                               g_strdup(entry.id.c_str()), g_free);
        g_signal_connect(del_btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
            auto* self = static_cast<MainWindow*>(data);
            const char* id = static_cast<const char*>(g_object_get_data(G_OBJECT(b), "tv-del-id"));
            if (!id) return;
            std::string target_id(id);
            auto it = std::remove_if(self->history_.begin(), self->history_.end(),
                                     [&](const HistoryEntry& e) { return e.id == target_id; });
            if (it != self->history_.end()) {
                self->history_.erase(it, self->history_.end());
                save_history_file(self->history_);
                self->refresh_metrics();
                self->refresh_recent_list();
                self->refresh_history_list();
            }
        }), this);
        gtk_box_pack_end(GTK_BOX(top), del_btn, FALSE, FALSE, 0);
    }

    gtk_box_pack_start(GTK_BOX(card), top, FALSE, FALSE, 0);

    // Selectable wrapped text
    GtkWidget* txt_lbl = gtk_label_new(entry.text.c_str());
    gtk_label_set_line_wrap(GTK_LABEL(txt_lbl), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(txt_lbl), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_xalign(GTK_LABEL(txt_lbl), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(txt_lbl), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(txt_lbl), "tv-entry-text");
    gtk_box_pack_start(GTK_BOX(card), txt_lbl, FALSE, FALSE, 0);

    return card;
}

void MainWindow::refresh_recent_list() {
    if (!recent_list_box_) return;
    GList* children = gtk_container_get_children(GTK_CONTAINER(recent_list_box_));
    for (GList* it = children; it != nullptr; it = it->next) {
        gtk_widget_destroy(GTK_WIDGET(it->data));
    }
    g_list_free(children);

    if (history_.empty()) {
        GtkWidget* empty = gtk_label_new("暂无听写记录 — 按下全局热键或点击上方「开始听写」体验本地语音输入");
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "tv-empty-hint");
        gtk_label_set_line_wrap(GTK_LABEL(empty), TRUE);
        gtk_box_pack_start(GTK_BOX(recent_list_box_), empty, FALSE, FALSE, 0);
    } else {
        size_t limit = std::min<size_t>(5, history_.size());
        for (size_t i = 0; i < limit; ++i) {
            gtk_box_pack_start(GTK_BOX(recent_list_box_),
                               create_history_card(history_[i], false),
                               FALSE, FALSE, 0);
        }
    }
    gtk_widget_show_all(recent_list_box_);
}

void MainWindow::refresh_history_list() {
    if (!history_list_box_) return;
    GList* children = gtk_container_get_children(GTK_CONTAINER(history_list_box_));
    for (GList* it = children; it != nullptr; it = it->next) {
        gtk_widget_destroy(GTK_WIDGET(it->data));
    }
    g_list_free(children);

    std::string query;
    if (search_entry_) {
        const char* q = gtk_entry_get_text(GTK_ENTRY(search_entry_));
        if (q) query = to_lower_ascii(q);
    }

    int shown = 0;
    for (const auto& entry : history_) {
        if (!query.empty()) {
            std::string hay = to_lower_ascii(entry.text + " " + entry.language + " " +
                                             entry.date + " " + entry.timestamp);
            if (hay.find(query) == std::string::npos) continue;
        }
        gtk_box_pack_start(GTK_BOX(history_list_box_),
                           create_history_card(entry, true),
                           FALSE, FALSE, 0);
        ++shown;
    }

    if (shown == 0) {
        GtkWidget* empty = gtk_label_new(query.empty() ? "暂无历史记录" : "没有找到匹配的听写记录");
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "tv-empty-hint");
        gtk_box_pack_start(GTK_BOX(history_list_box_), empty, FALSE, FALSE, 0);
    }

    if (history_count_label_) {
        std::ostringstream oss;
        if (query.empty()) {
            oss << "共 " << history_.size() << " 条听写记录";
        } else {
            oss << "匹配 " << shown << " / " << history_.size() << " 条记录";
        }
        gtk_label_set_text(GTK_LABEL(history_count_label_), oss.str().c_str());
    }

    gtk_widget_show_all(history_list_box_);
}

gboolean MainWindow::on_hero_tick(gpointer data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self->alive_.load()) return G_SOURCE_REMOVE;
    if (!self->window_ || !gtk_widget_get_visible(self->window_)) {
        return G_SOURCE_CONTINUE;
    }

    bool recording = (self->dictation_state_ == UiState::RecordingPTT ||
                      self->dictation_state_ == UiState::RecordingHandsFree);
    bool processing = (self->dictation_state_ == UiState::Processing);

    self->hero_phase_ += recording ? 0.16 : (processing ? 0.20 : 0.055);

    double target_rms = 0.0;
    if (recording && self->live_rms_) {
        target_rms = std::min(1.0, std::pow(static_cast<double>(self->live_rms_->load()) * 8.0, 0.65));
    } else if (processing) {
        target_rms = 0.35 + 0.15 * std::sin(self->hero_phase_ * 1.4);
    }
    self->hero_rms_smooth_ = self->hero_rms_smooth_ * 0.72 + target_rms * 0.28;

    constexpr int kBars = 28;
    double mid = (kBars - 1) * 0.5;
    for (int i = 0; i < kBars; ++i) {
        double dist = std::abs(i - mid) / mid;
        double env = std::cos(dist * kPi * 0.46);
        double wave = 0.5 + 0.5 * std::sin(self->hero_phase_ * 1.3 - dist * 4.8 + (i % 4) * 0.55);
        double target = recording
            ? std::clamp(0.12 + (0.14 + 0.86 * self->hero_rms_smooth_) * env * wave, 0.10, 1.0)
            : (processing
                   ? std::clamp(0.14 + 0.38 * env * (0.5 + 0.5 * std::sin(self->hero_phase_ * 2.0 - i * 0.35)), 0.10, 0.8)
                   : std::clamp(0.10 + 0.18 * env * (0.5 + 0.5 * std::sin(self->hero_phase_ - dist * 3.0)), 0.08, 0.35));
        self->hero_bars_[static_cast<size_t>(i)] =
            self->hero_bars_[static_cast<size_t>(i)] * 0.64 + target * 0.36;
    }

    if (recording && self->timer_label_) {
        int sec = static_cast<int>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - self->record_start_)
                .count());
        gtk_label_set_text(GTK_LABEL(self->timer_label_), format_mmss(sec).c_str());
    }

    if (self->hero_canvas_) {
        gtk_widget_queue_draw(self->hero_canvas_);
    }
    return G_SOURCE_CONTINUE;
}

gboolean MainWindow::on_hero_draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
    auto* self = static_cast<MainWindow*>(data);
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);
    if (w <= 4 || h <= 4) return FALSE;

    const double dw = static_cast<double>(w);
    const double dh = static_cast<double>(h);
    const double cy = dh * 0.5;

    // Studio acoustic backdrop
    cairo_rounded_rect(cr, 0.0, 0.0, dw, dh, 12.0);
    cairo_pattern_t* bg = cairo_pattern_create_radial(dw * 0.5, cy, 10.0, dw * 0.5, cy, dw * 0.58);
    cairo_pattern_add_color_stop_rgba(bg, 0.0, 0.082, 0.133, 0.240, 0.95);
    cairo_pattern_add_color_stop_rgba(bg, 1.0, 0.039, 0.059, 0.102, 0.98);
    cairo_set_source(cr, bg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(bg);

    cairo_set_source_rgba(cr, 0.58, 0.64, 0.72, 0.12);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    // Subtle studio center reference line + vertical tick marks
    cairo_set_source_rgba(cr, 0.133, 0.827, 0.933, 0.12);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, 14.0, cy);
    cairo_line_to(cr, dw - 14.0, cy);
    cairo_stroke(cr);

    // Dual layered glowing sine waves (Indigo back wave + Electric Cyan front wave)
    bool recording = (self->dictation_state_ == UiState::RecordingPTT ||
                      self->dictation_state_ == UiState::RecordingHandsFree);
    double amp_base = recording ? (14.0 + 34.0 * self->hero_rms_smooth_) : 9.5;

    auto draw_sine = [&](double freq, double phase_shift, double amp_scale,
                         double r, double g, double b, double a, double line_w) {
        cairo_new_path(cr);
        const int steps = 96;
        for (int s = 0; s <= steps; ++s) {
            double t = static_cast<double>(s) / steps;
            double x = 14.0 + t * (dw - 28.0);
            double edge_taper = std::sin(t * kPi);
            double y = cy + std::sin(t * freq * 2.0 * kPi + self->hero_phase_ + phase_shift)
                              * amp_base * amp_scale * edge_taper;
            if (s == 0) cairo_move_to(cr, x, y);
            else cairo_line_to(cr, x, y);
        }
        cairo_set_source_rgba(cr, r, g, b, a);
        cairo_set_line_width(cr, line_w);
        cairo_stroke(cr);
    };

    draw_sine(2.2, 1.1, 0.85, 0.388, 0.400, 0.945, recording ? 0.55 : 0.32, 2.0);
    draw_sine(3.0, 0.0, 1.00, 0.133, 0.827, 0.933, recording ? 0.72 : 0.40, 2.2);

    // 28 symmetric rounded frequency bars in center
    constexpr int kBars = 28;
    const double area_w = std::min(dw - 64.0, 420.0);
    const double x0 = (dw - area_w) * 0.5;
    const double step = area_w / static_cast<double>(kBars);
    const double bar_w = std::clamp(step * 0.46, 3.0, 7.0);
    const double max_h = dh - 28.0;

    cairo_pattern_t* bar_pat = cairo_pattern_create_linear(x0, cy, x0 + area_w, cy);
    cairo_pattern_add_color_stop_rgba(bar_pat, 0.0, 0.133, 0.827, 0.933, recording ? 0.95 : 0.65);
    cairo_pattern_add_color_stop_rgba(bar_pat, 0.5, 0.320, 0.620, 0.970, recording ? 0.98 : 0.72);
    cairo_pattern_add_color_stop_rgba(bar_pat, 1.0, 0.388, 0.400, 0.945, recording ? 0.95 : 0.65);
    cairo_set_source(cr, bar_pat);

    for (int i = 0; i < kBars; ++i) {
        double bh = std::max(5.0, self->hero_bars_[static_cast<size_t>(i)] * max_h);
        double bx = x0 + i * step + (step - bar_w) * 0.5;
        double by = cy - bh * 0.5;
        cairo_rounded_rect(cr, bx, by, bar_w, bh, bar_w * 0.5);
        cairo_fill(cr);
    }
    cairo_pattern_destroy(bar_pat);

    // Subtle acoustic tag in top-right corner
    const char* tag = recording ? "LIVE INPUT · 16 kHz" : "ACOUSTIC ENGINE · STANDBY";
    draw_pango_text(cr, tag, "Monospace 8", dw - 178.0, 14.0, 0.58, 0.64, 0.72, 0.78, true);

    return FALSE;
}

}  // namespace typevoice
