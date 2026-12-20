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
constexpr int kHudWidth = 276;
constexpr int kHudHeight = 56;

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
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", total_sec / 60, total_sec % 60);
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
                     double a) {
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_from_string(font_desc_str);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text.c_str(), -1);

    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_move_to(cr, x, y - th * 0.5);
    pango_cairo_show_layout(cr, layout);

    pango_font_description_free(desc);
    g_object_unref(layout);
}

gboolean on_draw_minimal_brand_icon(GtkWidget*, cairo_t* cr, gpointer) {
    // Clean light squircle + 3 crisp sky-blue bars
    cairo_rounded_rect(cr, 0.5, 0.5, 25.0, 25.0, 6.0);
    cairo_set_source_rgba(cr, 0.97, 0.98, 0.99, 1.0);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.88, 0.90, 0.93, 1.0);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, 0.145, 0.388, 0.922, 1.0);
    const double h[3] = {7.0, 13.0, 7.0};
    for (int i = 0; i < 3; ++i) {
        double bx = 7.0 + i * 5.0;
        cairo_rounded_rect(cr, bx, 13.0 - h[i] * 0.5, 2.2, h[i], 1.1);
        cairo_fill(cr);
    }
    return FALSE;
}

// Crisp, refreshing light native desktop CSS (Apple / Notion / Typeless Light feel)
const char* kNativeBlackCss = R"CSS(
window.tv-window {
    background-color: #FFFFFF;
    color: #18181B;
    font-family: "Noto Sans CJK SC", "Inter", "Ubuntu", "Cantarell", sans-serif;
    font-size: 13px;
}

.tv-sidebar {
    background-color: #F7F7F8;
    border-right: 1px solid #EAECEF;
}

.tv-brand-title {
    font-size: 15px;
    font-weight: 700;
    color: #111827;
    letter-spacing: 0.1px;
}

button.tv-nav-btn {
    background-image: none;
    background-color: transparent;
    border: none;
    border-radius: 8px;
    padding: 8px 12px;
    color: #6B7280;
    font-size: 13px;
    font-weight: 500;
    box-shadow: none;
}

button.tv-nav-btn:hover {
    background-color: #EFEFF1;
    color: #18181B;
}

button.tv-nav-btn.active {
    background-color: #FFFFFF;
    color: #111827;
    font-weight: 600;
    box-shadow: 0 1px 2px rgba(0, 0, 0, 0.06);
}

.tv-sidebar-footer {
    border-top: 1px solid #E5E7EB;
    padding-top: 12px;
}

.tv-dot-ok {
    color: #10B981;
    font-size: 10px;
}

.tv-dot-warn {
    color: #F59E0B;
    font-size: 10px;
}

.tv-status-text {
    font-size: 12px;
    color: #4B5563;
}

.tv-hotkey-meta {
    font-size: 11px;
    color: #9CA3AF;
}

.tv-toolbar {
    border-bottom: 1px solid #F0F1F3;
    padding-bottom: 14px;
}

entry.tv-search {
    background-image: none;
    background-color: #F9FAFB;
    color: #18181B;
    border: 1px solid #E5E7EB;
    border-radius: 8px;
    padding: 6px 10px;
    min-height: 20px;
    box-shadow: none;
}

entry.tv-search:focus {
    background-color: #FFFFFF;
    border-color: #2563EB;
}

button.tv-btn-primary {
    background-image: none;
    background-color: #18181B;
    color: #FFFFFF;
    border: 1px solid #18181B;
    border-radius: 8px;
    padding: 6px 14px;
    font-size: 13px;
    font-weight: 600;
    box-shadow: none;
}

button.tv-btn-primary:hover {
    background-color: #27272A;
}

button.tv-btn-recording {
    background-image: none;
    background-color: #EF4444;
    color: #FFFFFF;
    border: 1px solid #EF4444;
    border-radius: 8px;
    padding: 6px 14px;
    font-size: 13px;
    font-weight: 600;
    box-shadow: none;
}

button.tv-btn-recording:hover {
    background-color: #DC2626;
}

button.tv-btn-secondary {
    background-image: none;
    background-color: #FFFFFF;
    color: #4B5563;
    border: 1px solid #E5E7EB;
    border-radius: 8px;
    padding: 6px 11px;
    font-size: 12px;
    font-weight: 500;
    box-shadow: none;
}

button.tv-btn-secondary:hover {
    background-color: #F3F4F6;
    color: #111827;
    border-color: #D1D5DB;
}

.tv-hist-row {
    background-color: #FAFAFB;
    border: 1px solid #ECEEF2;
    border-radius: 10px;
    padding: 12px 14px;
}

.tv-hist-row:hover {
    background-color: #F4F5F7;
    border-color: #DFE3EA;
}

.tv-hist-text {
    font-size: 14px;
    color: #111827;
}

.tv-hist-meta {
    font-size: 11px;
    color: #9CA3AF;
}

button.tv-link-btn {
    background-image: none;
    background-color: transparent;
    border: none;
    padding: 2px 6px;
    color: #6B7280;
    font-size: 12px;
    box-shadow: none;
}

button.tv-link-btn:hover {
    color: #111827;
}

button.tv-link-danger:hover {
    color: #EF4444;
}

.tv-empty-label {
    font-size: 13px;
    color: #9CA3AF;
}

.tv-page-title {
    font-size: 16px;
    font-weight: 600;
    color: #111827;
}

.tv-settings-group {
    background-color: #FAFAFB;
    border: 1px solid #ECEEF2;
    border-radius: 10px;
    padding: 4px 16px;
}

.tv-setting-row {
    padding: 11px 0px;
    border-bottom: 1px solid #ECEEF2;
}

.tv-setting-row-last {
    padding: 11px 0px;
    border-bottom: none;
}

.tv-setting-label {
    font-size: 13px;
    font-weight: 500;
    color: #18181B;
}

.tv-setting-desc {
    font-size: 11px;
    color: #6B7280;
}

combobox button.combo {
    background-image: none;
    background-color: #FFFFFF;
    color: #18181B;
    border: 1px solid #D1D5DB;
    border-radius: 7px;
    padding: 4px 10px;
    box-shadow: none;
}

combobox button.combo:hover {
    background-color: #F9FAFB;
    border-color: #9CA3AF;
}

checkbutton.tv-check {
    color: #374151;
    font-size: 13px;
}

scrollbar slider {
    background-color: #D1D5DB;
    border-radius: 4px;
    min-width: 5px;
}

scrollbar slider:hover {
    background-color: #9CA3AF;
}
)CSS";

