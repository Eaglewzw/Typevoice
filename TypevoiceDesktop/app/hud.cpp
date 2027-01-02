#include "typevoice_ui.h"

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <pango/pangocairo.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>

namespace typevoice {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kHudWidth = 112;
constexpr int kHudHeight = 52;

void cairo_rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
    double rad = std::min(r, std::min(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rad, y + rad, rad, -kPi * 0.5, 0.0);
    cairo_arc(cr, x + w - rad, y + h - rad, rad, 0.0, kPi * 0.5);
    cairo_arc(cr, x + rad, y + h - rad, rad, kPi * 0.5, kPi);
    cairo_arc(cr, x + rad, y + rad, rad, kPi, kPi * 1.5);
    cairo_close_path(cr);
}

} // namespace

HudOverlay::~HudOverlay() {
    if (hide_id_) g_source_remove(hide_id_);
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
    gtk_window_set_decorated(GTK_WINDOW(window_), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(window_), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(window_), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window_), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(window_), TRUE);
    gtk_widget_set_app_paintable(window_, TRUE);
    gtk_widget_set_size_request(window_, kHudWidth, kHudHeight);

    GdkScreen* screen = gtk_widget_get_screen(window_);
    GdkVisual* visual = gdk_screen_get_rgba_visual(screen);
    if (visual) gtk_widget_set_visual(window_, visual);

    drawing_area_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(drawing_area_, kHudWidth, kHudHeight);
    gtk_container_add(GTK_CONTAINER(window_), drawing_area_);
    g_signal_connect(G_OBJECT(drawing_area_), "draw", G_CALLBACK(on_draw), this);
    gtk_widget_add_events(window_, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                       GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(window_, "event", G_CALLBACK(+[](GtkWidget*, GdkEvent* e, gpointer data) -> gboolean {
                         return static_cast<HudOverlay*>(data)->event(e);
                     }),
                     this);
}

bool HudOverlay::event(GdkEvent* e) {
    if (!pinned_ || state_ == UiState::Processing) return false;
    if (e->type == GDK_ENTER_NOTIFY || e->type == GDK_LEAVE_NOTIFY) {
        hover_ = e->type == GDK_ENTER_NOTIFY;
        gtk_widget_queue_draw(drawing_area_);
    } else if (e->type == GDK_BUTTON_PRESS && e->button.button == 1) {
        down_ = true;
        dragging_ = false;
        start_x_ = e->button.x_root;
        start_y_ = e->button.y_root;
        gtk_window_get_position(GTK_WINDOW(window_), &x_, &y_);
    } else if (e->type == GDK_MOTION_NOTIFY && down_) {
        int dx = e->motion.x_root - start_x_;
        int dy = e->motion.y_root - start_y_;
        if (dragging_ || std::abs(dx) + std::abs(dy) > 5) {
            dragging_ = true;
            auto* monitor = gdk_display_get_monitor_at_point(gdk_display_get_default(), e->motion.x_root,
                                                             e->motion.y_root);
            GdkRectangle area;
            gdk_monitor_get_workarea(monitor, &area);
            gtk_window_move(GTK_WINDOW(window_), std::clamp(x_ + dx, area.x, area.x + area.width - kHudWidth),
                            std::clamp(y_ + dy, area.y, area.y + area.height - kHudHeight));
        }
    } else if (e->type == GDK_BUTTON_RELEASE && e->button.button == 1 && down_) {
        down_ = false;
        if (!dragging_ && toggle_) toggle_();
    } else
        return false;
    return true;
}

void HudOverlay::pin(bool enabled, std::function<void()> toggle) {
    pinned_ = enabled;
    toggle_ = std::move(toggle);
    set_state(state_, label_);
}

void HudOverlay::set_state(UiState state, const std::string& label) {
    if (hide_id_) {
        g_source_remove(hide_id_);
        hide_id_ = 0;
    }
    state_ = state;
    label_ = label;
    down_ = false;
    bars_.fill(0);
    spinner_angle_ = 0;
    bool recording = state == UiState::RecordingPTT || state == UiState::RecordingHandsFree;
    if (!pinned_ && !recording) {
        gtk_widget_hide(window_);
        if (tick_id_) {
            g_source_remove(tick_id_);
            tick_id_ = 0;
        }
        return;
    }
    if (!gtk_widget_get_visible(window_)) {
        alpha_ = .25;
        reposition();
        gtk_widget_show_all(window_);
    }
    gdk_window_set_pass_through(gtk_widget_get_window(window_), !pinned_ || state == UiState::Processing);
    gtk_widget_queue_draw(drawing_area_);
    last_tick_ = std::chrono::steady_clock::now();
    if (!tick_id_) tick_id_ = g_timeout_add(33, on_tick, this);
    if (state == UiState::Done || state == UiState::Error) {
        hide_id_ = g_timeout_add(
            state == UiState::Done ? 1300 : 2400,
            +[](gpointer data) -> gboolean {
                auto* self = static_cast<HudOverlay*>(data);
                self->hide_id_ = 0;
                self->set_state(UiState::Hidden);
                return G_SOURCE_REMOVE;
            },
            this);
    }
}