const char* kSniIntrospectionXml = R"XML(
<node>
  <interface name="org.kde.StatusNotifierItem">
    <method name="Activate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="SecondaryActivate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="ContextMenu">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="Scroll">
      <arg name="delta" type="i" direction="in"/>
      <arg name="orientation" type="s" direction="in"/>
    </method>
    <signal name="NewTitle"/>
    <signal name="NewIcon"/>
    <signal name="NewStatus">
      <arg name="status" type="s"/>
    </signal>
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="WindowId" type="u" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconThemePath" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="OverlayIconName" type="s" access="read"/>
    <property name="AttentionIconName" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <property name="Menu" type="o" access="read"/>
  </interface>
</node>
)XML";

const char* kDbusMenuIntrospectionXml = R"XML(
<node>
  <interface name="com.canonical.dbusmenu">
    <method name="GetLayout">
      <arg name="parentId" type="i" direction="in"/>
      <arg name="recursionDepth" type="i" direction="in"/>
      <arg name="propertyNames" type="as" direction="in"/>
      <arg name="revision" type="u" direction="out"/>
      <arg name="layout" type="(ia{sv}av)" direction="out"/>
    </method>
    <method name="GetGroupProperties">
      <arg name="ids" type="ai" direction="in"/>
      <arg name="propertyNames" type="as" direction="in"/>
      <arg name="properties" type="a(ia{sv})" direction="out"/>
    </method>
    <method name="Event">
      <arg name="id" type="i" direction="in"/>
      <arg name="eventId" type="s" direction="in"/>
      <arg name="data" type="v" direction="in"/>
      <arg name="timestamp" type="u" direction="in"/>
    </method>
    <method name="AboutToShow">
      <arg name="id" type="i" direction="in"/>
      <arg name="needUpdate" type="b" direction="out"/>
    </method>
    <signal name="LayoutUpdated">
      <arg name="revision" type="u"/>
      <arg name="parent" type="i"/>
    </signal>
    <property name="Version" type="u" access="read"/>
    <property name="TextDirection" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconThemePath" type="as" access="read"/>
  </interface>
</node>
)XML";

GVariant* make_menu_item(int id, const char* label, bool enabled = true, bool is_sep = false) {
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
    if (is_sep) {
        g_variant_builder_add(&props, "{sv}", "type", g_variant_new_string("separator"));
    } else {
        g_variant_builder_add(&props, "{sv}", "label", g_variant_new_string(label));
        g_variant_builder_add(&props, "{sv}", "enabled", g_variant_new_boolean(enabled));
        g_variant_builder_add(&props, "{sv}", "visible", g_variant_new_boolean(TRUE));
    }
    GVariantBuilder empty_children;
    g_variant_builder_init(&empty_children, G_VARIANT_TYPE("av"));
    return g_variant_new_variant(g_variant_new("(ia{sv}av)", id, &props, &empty_children));
}

GVariant* build_dbusmenu_layout() {
    GVariantBuilder root_props;
    g_variant_builder_init(&root_props, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&root_props, "{sv}", "children-display", g_variant_new_string("submenu"));

    GVariantBuilder children;
    g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
    g_variant_builder_add_value(&children, make_menu_item(1, "打开 Typevoice 主页"));
    g_variant_builder_add_value(&children, make_menu_item(2, "开始 / 停止录音"));
    g_variant_builder_add_value(&children, make_menu_item(3, "", true, true));
    g_variant_builder_add_value(&children, make_menu_item(4, "偏好设置..."));
    g_variant_builder_add_value(&children, make_menu_item(5, "选择麦克风"));
    g_variant_builder_add_value(&children, make_menu_item(6, "", true, true));
    g_variant_builder_add_value(&children, make_menu_item(7, "版本 1.0.0", false));
    g_variant_builder_add_value(&children, make_menu_item(8, "退出 Typevoice"));

    return g_variant_new("(u(ia{sv}av))", 1u, 0, &root_props, &children);
}

}  // namespace

// ============================================================================
// HudOverlay — Pure-black minimalist bottom-center pill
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
}

void HudOverlay::set_rms_source(std::atomic<float>* rms) { rms_source_ = rms; }

void HudOverlay::set_state(UiState state, const std::string& label) {
    uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        bool was_rec = (state_ == UiState::RecordingPTT || state_ == UiState::RecordingHandsFree);
        bool now_rec = (state == UiState::RecordingPTT || state == UiState::RecordingHandsFree);
        if (now_rec && !was_rec) {
            record_start_ = std::chrono::steady_clock::now();
            bars_.fill(0.0);
        }
        state_ = state;
        label_ = label;
        gen = ++state_gen_;
    }

    auto* payload = new std::pair<HudOverlay*, uint64_t>(this, gen);
    g_idle_add(on_apply_state, payload);
}

gboolean HudOverlay::on_apply_state(gpointer data) {
    std::unique_ptr<std::pair<HudOverlay*, uint64_t>> p(
        static_cast<std::pair<HudOverlay*, uint64_t>*>(data));
    HudOverlay* self = p->first;
    uint64_t gen = p->second;

    UiState st;
    {
        std::lock_guard<std::mutex> lk(self->state_mtx_);
        if (gen != self->state_gen_) return G_SOURCE_REMOVE;
        st = self->state_;
    }

    if (st == UiState::Hidden) {
        if (self->tick_id_ != 0) {
            g_source_remove(self->tick_id_);
            self->tick_id_ = 0;
        }
        if (self->window_ && gtk_widget_get_visible(self->window_)) {
            gtk_widget_hide(self->window_);
        }
        return G_SOURCE_REMOVE;
    }

    if (self->window_) {
        self->reposition();
        gtk_widget_show_all(self->window_);
        gtk_widget_queue_draw(self->drawing_area_);
    }

    if (self->tick_id_ == 0 &&
        (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree || st == UiState::Processing)) {
        self->tick_id_ = g_timeout_add(33, on_tick, self);
    } else if (self->tick_id_ != 0 && (st == UiState::Done || st == UiState::Error)) {
        g_source_remove(self->tick_id_);
        self->tick_id_ = 0;
    }

    if (st == UiState::Done || st == UiState::Error) {
        auto* hide_p = new std::pair<HudOverlay*, uint64_t>(self, gen);
        g_timeout_add(st == UiState::Done ? 1000 : 2000, on_auto_hide, hide_p);
    }
    return G_SOURCE_REMOVE;
}

gboolean HudOverlay::on_auto_hide(gpointer data) {
    std::unique_ptr<std::pair<HudOverlay*, uint64_t>> p(
        static_cast<std::pair<HudOverlay*, uint64_t>*>(data));
    HudOverlay* self = p->first;
    uint64_t gen = p->second;
    {
        std::lock_guard<std::mutex> lk(self->state_mtx_);
        if (gen != self->state_gen_) return G_SOURCE_REMOVE;
        self->state_ = UiState::Hidden;
    }
    if (self->window_ && gtk_widget_get_visible(self->window_)) {
        gtk_widget_hide(self->window_);
    }
    return G_SOURCE_REMOVE;
}

gboolean HudOverlay::on_tick(gpointer data) {
    auto* self = static_cast<HudOverlay*>(data);
    float rms = self->rms_source_ ? self->rms_source_->load() : 0.0f;
    double lvl = std::min(1.0, std::pow(static_cast<double>(rms) * 14.0, 0.75));
    for (size_t i = 0; i + 1 < self->bars_.size(); ++i) {
        self->bars_[i] = self->bars_[i] * 0.3 + self->bars_[i + 1] * 0.7;
    }
    self->bars_.back() = self->bars_.back() * 0.3 + lvl * 0.7;
    self->spinner_angle_ += 0.24;
    if (self->drawing_area_) gtk_widget_queue_draw(self->drawing_area_);
    return G_SOURCE_CONTINUE;
}

void HudOverlay::reposition() {
    GdkDisplay* display = gdk_display_get_default();
    GdkMonitor* mon = gdk_display_get_primary_monitor(display);
    if (!mon) mon = gdk_display_get_monitor(display, 0);
    GdkRectangle geom{};
    gdk_monitor_get_geometry(mon, &geom);
    gtk_window_move(GTK_WINDOW(window_),
                    geom.x + (geom.width - kHudWidth) / 2,
                    geom.y + geom.height - kHudHeight - 40);
}

gboolean HudOverlay::on_draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
    auto* self = static_cast<HudOverlay*>(data);
    self->draw_pill(cr, gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
    return FALSE;
}

void HudOverlay::draw_pill(cairo_t* cr, int w, int h) {
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    const double px = 8.0, py = 6.0;
    const double pw = w - px * 2.0, ph = h - py * 2.0;
    const double cy = py + ph * 0.5;

    // Subtle soft shadow
    cairo_rounded_rect(cr, px, py + 2.0, pw, ph, ph * 0.5);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.12);
    cairo_fill(cr);

    // Clean light frosted white pill body
    cairo_rounded_rect(cr, px, py, pw, ph, ph * 0.5);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.97);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.85, 0.87, 0.90, 1.0);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    UiState st;
    std::string lbl;
    std::chrono::steady_clock::time_point rec_start;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        st = state_;
        lbl = label_;
        rec_start = record_start_;
    }

    const double icon_x = px + 22.0;

    if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
        // Fresh coral red recording dot
        cairo_arc(cr, icon_x, cy, 4.5, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.94, 0.27, 0.27, 1.0);
        cairo_fill(cr);

        int sec = static_cast<int>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - rec_start).count());
        draw_pango_text(cr, lbl.empty() ? "录音中" : lbl, "Sans Bold 10",
                        icon_x + 14.0, cy, 0.09, 0.09, 0.11, 1.0);
        draw_pango_text(cr, format_mmss(sec), "Monospace 9.5",
                        icon_x + 68.0, cy, 0.42, 0.45, 0.50, 1.0);

        // Clean fresh sky-blue level bars
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, 2.2);
        const double start_x = px + pw - 18.0 - static_cast<double>(bars_.size() - 1) * 5.2;
        for (size_t i = 0; i < bars_.size(); ++i) {
            double bh = std::max(3.0, bars_[i] * 18.0);
            double bx = start_x + static_cast<double>(i) * 5.2;
            cairo_set_source_rgba(cr, 0.15, 0.39, 0.92, 0.30 + 0.70 * bars_[i]);
            cairo_move_to(cr, bx, cy - bh * 0.5);
            cairo_line_to(cr, bx, cy + bh * 0.5);
            cairo_stroke(cr);
        }
    } else if (st == UiState::Processing) {
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, 2.0);
        cairo_arc(cr, icon_x, cy, 6.0, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.15, 0.39, 0.92, 0.18);
        cairo_stroke(cr);
        cairo_arc(cr, icon_x, cy, 6.0, spinner_angle_, spinner_angle_ + kPi * 1.1);
        cairo_set_source_rgba(cr, 0.15, 0.39, 0.92, 1.0);
        cairo_stroke(cr);
        draw_pango_text(cr, lbl.empty() ? "识别中..." : lbl, "Sans Bold 10",
                        icon_x + 16.0, cy, 0.15, 0.15, 0.18, 1.0);
    } else if (st == UiState::Done) {
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_set_line_width(cr, 2.0);
        cairo_set_source_rgba(cr, 0.06, 0.72, 0.50, 1.0);
        cairo_move_to(cr, icon_x - 4.0, cy + 0.5);
        cairo_line_to(cr, icon_x - 1.0, cy + 3.5);
        cairo_line_to(cr, icon_x + 4.5, cy - 3.0);
        cairo_stroke(cr);
        draw_pango_text(cr, lbl.empty() ? "已输入" : lbl, "Sans Bold 10",
                        icon_x + 16.0, cy, 0.09, 0.09, 0.11, 1.0);
    } else if (st == UiState::Error) {
        cairo_arc(cr, icon_x, cy, 4.5, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.96, 0.62, 0.04, 1.0);
        cairo_fill(cr);
        draw_pango_text(cr, lbl.empty() ? "服务未连接" : lbl, "Sans Bold 10",
                        icon_x + 16.0, cy, 0.09, 0.09, 0.11, 1.0);
    }
}

// ============================================================================
// MainWindow — Clean Pure-Black Native Utility
// ============================================================================

MainWindow::~MainWindow() { shutdown(); }

void MainWindow::shutdown() {
    if (!alive_.exchange(false)) return;
    if (ui_tick_id_ != 0) {
        g_source_remove(ui_tick_id_);
        ui_tick_id_ = 0;
    }
    if (health_timer_id_ != 0) {
        g_source_remove(health_timer_id_);
        health_timer_id_ = 0;
    }
    cleanup_status_notifier();
    if (window_) {
        gtk_widget_destroy(window_);
        window_ = nullptr;
    }
}

void MainWindow::apply_css() {
    GtkCssProvider* provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, kNativeBlackCss, -1, nullptr);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}

std::string MainWindow::find_icon_path() const {
    static const char* kCandidates[] = {
        "/usr/share/icons/hicolor/256x256/apps/typevoice.png",
        "/usr/share/pixmaps/typevoice.png",
        "./assets/icon.png",
        "/home/verser/Python/Qwen3-ASR/assets/icon.png",
    };
    for (const char* p : kCandidates) {
        if (access(p, R_OK) == 0) return p;
    }
    return "";
}