gboolean HudOverlay::on_tick(gpointer data) {
    auto* self = static_cast<HudOverlay*>(data);
    auto now = std::chrono::steady_clock::now();
    double dt = std::chrono::duration<double>(now - self->last_tick_).count();
    self->last_tick_ = now;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.05) dt = 0.05;

    self->alpha_ = std::min(1.0, self->alpha_ + dt * .75 / .11);
    UiState st = self->state_;
    if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
        float rms = self->rms_source_ ? self->rms_source_->load() : 0.0f;
        double lvl = std::pow(std::clamp(double(rms) * 15.0, 0.0, 1.0), 0.72);
        double k = 1.0 - std::exp(-dt * 24.0);
        for (size_t i = 0; i + 1 < self->bars_.size(); ++i) {
            self->bars_[i] += (self->bars_[i + 1] - self->bars_[i]) * k;
        }
        self->bars_.back() += (lvl - self->bars_.back()) * k;
        self->spinner_angle_ += dt * 4.5;
    } else if (st == UiState::Processing) {
        self->spinner_angle_ += dt * 7.5;
    } else if (self->alpha_ > 0.995) {
        self->alpha_ = 1.0;
        if (self->drawing_area_) gtk_widget_queue_draw(self->drawing_area_);
        self->tick_id_ = 0;
        return G_SOURCE_REMOVE;
    }

    if (self->drawing_area_) gtk_widget_queue_draw(self->drawing_area_);
    return G_SOURCE_CONTINUE;
}

void HudOverlay::reposition() {
    GdkDisplay* display = gdk_display_get_default();
    GdkMonitor* mon = gdk_display_get_primary_monitor(display);
    if (!mon) mon = gdk_display_get_monitor(display, 0);
    GdkRectangle geom{};
    gdk_monitor_get_workarea(mon, &geom);
    gtk_window_move(GTK_WINDOW(window_), geom.x + (geom.width - kHudWidth) / 2,
                    geom.y + geom.height - kHudHeight - 52);
}

gboolean HudOverlay::on_draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
    auto* self = static_cast<HudOverlay*>(data);
    self->draw_pill(cr, gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
    return FALSE;
}