std::string MainWindow::hotkey_display_name(const std::string& hk) {
    std::string k = to_lower_ascii(hk);
    if (k == "ralt" || k == "right_alt") return "Right Alt";
    if (k == "rctrl" || k == "right_ctrl") return "Right Ctrl";
    if (k == "f9") return "F9";
    if (k == "f8") return "F8";
    if (k == "super_r" || k == "rsuper") return "Right Super";
    if (k == "caps" || k == "capslock") return "Caps Lock";
    return hk;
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

    apply_css();
    history_ = load_history_file();

    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window_), "Typevoice");
    // Golden ratio ~1.618:1 (840 x 520)
    gtk_window_set_default_size(GTK_WINDOW(window_), 840, 520);
    gtk_widget_set_size_request(window_, 720, 445);
    gtk_window_set_position(GTK_WINDOW(window_), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(window_), "tv-window");

    std::string icon_path = find_icon_path();
    if (!icon_path.empty()) {
        gtk_window_set_icon_from_file(GTK_WINDOW(window_), icon_path.c_str(), nullptr);
    }

    g_signal_connect(G_OBJECT(window_), "delete-event", G_CALLBACK(on_window_delete), this);

    GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_container_add(GTK_CONTAINER(window_), hbox);

    gtk_box_pack_start(GTK_BOX(hbox), build_sidebar(), FALSE, FALSE, 0);

    stack_ = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack_), GTK_STACK_TRANSITION_TYPE_NONE);
    gtk_stack_add_named(GTK_STACK(stack_), build_history_page(), "history");
    gtk_stack_add_named(GTK_STACK(stack_), build_settings_page(), "settings");
    gtk_box_pack_start(GTK_BOX(hbox), stack_, TRUE, TRUE, 0);

    select_page("history");
    refresh_history_list();
    populate_audio_devices();
    update_sidebar_meta();

    ui_tick_id_ = g_timeout_add(250, on_timer_tick, this);
    health_timer_id_ = g_timeout_add(3000, on_health_poll_timer, this);
    trigger_health_check_async();
    init_status_notifier();

    bool start_hidden = false;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        start_hidden = cfg_->start_hidden;
    }
    if (!start_hidden) {
        gtk_widget_show_all(window_);
    }
}

GtkWidget* MainWindow::build_sidebar() {
    GtkWidget* side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_size_request(side, 168, -1);
    gtk_container_set_border_width(GTK_CONTAINER(side), 14);
    gtk_style_context_add_class(gtk_widget_get_style_context(side), "tv-sidebar");

    // Brand row
    GtkWidget* brand = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    gtk_widget_set_margin_bottom(brand, 14);
    std::string icon_path = find_icon_path();
    GtkWidget* icon_w = nullptr;
    if (!icon_path.empty()) {
        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(icon_path.c_str(), 26, 26, TRUE, nullptr);
        if (pb) {
            icon_w = gtk_image_new_from_pixbuf(pb);
            g_object_unref(pb);
        }
    }
    if (!icon_w) {
        icon_w = gtk_drawing_area_new();
        gtk_widget_set_size_request(icon_w, 26, 26);
        g_signal_connect(G_OBJECT(icon_w), "draw", G_CALLBACK(on_draw_minimal_brand_icon), nullptr);
    }
    GtkWidget* title = gtk_label_new("Typevoice");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "tv-brand-title");
    gtk_box_pack_start(GTK_BOX(brand), icon_w, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brand), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(side), brand, FALSE, FALSE, 0);

    // Nav buttons
    nav_history_btn_ = gtk_button_new_with_label("听写记录");
    gtk_widget_set_halign(gtk_bin_get_child(GTK_BIN(nav_history_btn_)), GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(nav_history_btn_), "tv-nav-btn");
    g_signal_connect(G_OBJECT(nav_history_btn_), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        static_cast<MainWindow*>(d)->select_page("history");
    }), this);

    nav_settings_btn_ = gtk_button_new_with_label("偏好设置");
    gtk_widget_set_halign(gtk_bin_get_child(GTK_BIN(nav_settings_btn_)), GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(nav_settings_btn_), "tv-nav-btn");
    g_signal_connect(G_OBJECT(nav_settings_btn_), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        static_cast<MainWindow*>(d)->select_page("settings");
    }), this);

    gtk_box_pack_start(GTK_BOX(side), nav_history_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(side), nav_settings_btn_, FALSE, FALSE, 0);

    // Spacer
    gtk_box_pack_start(GTK_BOX(side), gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), TRUE, TRUE, 0);

    // Bottom quiet status
    GtkWidget* foot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(foot), "tv-sidebar-footer");

    GtkWidget* status_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    engine_dot_ = gtk_label_new("●");
    gtk_style_context_add_class(gtk_widget_get_style_context(engine_dot_), "tv-dot-warn");
    engine_label_ = gtk_label_new("检测引擎...");
    gtk_style_context_add_class(gtk_widget_get_style_context(engine_label_), "tv-status-text");
    gtk_box_pack_start(GTK_BOX(status_row), engine_dot_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status_row), engine_label_, FALSE, FALSE, 0);

    hotkey_label_ = gtk_label_new("快捷键：Right Alt");
    gtk_widget_set_halign(hotkey_label_, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(hotkey_label_), "tv-hotkey-meta");

    gtk_box_pack_start(GTK_BOX(foot), status_row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(foot), hotkey_label_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(side), foot, FALSE, FALSE, 0);

    return side;
}

GtkWidget* MainWindow::build_history_page() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(page), 18);

    // Clean top toolbar
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "tv-toolbar");

    search_entry_ = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(search_entry_), "搜索听写记录...");
    gtk_style_context_add_class(gtk_widget_get_style_context(search_entry_), "tv-search");
    g_signal_connect(G_OBJECT(search_entry_), "search-changed", G_CALLBACK(+[](GtkSearchEntry* e, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        self->search_query_ = gtk_entry_get_text(GTK_ENTRY(e));
        self->refresh_history_list();
    }), this);

    record_btn_ = gtk_button_new_with_label("开始录音");
    gtk_style_context_add_class(gtk_widget_get_style_context(record_btn_), "tv-btn-primary");
    g_signal_connect(G_OBJECT(record_btn_), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        if (self->on_toggle_record_) self->on_toggle_record_();
    }), this);

    export_btn_ = gtk_button_new_with_label("导出");
    gtk_style_context_add_class(gtk_widget_get_style_context(export_btn_), "tv-btn-secondary");
    g_signal_connect(G_OBJECT(export_btn_), "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        const char* home = std::getenv("HOME");
        std::string out = home ? (std::string(home) + "/Typevoice_history.md") : "/tmp/Typevoice_history.md";
        if (export_history_markdown(self->history_, out)) {
            gtk_button_set_label(btn, "已导出");
            g_timeout_add(1500, [](gpointer b) -> gboolean {
                gtk_button_set_label(GTK_BUTTON(b), "导出");
                return G_SOURCE_REMOVE;
            }, btn);
        }
    }), this);

    GtkWidget* clear_btn = gtk_button_new_with_label("清空");
    gtk_style_context_add_class(gtk_widget_get_style_context(clear_btn), "tv-btn-secondary");
    g_signal_connect(G_OBJECT(clear_btn), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        self->history_.clear();
        save_history_file(self->history_);
        self->refresh_history_list();
    }), this);

    gtk_box_pack_start(GTK_BOX(bar), search_entry_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bar), record_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), export_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), clear_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), bar, FALSE, FALSE, 0);

    // Scrollable history list
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), FALSE);
    history_list_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_add(GTK_CONTAINER(scroll), history_list_box_);
    gtk_box_pack_start(GTK_BOX(page), scroll, TRUE, TRUE, 0);

    return page;
}

GtkWidget* MainWindow::build_settings_page() {
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), FALSE);

    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_container_set_border_width(GTK_CONTAINER(page), 20);
    gtk_container_add(GTK_CONTAINER(scroll), page);

    GtkWidget* title = gtk_label_new("偏好设置");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "tv-page-title");
    gtk_box_pack_start(GTK_BOX(page), title, FALSE, FALSE, 0);

    GtkWidget* group = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(group), "tv-settings-group");
    gtk_box_pack_start(GTK_BOX(page), group, FALSE, FALSE, 0);

    auto add_row = [&](const char* name, const char* desc, GtkWidget* control, bool last = false) {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_style_context_add_class(gtk_widget_get_style_context(row),
                                    last ? "tv-setting-row-last" : "tv-setting-row");
        GtkWidget* left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        GtkWidget* l1 = gtk_label_new(name);
        gtk_widget_set_halign(l1, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(l1), "tv-setting-label");
        gtk_box_pack_start(GTK_BOX(left), l1, FALSE, FALSE, 0);
        if (desc && desc[0]) {
            GtkWidget* l2 = gtk_label_new(desc);
            gtk_widget_set_halign(l2, GTK_ALIGN_START);
            gtk_style_context_add_class(gtk_widget_get_style_context(l2), "tv-setting-desc");
            gtk_box_pack_start(GTK_BOX(left), l2, FALSE, FALSE, 0);
        }
        gtk_box_pack_start(GTK_BOX(row), left, TRUE, TRUE, 0);
        gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
        gtk_box_pack_end(GTK_BOX(row), control, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(group), row, FALSE, FALSE, 0);
    };

    auto on_changed = G_CALLBACK(+[](GtkWidget*, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        if (self->updating_settings_ui_) return;
        bool hk_changed = false;
        {
            std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
            const char* mode_id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(self->mode_combo_));
            if (mode_id) self->cfg_->mode = mode_id;

            const char* hk_id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(self->hotkey_combo_));
            if (hk_id && self->cfg_->hotkey != hk_id) {
                self->cfg_->hotkey = hk_id;
                hk_changed = true;
            }

            const char* lang_id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(self->lang_combo_));
            if (lang_id) self->cfg_->language = (std::strcmp(lang_id, "auto") == 0) ? "" : lang_id;

            int dev_idx = gtk_combo_box_get_active(GTK_COMBO_BOX(self->device_combo_));
            if (dev_idx >= 0 && static_cast<size_t>(dev_idx) < self->devices_.size()) {
                self->cfg_->backend = self->devices_[static_cast<size_t>(dev_idx)].backend;
                self->cfg_->device = self->devices_[static_cast<size_t>(dev_idx)].id;
            }

            self->cfg_->no_paste = !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->paste_check_));
            self->cfg_->restore_clipboard = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->restore_clip_check_));
            self->cfg_->polish = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->polish_check_));
            save_config_file(*self->cfg_);
        }
        self->update_sidebar_meta();
        if (hk_changed && self->on_hotkey_changed_) self->on_hotkey_changed_();
    });

    // 1. Audio input device
    GtkWidget* dev_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    device_combo_ = gtk_combo_box_text_new();
    gtk_widget_set_size_request(device_combo_, 210, -1);
    GList* cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(device_combo_));
    if (cells && GTK_IS_CELL_RENDERER_TEXT(cells->data)) {
        g_object_set(cells->data, "ellipsize", PANGO_ELLIPSIZE_END, "max-width-chars", 24, nullptr);
    }
    g_list_free(cells);
    g_signal_connect(G_OBJECT(device_combo_), "changed", on_changed, this);
    GtkWidget* refresh_btn = gtk_button_new_with_label("刷新");
    gtk_style_context_add_class(gtk_widget_get_style_context(refresh_btn), "tv-btn-secondary");
    g_signal_connect(G_OBJECT(refresh_btn), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        static_cast<MainWindow*>(d)->populate_audio_devices();
    }), this);
    gtk_box_pack_start(GTK_BOX(dev_box), device_combo_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(dev_box), refresh_btn, FALSE, FALSE, 0);
    add_row("录音设备", "选择 PulseAudio 或 ALSA 硬件麦克风", dev_box);

    // 2. Hotkey
    hotkey_combo_ = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "ralt", "Right Alt");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "rctrl", "Right Ctrl");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "f9", "F9");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "f8", "F8");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "super_r", "Right Super");
    g_signal_connect(G_OBJECT(hotkey_combo_), "changed", on_changed, this);
    add_row("全局快捷键", "在任意软件中触发语音输入", hotkey_combo_);

    // 3. Mode
    mode_combo_ = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode_combo_), "toggle", "按一下开始，再按一下结束");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode_combo_), "ptt", "按住说话，松开结束");
    g_signal_connect(G_OBJECT(mode_combo_), "changed", on_changed, this);
    add_row("触发方式", "推荐使用「按一下切换」，无需长按", mode_combo_);

    // 4. Language
    lang_combo_ = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "auto", "自动识别（52 种语言/方言）");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Chinese", "中文");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "English", "English");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Cantonese", "粤语");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Japanese", "日本語");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Korean", "한국어");
    g_signal_connect(G_OBJECT(lang_combo_), "changed", on_changed, this);
    add_row("识别语言", "留空自动检测中英混说与常见方言", lang_combo_);

    // 5. Toggles
    paste_check_ = gtk_check_button_new_with_label("开启");
    gtk_style_context_add_class(gtk_widget_get_style_context(paste_check_), "tv-check");
    g_signal_connect(G_OBJECT(paste_check_), "toggled", on_changed, this);
    add_row("自动上屏", "识别完成后直接粘贴到当前光标位置", paste_check_);

    restore_clip_check_ = gtk_check_button_new_with_label("开启");
    gtk_style_context_add_class(gtk_widget_get_style_context(restore_clip_check_), "tv-check");
    g_signal_connect(G_OBJECT(restore_clip_check_), "toggled", on_changed, this);
    add_row("恢复原剪贴板", "粘贴完成后自动还原之前的剪贴板内容", restore_clip_check_);

    polish_check_ = gtk_check_button_new_with_label("开启");
    gtk_style_context_add_class(gtk_widget_get_style_context(polish_check_), "tv-check");
    g_signal_connect(G_OBJECT(polish_check_), "toggled", on_changed, this);
    add_row("口语整理", "去除口癖与句中口误（需服务端配置模型）", polish_check_, true);

    // Sync initial values
    updating_settings_ui_ = true;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(hotkey_combo_), cfg_->hotkey.c_str());
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(mode_combo_), cfg_->mode.c_str());
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(lang_combo_),
                                    cfg_->language.empty() ? "auto" : cfg_->language.c_str());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(paste_check_), !cfg_->no_paste);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(restore_clip_check_), cfg_->restore_clipboard);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(polish_check_), cfg_->polish);
    }
    updating_settings_ui_ = false;

    return scroll;
}