void HudOverlay::draw_pill(cairo_t* cr, int w, int h) {
    (void)h;
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    double a = std::max(0.0, std::min(1.0, alpha_));
    if (a <= 0.005) return;

    cairo_push_group(cr);
    const double px = 12.0, py = 8.0;
    const double pw = w - 24.0, ph = 34.0;
    const double cy = py + ph * 0.5;
    const double r = ph * 0.5;

    // Soft layered floating shadow
    cairo_rounded_rect(cr, px - 1.0, py + 4.0, pw + 2.0, ph + 1.0, r + 1.0);
    cairo_set_source_rgba(cr, 0.06, 0.07, 0.10, 0.08);
    cairo_fill(cr);

    cairo_rounded_rect(cr, px, py + 1.5, pw, ph, r);
    cairo_set_source_rgba(cr, 0.06, 0.07, 0.10, 0.10);
    cairo_fill(cr);

    // Sleek ceramic-white pill body
    cairo_rounded_rect(cr, px, py, pw, ph, r);
    if (hover_ && state_ == UiState::Hidden)
        cairo_set_source_rgb(cr, .937, .965, 1);
    else
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.99);
    cairo_fill(cr);

    // Ultra-crisp hairline border
    cairo_rounded_rect(cr, px + 0.5, py + 0.5, pw - 1.0, ph - 1.0, r - 0.5);
    cairo_set_source_rgba(cr, 0.07, 0.08, 0.11, 0.11);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    const auto st = state_;
    if (st == UiState::Hidden) {
        const double mx = px + 23;
        cairo_set_source_rgb(cr, .118, .357, .941);
        cairo_rounded_rect(cr, mx - 3.5, cy - 9, 7, 12, 3.5);
        cairo_fill(cr);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, 1.7);
        cairo_arc(cr, mx, cy - .5, 6.5, 0, kPi);
        cairo_move_to(cr, mx, cy + 6);
        cairo_line_to(cr, mx, cy + 9);
        cairo_move_to(cr, mx - 3, cy + 9);
        cairo_line_to(cr, mx + 3, cy + 9);
        cairo_stroke(cr);
        cairo_set_line_width(cr, 2.5);
        int i = 0;
        for (double size : {2, 4, 7, 3, 6, 4, 2}) {
            double bx = px + 41 + 5 * i++;
            cairo_set_source_rgba(cr, .145, .388, .922, (80 + 24 * size) / 255);
            cairo_move_to(cr, bx, cy - size);
            cairo_line_to(cr, bx, cy + size);
            cairo_stroke(cr);
        }
    } else if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
        // Left: softly breathing coral-red pulse dot
        const double dot_x = px + 18.0;
        const double pulse = 0.5 + 0.5 * std::sin(spinner_angle_ * 1.15);
        cairo_arc(cr, dot_x, cy, 5.6 + pulse * 2.2, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.937, 0.267, 0.267, 0.10 + 0.12 * (1.0 - pulse));
        cairo_fill(cr);

        cairo_arc(cr, dot_x, cy, 3.4, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.937, 0.267, 0.267, 1.0);
        cairo_fill(cr);

        // Right: 7 sleek center-weighted voice-reactive waveform bars
        static constexpr double kWeights[7] = {0.50, 0.78, 0.95, 1.00, 0.95, 0.78, 0.50};
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, 2.3);
        const double spacing = 5.8;
        const double start_x = px + 34.0;
        for (int i = 0; i < 7; ++i) {
            double sample = bars_[static_cast<size_t>(5 + i)];
            double idle_wave = 0.10 + 0.07 * std::sin(spinner_angle_ * 1.6 + i * 0.75);
            double amp = std::min(1.0, std::max(idle_wave, sample) * kWeights[i]);
            double bh = std::max(3.2, amp * 16.5);
            double bx = start_x + i * spacing;
            cairo_set_source_rgba(cr, 0.067, 0.067, 0.075, 0.42 + 0.58 * amp);
            cairo_move_to(cr, bx, cy - bh * 0.5);
            cairo_line_to(cr, bx, cy + bh * 0.5);
            cairo_stroke(cr);
        }
    } else if (st == UiState::Processing) {
        // Centered royal-blue orbital spinner + 3 gentle pulsing micro-dots
        const double sp_x = px + 24.0;
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, 2.0);
        cairo_arc(cr, sp_x, cy, 5.5, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.118, 0.357, 0.941, 0.16);
        cairo_stroke(cr);
        cairo_arc(cr, sp_x, cy, 5.5, spinner_angle_, spinner_angle_ + kPi * 1.15);
        cairo_set_source_rgba(cr, 0.118, 0.357, 0.941, 1.0);
        cairo_stroke(cr);

        for (int i = 0; i < 3; ++i) {
            double p = 0.5 + 0.5 * std::sin(spinner_angle_ * 1.2 - i * 0.9);
            cairo_arc(cr, px + 44.0 + i * 9.0, cy, 2.0 + p * 0.7, 0, 2 * kPi);
            cairo_set_source_rgba(cr, 0.118, 0.357, 0.941, 0.30 + 0.65 * p);
            cairo_fill(cr);
        }
    } else if (st == UiState::Done && label_.find("取消") != std::string::npos) {
        const double cx = px + pw * .5;
        cairo_set_source_rgba(cr, .39, .46, .55, .12);
        cairo_arc(cr, cx, cy, 9, 0, 2 * kPi);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, .39, .46, .55);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, 2);
        cairo_move_to(cr, cx - 3, cy - 3);
        cairo_line_to(cr, cx + 3, cy + 3);
        cairo_move_to(cr, cx - 3, cy + 3);
        cairo_line_to(cr, cx + 3, cy - 3);
        cairo_stroke(cr);
    } else if (st == UiState::Done) {
        // Centered crisp emerald checkmark
        const double cx = px + pw * 0.5;
        cairo_arc(cr, cx, cy, 9.0, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.063, 0.725, 0.506, 0.14);
        cairo_fill(cr);

        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_set_line_width(cr, 2.1);
        cairo_set_source_rgba(cr, 0.063, 0.725, 0.506, 1.0);
        cairo_move_to(cr, cx - 4.0, cy + 0.3);
        cairo_line_to(cr, cx - 1.1, cy + 3.2);
        cairo_line_to(cr, cx + 4.4, cy - 2.8);
        cairo_stroke(cr);
    } else if (st == UiState::Error) {
        const double cx = px + pw * 0.5;
        cairo_arc(cr, cx, cy, 8.5, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.961, 0.620, 0.043, 0.16);
        cairo_fill(cr);
        cairo_arc(cr, cx, cy, 3.6, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.961, 0.620, 0.043, 1.0);
        cairo_fill(cr);
    }

    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, a);
}

} // namespace typevoice