void MainWindow::select_page(const char* page_name) {
    gtk_stack_set_visible_child_name(GTK_STACK(stack_), page_name);
    auto set_active = [](GtkWidget* btn, bool on) {
        GtkStyleContext* sc = gtk_widget_get_style_context(btn);
        if (on) gtk_style_context_add_class(sc, "active");
        else gtk_style_context_remove_class(sc, "active");
    };
    set_active(nav_history_btn_, std::strcmp(page_name, "history") == 0);
    set_active(nav_settings_btn_, std::strcmp(page_name, "settings") == 0);
}

void MainWindow::populate_audio_devices() {
    updating_settings_ui_ = true;
    devices_ = list_audio_devices();
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(device_combo_));

    std::string cur_backend, cur_dev;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        cur_backend = cfg_->backend;
        cur_dev = cfg_->device;
    }

    int active_idx = 0;
    for (size_t i = 0; i < devices_.size(); ++i) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(device_combo_), devices_[i].label.c_str());
        if (devices_[i].backend == cur_backend && devices_[i].id == cur_dev) {
            active_idx = static_cast<int>(i);
        }
    }
    if (!devices_.empty()) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(device_combo_), active_idx);
    }
    updating_settings_ui_ = false;
}

void MainWindow::update_sidebar_meta() {
    std::string hk;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        hk = cfg_->hotkey;
    }
    std::string text = "快捷键：" + hotkey_display_name(hk);
    gtk_label_set_text(GTK_LABEL(hotkey_label_), text.c_str());
}

void MainWindow::update_engine_badge(bool online) {
    GtkStyleContext* sc = gtk_widget_get_style_context(engine_dot_);
    gtk_style_context_remove_class(sc, online ? "tv-dot-warn" : "tv-dot-ok");
    gtk_style_context_add_class(sc, online ? "tv-dot-ok" : "tv-dot-warn");
    gtk_label_set_text(GTK_LABEL(engine_label_), online ? "引擎已就绪" : "服务未连接");
}

void MainWindow::copy_text_with_feedback(const std::string& text, GtkWidget* btn) {
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(cb, text.c_str(), static_cast<gint>(text.size()));
    gtk_clipboard_store(cb);
    gtk_button_set_label(GTK_BUTTON(btn), "已复制");
    g_timeout_add(1200, [](gpointer b) -> gboolean {
        if (GTK_IS_BUTTON(b)) gtk_button_set_label(GTK_BUTTON(b), "复制");
        return G_SOURCE_REMOVE;
    }, btn);
}

GtkWidget* MainWindow::create_history_row(const HistoryEntry& entry) {
    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(row), "tv-hist-row");

    GtkWidget* text_lbl = gtk_label_new(entry.text.c_str());
    gtk_widget_set_halign(text_lbl, GTK_ALIGN_START);
    gtk_label_set_xalign(GTK_LABEL(text_lbl), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(text_lbl), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(text_lbl), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(text_lbl), 42);
    gtk_label_set_selectable(GTK_LABEL(text_lbl), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(text_lbl), "tv-hist-text");

    GtkWidget* bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    std::string meta = entry.date.empty() ? entry.timestamp : (entry.date + " " + entry.timestamp);
    if (!entry.language.empty()) meta += " · " + entry.language;
    if (!entry.latency_ms.empty()) meta += " · " + entry.latency_ms + "ms";

    GtkWidget* meta_lbl = gtk_label_new(meta.c_str());
    gtk_widget_set_halign(meta_lbl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(meta_lbl), "tv-hist-meta");

    GtkWidget* copy_btn = gtk_button_new_with_label("复制");
    gtk_style_context_add_class(gtk_widget_get_style_context(copy_btn), "tv-link-btn");
    auto* copy_ctx = new std::pair<MainWindow*, std::string>(this, entry.text);
    auto copy_cb = +[](GtkButton* b, gpointer d) {
        using Pair = std::pair<MainWindow*, std::string>;
        auto* p = static_cast<Pair*>(d);
        p->first->copy_text_with_feedback(p->second, GTK_WIDGET(b));
    };
    auto copy_free = [](gpointer d, GClosure*) {
        delete static_cast<std::pair<MainWindow*, std::string>*>(d);
    };
    g_signal_connect_data(G_OBJECT(copy_btn), "clicked", G_CALLBACK(copy_cb),
                          copy_ctx, copy_free, static_cast<GConnectFlags>(0));

    GtkWidget* del_btn = gtk_button_new_with_label("删除");
    gtk_style_context_add_class(gtk_widget_get_style_context(del_btn), "tv-link-btn");
    gtk_style_context_add_class(gtk_widget_get_style_context(del_btn), "tv-link-danger");
    auto* del_ctx = new std::pair<MainWindow*, std::string>(this, entry.id);
    auto del_cb = +[](GtkButton*, gpointer d) {
        using Pair = std::pair<MainWindow*, std::string>;
        auto* p = static_cast<Pair*>(d);
        auto& h = p->first->history_;
        h.erase(std::remove_if(h.begin(), h.end(), [&](const HistoryEntry& e) {
            return e.id == p->second;
        }), h.end());
        save_history_file(h);
        p->first->refresh_history_list();
    };
    g_signal_connect_data(G_OBJECT(del_btn), "clicked", G_CALLBACK(del_cb),
                          del_ctx, copy_free, static_cast<GConnectFlags>(0));

    gtk_box_pack_start(GTK_BOX(bottom), meta_lbl, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(bottom), del_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bottom), copy_btn, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(row), text_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), bottom, FALSE, FALSE, 0);
    return row;
}

void MainWindow::refresh_history_list() {
    GList* children = gtk_container_get_children(GTK_CONTAINER(history_list_box_));
    for (GList* it = children; it != nullptr; it = it->next) {
        gtk_widget_destroy(GTK_WIDGET(it->data));
    }
    g_list_free(children);

    std::string q = to_lower_ascii(search_query_);
    int shown = 0;
    for (auto it = history_.rbegin(); it != history_.rend(); ++it) {
        if (!q.empty()) {
            std::string hay = to_lower_ascii(it->text + " " + it->language);
            if (hay.find(q) == std::string::npos) continue;
        }
        gtk_box_pack_start(GTK_BOX(history_list_box_), create_history_row(*it), FALSE, FALSE, 0);
        ++shown;
    }

    if (shown == 0) {
        GtkWidget* empty = gtk_label_new(q.empty() ? "暂无听写记录，轻按快捷键或点击「开始录音」即可输入"
                                                   : "没有匹配的听写记录");
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "tv-empty-label");
        gtk_widget_set_margin_top(empty, 48);
        gtk_box_pack_start(GTK_BOX(history_list_box_), empty, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(history_list_box_);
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

void MainWindow::set_dictation_state(UiState state, const std::string&) {
    auto* p = new std::pair<MainWindow*, UiState>(this, state);
    g_idle_add([](gpointer d) -> gboolean {
        std::unique_ptr<std::pair<MainWindow*, UiState>> ctx(
            static_cast<std::pair<MainWindow*, UiState>*>(d));
        MainWindow* self = ctx->first;
        if (!self->alive_.load() || !self->record_btn_) return G_SOURCE_REMOVE;
        bool was_rec = (self->ui_state_ == UiState::RecordingPTT || self->ui_state_ == UiState::RecordingHandsFree);
        bool now_rec = (ctx->second == UiState::RecordingPTT || ctx->second == UiState::RecordingHandsFree);
        if (now_rec && !was_rec) self->record_start_ = std::chrono::steady_clock::now();
        self->ui_state_ = ctx->second;

        GtkStyleContext* sc = gtk_widget_get_style_context(self->record_btn_);
        gtk_style_context_remove_class(sc, "tv-btn-primary");
        gtk_style_context_remove_class(sc, "tv-btn-recording");

        if (now_rec) {
            gtk_style_context_add_class(sc, "tv-btn-recording");
            gtk_button_set_label(GTK_BUTTON(self->record_btn_), "停止 00:00");
        } else if (ctx->second == UiState::Processing) {
            gtk_style_context_add_class(sc, "tv-btn-primary");
            gtk_button_set_label(GTK_BUTTON(self->record_btn_), "识别中...");
        } else {
            gtk_style_context_add_class(sc, "tv-btn-primary");
            gtk_button_set_label(GTK_BUTTON(self->record_btn_), "开始录音");
        }
        return G_SOURCE_REMOVE;
    }, p);
}

void MainWindow::add_entry_async(const HistoryEntry& entry) {
    append_history_file(entry);
    auto* p = new std::pair<MainWindow*, HistoryEntry>(this, entry);
    g_idle_add([](gpointer d) -> gboolean {
        std::unique_ptr<std::pair<MainWindow*, HistoryEntry>> ctx(
            static_cast<std::pair<MainWindow*, HistoryEntry>*>(d));
        if (!ctx->first->alive_.load()) return G_SOURCE_REMOVE;
        ctx->first->history_.push_back(ctx->second);
        ctx->first->refresh_history_list();
        return G_SOURCE_REMOVE;
    }, p);
}

gboolean MainWindow::on_window_delete(GtkWidget* w, GdkEvent*, gpointer) {
    gtk_widget_hide(w);
    return TRUE;
}

gboolean MainWindow::on_timer_tick(gpointer data) {
    auto* self = static_cast<MainWindow*>(data);
    if (self->ui_state_ == UiState::RecordingPTT || self->ui_state_ == UiState::RecordingHandsFree) {
        int sec = static_cast<int>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - self->record_start_).count());
        std::string lbl = "停止 " + format_mmss(sec);
        gtk_button_set_label(GTK_BUTTON(self->record_btn_), lbl.c_str());
    }
    return G_SOURCE_CONTINUE;
}

gboolean MainWindow::on_health_poll_timer(gpointer data) {
    static_cast<MainWindow*>(data)->trigger_health_check_async();
    return G_SOURCE_CONTINUE;
}

void MainWindow::trigger_health_check_async() {
    if (health_check_in_flight_.exchange(true)) return;
    std::string url;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        url = cfg_->server_url;
    }
    std::thread([this, url]() {
        bool ok = check_server_health(url);
        health_check_in_flight_.store(false);
        if (!alive_.load()) return;
        auto* p = new std::pair<MainWindow*, bool>(this, ok);
        g_idle_add([](gpointer d) -> gboolean {
            std::unique_ptr<std::pair<MainWindow*, bool>> ctx(
                static_cast<std::pair<MainWindow*, bool>*>(d));
            if (ctx->first->alive_.load()) ctx->first->update_engine_badge(ctx->second);
            return G_SOURCE_REMOVE;
        }, p);
    }).detach();
}

// ============================================================================
// Ubuntu GNOME Top-Right System Tray (org.kde.StatusNotifierItem via GDBus)
// ============================================================================

GVariant* MainWindow::build_sni_icon_pixmap() const {
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("a(iiay)"));

    std::string path = find_icon_path();
    GdkPixbuf* pb = nullptr;
    if (!path.empty()) {
        pb = gdk_pixbuf_new_from_file_at_scale(path.c_str(), 32, 32, TRUE, nullptr);
    }
    if (pb) {
        int w = gdk_pixbuf_get_width(pb);
        int h = gdk_pixbuf_get_height(pb);
        int stride = gdk_pixbuf_get_rowstride(pb);
        int nch = gdk_pixbuf_get_n_channels(pb);
        const guchar* pixels = gdk_pixbuf_get_pixels(pb);

        std::vector<uint8_t> argb(static_cast<size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y) {
            const guchar* row = pixels + y * stride;
            for (int x = 0; x < w; ++x) {
                size_t idx = (static_cast<size_t>(y) * w + x) * 4;
                uint8_t r = row[x * nch + 0];
                uint8_t g = row[x * nch + 1];
                uint8_t b = row[x * nch + 2];
                uint8_t a = (nch >= 4) ? row[x * nch + 3] : 255;
                argb[idx + 0] = a;
                argb[idx + 1] = r;
                argb[idx + 2] = g;
                argb[idx + 3] = b;
            }
        }
        GBytes* bytes = g_bytes_new(argb.data(), argb.size());
        GVariant* arr = g_variant_new_from_bytes(G_VARIANT_TYPE("ay"), bytes, TRUE);
        g_bytes_unref(bytes);
        g_variant_builder_add(&builder, "(ii@ay)", w, h, arr);
        g_object_unref(pb);
    }
    return g_variant_builder_end(&builder);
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
        return;
    }

    static const GDBusInterfaceVTable vtable = {
        // method_call
        +[](GDBusConnection*, const gchar*, const gchar*, const gchar*,
            const gchar* method_name, GVariant*, GDBusMethodInvocation* inv, gpointer data) {
            auto* self = static_cast<MainWindow*>(data);
            if (std::strcmp(method_name, "Activate") == 0 ||
                std::strcmp(method_name, "SecondaryActivate") == 0 ||
                std::strcmp(method_name, "ContextMenu") == 0) {
                self->toggle_visibility();
            }
            g_dbus_method_invocation_return_value(inv, nullptr);
        },
        // get_property
        +[](GDBusConnection*, const gchar*, const gchar*, const gchar*,
            const gchar* prop, GError**, gpointer data) -> GVariant* {
            auto* self = static_cast<MainWindow*>(data);
            if (std::strcmp(prop, "Category") == 0) return g_variant_new_string("ApplicationStatus");
            if (std::strcmp(prop, "Id") == 0) return g_variant_new_string("typevoice");
            if (std::strcmp(prop, "Title") == 0) return g_variant_new_string("Typevoice");
            if (std::strcmp(prop, "Status") == 0) return g_variant_new_string("Active");
            if (std::strcmp(prop, "WindowId") == 0) return g_variant_new_uint32(0);
            if (std::strcmp(prop, "IconName") == 0) return g_variant_new_string("");
            if (std::strcmp(prop, "IconThemePath") == 0) return g_variant_new_string("");
            if (std::strcmp(prop, "IconPixmap") == 0) return self->build_sni_icon_pixmap();
            if (std::strcmp(prop, "OverlayIconName") == 0) return g_variant_new_string("");
            if (std::strcmp(prop, "AttentionIconName") == 0) return g_variant_new_string("");
            if (std::strcmp(prop, "ToolTip") == 0) {
                GVariantBuilder empty_pix;
                g_variant_builder_init(&empty_pix, G_VARIANT_TYPE("a(iiay)"));
                return g_variant_new("(sa(iiay)ss)", "", &empty_pix, "Typevoice", "点击打开或隐藏主窗口");
            }
            if (std::strcmp(prop, "ItemIsMenu") == 0) return g_variant_new_boolean(TRUE);
            if (std::strcmp(prop, "Menu") == 0) return g_variant_new_object_path("/MenuBar");
            return nullptr;
        },
        nullptr,
        {nullptr},
    };

    sni_reg_id_ = g_dbus_connection_register_object(
        dbus_conn_, "/StatusNotifierItem", sni_node_info_->interfaces[0],
        &vtable, this, nullptr, &err);
    if (err) {
        g_error_free(err);
        return;
    }

    // Register com.canonical.dbusmenu at /MenuBar (required by Ubuntu GNOME AppIndicators)
    menu_node_info_ = g_dbus_node_info_new_for_xml(kDbusMenuIntrospectionXml, &err);
    if (menu_node_info_) {
        static const GDBusInterfaceVTable menu_vtable = {
            +[](GDBusConnection*, const gchar*, const gchar*, const gchar*,
                const gchar* method_name, GVariant* params, GDBusMethodInvocation* inv, gpointer data) {
                auto* self = static_cast<MainWindow*>(data);
                if (std::strcmp(method_name, "GetLayout") == 0) {
                    g_dbus_method_invocation_return_value(inv, build_dbusmenu_layout());
                } else if (std::strcmp(method_name, "GetGroupProperties") == 0) {
                    GVariantBuilder empty;
                    g_variant_builder_init(&empty, G_VARIANT_TYPE("a(ia{sv})"));
                    g_dbus_method_invocation_return_value(inv, g_variant_new("(a(ia{sv}))", &empty));
                } else if (std::strcmp(method_name, "AboutToShow") == 0) {
                    g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", FALSE));
                } else if (std::strcmp(method_name, "Event") == 0) {
                    gint32 id = 0;
                    const gchar* ev = nullptr;
                    g_variant_get(params, "(isvu)", &id, &ev, nullptr, nullptr);
                    if (ev && std::strcmp(ev, "clicked") == 0) {
                        if (id == 1) {
                            self->select_page("history");
                            self->present();
                        } else if (id == 2) {
                            if (self->on_toggle_record_) self->on_toggle_record_();
                        } else if (id == 4 || id == 5) {
                            self->select_page("settings");
                            self->present();
                        } else if (id == 8) {
                            gtk_main_quit();
                        }
                    }
                    g_dbus_method_invocation_return_value(inv, nullptr);
                } else {
                    g_dbus_method_invocation_return_value(inv, nullptr);
                }
            },
            +[](GDBusConnection*, const gchar*, const gchar*, const gchar*,
                const gchar* prop, GError**, gpointer) -> GVariant* {
                if (std::strcmp(prop, "Version") == 0) return g_variant_new_uint32(3);
                if (std::strcmp(prop, "TextDirection") == 0) return g_variant_new_string("ltr");
                if (std::strcmp(prop, "Status") == 0) return g_variant_new_string("normal");
                if (std::strcmp(prop, "IconThemePath") == 0) {
                    GVariantBuilder b;
                    g_variant_builder_init(&b, G_VARIANT_TYPE("as"));
                    return g_variant_builder_end(&b);
                }
                return nullptr;
            },
            nullptr,
            {nullptr},
        };
        menu_reg_id_ = g_dbus_connection_register_object(
            dbus_conn_, "/MenuBar", menu_node_info_->interfaces[0],
            &menu_vtable, this, nullptr, &err);
        if (err) {
            g_error_free(err);
            err = nullptr;
        }
    }

    sni_watcher_id_ = g_bus_watch_name_on_connection(
        dbus_conn_, "org.kde.StatusNotifierWatcher", G_BUS_NAME_WATCHER_FLAGS_NONE,
        +[](GDBusConnection*, const gchar*, const gchar*, gpointer data) {
            static_cast<MainWindow*>(data)->register_with_sni_watcher();
        },
        nullptr, this, nullptr);
}

void MainWindow::register_with_sni_watcher() {
    if (!dbus_conn_) return;
    std::string well_known = "org.kde.StatusNotifierItem-" + std::to_string(getpid()) + "-1";
    if (sni_name_id_ == 0) {
        sni_name_id_ = g_bus_own_name_on_connection(
            dbus_conn_, well_known.c_str(), G_BUS_NAME_OWNER_FLAGS_NONE,
            nullptr, nullptr, nullptr, nullptr);
    }
    g_dbus_connection_call(
        dbus_conn_, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem",
        g_variant_new("(s)", well_known.c_str()), nullptr, G_DBUS_CALL_FLAGS_NONE,
        2000, nullptr, nullptr, nullptr);
}

void MainWindow::cleanup_status_notifier() {
    if (sni_watcher_id_ != 0) {
        g_bus_unwatch_name(sni_watcher_id_);
        sni_watcher_id_ = 0;
    }
    if (sni_name_id_ != 0) {
        g_bus_unown_name(sni_name_id_);
        sni_name_id_ = 0;
    }
    if (dbus_conn_ && menu_reg_id_ != 0) {
        g_dbus_connection_unregister_object(dbus_conn_, menu_reg_id_);
        menu_reg_id_ = 0;
    }
    if (dbus_conn_ && sni_reg_id_ != 0) {
        g_dbus_connection_unregister_object(dbus_conn_, sni_reg_id_);
        sni_reg_id_ = 0;
    }
    if (menu_node_info_) {
        g_dbus_node_info_unref(menu_node_info_);
        menu_node_info_ = nullptr;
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

}  // namespace typevoice
