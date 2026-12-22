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

std::string format_mmss(int total_sec) {
    if (total_sec < 0) total_sec = 0;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", total_sec / 60, total_sec % 60);
    return buf;
}

std::string format_chars_compact(int n) {
    if (n >= 1000) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1fK 字", n / 1000.0);
        return buf;
    }
    return std::to_string(n) + " 字";
}

std::string to_lower_ascii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::vector<std::string> split_utf8_chars(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > s.size()) len = s.size() - i;
        out.push_back(s.substr(i, len));
        i += len;
    }
    return out;
}

bool is_ascii_word_ch(const std::string& ch) {
    if (ch.size() != 1) return false;
    unsigned char c = static_cast<unsigned char>(ch[0]);
    return std::isalnum(c) || c == '+' || c == '#' || c == '-' || c == '_';
}

bool is_cjk_ch(const std::string& ch) {
    if (ch.size() != 3) return false;
    unsigned char b0 = static_cast<unsigned char>(ch[0]);
    unsigned char b1 = static_cast<unsigned char>(ch[1]);
    unsigned char b2 = static_cast<unsigned char>(ch[2]);
    uint32_t cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
    return (cp >= 0x4E00 && cp <= 0x9FFF);
}

// Extract minimal clean (wrong, right) word/phrase pair from a user's inline edit
bool extract_word_correction(const std::string& old_text,
                             const std::string& new_text,
                             std::string& out_wrong,
                             std::string& out_right) {
    if (old_text == new_text) return false;
    auto a = split_utf8_chars(old_text);
    auto b = split_utf8_chars(new_text);

    size_t p = 0;
    while (p < a.size() && p < b.size() && a[p] == b[p]) ++p;

    size_t s = 0;
    while (s < (a.size() - p) && s < (b.size() - p) &&
           a[a.size() - 1 - s] == b[b.size() - 1 - s]) {
        ++s;
    }

    size_t a_end = a.size() - s;
    size_t b_end = b.size() - s;

    // Expand across ASCII word boundaries (e.g. "Tableless" -> "Typeless", not "ab" -> "yp")
    while (p > 0 && is_ascii_word_ch(a[p - 1]) &&
           ((p < a_end && is_ascii_word_ch(a[p])) || (p < b_end && is_ascii_word_ch(b[p])))) {
        --p;
    }
    while (a_end < a.size() && b_end < b.size() && is_ascii_word_ch(a[a_end]) &&
           ((a_end > p && is_ascii_word_ch(a[a_end - 1])) || (b_end > p && is_ascii_word_ch(b[b_end - 1])))) {
        ++a_end;
        ++b_end;
    }

    // For a single CJK char diff (e.g. "东"->"冬" in "找东哥"), include 1 adjacent CJK char
    // so the rule becomes "东哥=>冬哥" and never over-replaces unrelated words like "东西".
    if ((a_end - p) == 1 && (b_end - p) == 1 && is_cjk_ch(a[p]) && is_cjk_ch(b[p])) {
        if (a_end < a.size() && b_end < b.size() && is_cjk_ch(a[a_end])) {
            ++a_end;
            ++b_end;
        } else if (p > 0 && is_cjk_ch(a[p - 1])) {
            --p;
        }
    }

    auto join_span = [](const std::vector<std::string>& v, size_t lo, size_t hi) {
        std::string res;
        for (size_t i = lo; i < hi; ++i) res += v[i];
        size_t t0 = res.find_first_not_of(" \t\r\n");
        if (t0 == std::string::npos) return std::string();
        size_t t1 = res.find_last_not_of(" \t\r\n");
        return res.substr(t0, t1 - t0 + 1);
    };

    out_wrong = join_span(a, p, a_end);
    out_right = join_span(b, p, b_end);
    if (out_wrong.empty() || out_right.empty() || out_wrong == out_right) return false;

    // Avoid polluting dictionary if user rewrote a whole long sentence
    if (split_utf8_chars(out_wrong).size() > 16 || split_utf8_chars(out_right).size() > 16) {
        return false;
    }
    return true;
}

gboolean on_draw_minimal_brand_icon(GtkWidget*, cairo_t* cr, gpointer) {
    cairo_rounded_rect(cr, 0.5, 0.5, 25.0, 25.0, 6.0);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
    cairo_fill_preserve(cr);

    cairo_set_source_rgba(cr, 0.09, 0.09, 0.11, 0.12);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, 0.141, 0.345, 0.776, 1.0);
    const double h[3] = {6.5, 12.5, 6.5};
    for (int i = 0; i < 3; ++i) {
        double bx = 7.2 + i * 4.8;
        cairo_rounded_rect(cr, bx, 13.0 - h[i] * 0.5, 2.0, h[i], 1.0);
        cairo_fill(cr);
    }
    return FALSE;
}

// Pure-White Luminous Minimalist Desktop CSS (crisp showroom-fresh palette)
const char* kEditorialLightCss = R"CSS(
window.tv-window {
    background-color: #FFFFFF;
    color: #111111;
    font-family: "Noto Sans CJK SC", "Inter", "Ubuntu", "Cantarell", sans-serif;
    font-size: 13px;
}

scrolledwindow,
scrolledwindow viewport,
stack {
    background-color: transparent;
}

.tv-sidebar-wrap {
    background-color: #FFFFFF;
    padding: 10px 0px 10px 10px;
}

.tv-sidebar {
    background-color: #F7F7F8;
    border-radius: 16px;
    border: 1px solid rgba(0, 0, 0, 0.04);
    padding: 18px 12px 14px 12px;
}

.tv-brand-title {
    font-size: 16px;
    font-weight: 700;
    color: #111111;
}

.tv-brand-tag {
    background-color: #ECECEF;
    color: #6B6B73;
    border: none;
    border-radius: 6px;
    padding: 2px 7px;
    font-size: 10.5px;
    font-weight: 600;
}

button.tv-nav-btn {
    background-image: none;
    background-color: transparent;
    border: none;
    border-radius: 10px;
    padding: 8px 12px;
    color: #52525B;
    font-size: 13.5px;
    font-weight: 500;
    box-shadow: none;
    transition: background-color 110ms ease, color 110ms ease;
}

button.tv-nav-btn:hover {
    background-color: rgba(0, 0, 0, 0.045);
    color: #111111;
}

button.tv-nav-btn.active {
    background-color: #E7E7EB;
    color: #111111;
    font-weight: 600;
    border: none;
    box-shadow: none;
}

.tv-sidebar-card {
    background-color: #FFFFFF;
    border: 1px solid rgba(0, 0, 0, 0.05);
    border-radius: 14px;
    padding: 13px;
    box-shadow: 0 2px 10px rgba(0, 0, 0, 0.035);
}

.tv-dot-ok {
    color: #10B981;
    font-size: 9px;
}

.tv-dot-warn {
    color: #F59E0B;
    font-size: 9px;
}

.tv-status-title {
    font-size: 12.5px;
    font-weight: 600;
    color: #111111;
}

.tv-status-sub {
    font-size: 11px;
    color: #8E8E93;
}

button.tv-btn-blue,
button.tv-btn-primary {
    background-image: none;
    background-color: #1E5BF0;
    color: #FFFFFF;
    border: none;
    border-radius: 999px;
    padding: 8px 16px;
    font-size: 12.5px;
    font-weight: 600;
    box-shadow: 0 2px 8px rgba(30, 91, 240, 0.24);
    transition: background-color 110ms ease, box-shadow 110ms ease;
}

button.tv-btn-blue:hover,
button.tv-btn-primary:hover {
    background-color: #164BD6;
    box-shadow: 0 3px 10px rgba(30, 91, 240, 0.30);
}

button.tv-btn-blue:active,
button.tv-btn-primary:active {
    background-color: #123EB5;
    box-shadow: none;
}

button.tv-btn-recording {
    background-image: none;
    background-color: #EF4444;
    color: #FFFFFF;
    border: none;
    border-radius: 999px;
    padding: 8px 16px;
    font-size: 12.5px;
    font-weight: 600;
    box-shadow: 0 2px 8px rgba(239, 68, 68, 0.26);
    transition: background-color 110ms ease;
}

button.tv-btn-recording:hover {
    background-color: #DC2626;
}

button.tv-btn-recording:active {
    background-color: #B91C1C;
}

button.tv-btn-secondary {
    background-image: none;
    background-color: #F7F7F8;
    color: #27272A;
    border: 1px solid rgba(0, 0, 0, 0.08);
    border-radius: 10px;
    padding: 6px 13px;
    font-size: 12.5px;
    font-weight: 500;
    box-shadow: none;
    transition: background-color 110ms ease, border-color 110ms ease;
}

button.tv-btn-secondary:hover {
    background-color: #EFEFF2;
    color: #111111;
    border-color: rgba(0, 0, 0, 0.14);
}

button.tv-btn-secondary:active {
    background-color: #E7E7EB;
}

/* Home & shared cards */
.tv-hero-headline {
    font-size: 22px;
    font-weight: 700;
    color: #111111;
}

.tv-card-white {
    background-color: #FFFFFF;
    border: 1px solid rgba(0, 0, 0, 0.06);
    border-radius: 16px;
    padding: 4px 18px;
    box-shadow: 0 2px 12px rgba(0, 0, 0, 0.035);
}

.tv-shortcut-row {
    padding: 12px 0px;
    border-bottom: 1px solid rgba(0, 0, 0, 0.055);
}

.tv-shortcut-row-last {
    padding: 12px 0px;
    border-bottom: none;
}

.tv-shortcut-title {
    font-size: 13.5px;
    font-weight: 600;
    color: #111111;
}

.tv-shortcut-desc {
    font-size: 12px;
    color: #8E8E93;
}

.tv-keycap {
    background-image: none;
    background-color: #FFFFFF;
    color: #111111;
    border: 1px solid rgba(0, 0, 0, 0.28);
    border-bottom: 2px solid rgba(0, 0, 0, 0.34);
    border-radius: 7px;
    padding: 3px 11px;
    font-size: 12px;
    font-weight: 600;
}

.tv-keycap-accent {
    background-image: linear-gradient(180deg, #FFFFFF 0%, #EEF2FF 100%);
    background-color: #F4F7FF;
    color: #111111;
    border: 1px solid rgba(30, 91, 240, 0.36);
    border-bottom: 2px solid rgba(30, 91, 240, 0.45);
    border-radius: 7px;
    padding: 3px 11px;
    font-size: 12px;
    font-weight: 600;
}

.tv-right-card {
    background-color: #F7F7F8;
    border: none;
    border-radius: 16px;
    padding: 14px 16px;
    box-shadow: none;
}

.tv-stat-val {
    font-size: 14.5px;
    font-weight: 700;
    color: #111111;
}

.tv-stat-lbl {
    font-size: 12px;
    color: #6B6B73;
}

.tv-section-heading,
.tv-section-title {
    font-size: 13px;
    font-weight: 600;
    color: #27272A;
}

.tv-version-footer {
    font-size: 11px;
    color: #A1A1AA;
}

/* History, Dictionary & Settings */
.tv-page-title {
    font-size: 20px;
    font-weight: 700;
    color: #111111;
}

entry.tv-search {
    background-image: none;
    background-color: #F7F7F8;
    color: #111111;
    border: 1px solid rgba(0, 0, 0, 0.08);
    border-radius: 10px;
    padding: 6px 11px;
    min-height: 18px;
    box-shadow: none;
    transition: border-color 120ms ease, background-color 120ms ease, box-shadow 120ms ease;
}

entry.tv-search:focus {
    background-color: #FFFFFF;
    border-color: #1E5BF0;
    box-shadow: 0 0 0 3px rgba(30, 91, 240, 0.12);
}

scrolledwindow.tv-edit-frame {
    background-color: #FFFFFF;
    border: 1px solid rgba(30, 91, 240, 0.35);
    border-radius: 10px;
    padding: 2px;
}

textview.tv-edit-view,
textview.tv-edit-view text {
    background-color: #FFFFFF;
    color: #111111;
    font-family: "Noto Sans CJK SC", "Inter", "Ubuntu", sans-serif;
    font-size: 13px;
    caret-color: #1E5BF0;
}

.tv-raw-hint {
    font-size: 11.5px;
    color: #8E8E93;
}

.tv-hist-row {
    background-color: #F7F7F8;
    border: 1px solid transparent;
    border-radius: 14px;
    padding: 12px 16px;
    box-shadow: none;
    transition: background-color 110ms ease, border-color 110ms ease;
}

.tv-hist-row:hover {
    background-color: #F2F2F5;
    border-color: rgba(0, 0, 0, 0.06);
}

.tv-hist-text {
    font-size: 13.5px;
    color: #111111;
}

.tv-hist-meta {
    font-size: 11px;
    color: #8E8E93;
}

button.tv-link-btn {
    background-image: none;
    background-color: transparent;
    border: none;
    padding: 2px 6px;
    color: #6B6B73;
    font-size: 12px;
    box-shadow: none;
}

button.tv-link-btn:hover {
    color: #1E5BF0;
}

button.tv-link-danger:hover {
    color: #EF4444;
}

.tv-empty-label {
    font-size: 12.5px;
    color: #8E8E93;
}

.tv-settings-group {
    background-color: #F7F7F8;
    border: none;
    border-radius: 16px;
    padding: 4px 18px;
    box-shadow: none;
}

.tv-setting-row {
    padding: 12px 0px;
    border-bottom: 1px solid rgba(0, 0, 0, 0.055);
}

.tv-setting-row-last {
    padding: 12px 0px;
    border-bottom: none;
}

.tv-setting-label {
    font-size: 13.5px;
    font-weight: 500;
    color: #111111;
}

.tv-setting-desc {
    font-size: 11.5px;
    color: #8E8E93;
}

combobox button.combo {
    background-image: none;
    background-color: #FFFFFF;
    color: #111111;
    border: 1px solid rgba(0, 0, 0, 0.12);
    border-radius: 9px;
    padding: 5px 10px;
    font-size: 12.5px;
    box-shadow: none;
}

combobox button.combo:hover {
    background-color: #FAFAFB;
    border-color: rgba(0, 0, 0, 0.22);
}

checkbutton.tv-check {
    color: #27272A;
    font-size: 12.5px;
}

scrollbar slider {
    background-color: rgba(0, 0, 0, 0.14);
    border-radius: 4px;
    min-width: 5px;
}

scrollbar slider:hover {
    background-color: rgba(0, 0, 0, 0.26);
}

.tv-kw-chip {
    background-color: #FFFFFF;
    color: #27272A;
    border: 1px solid rgba(0, 0, 0, 0.08);
    border-radius: 999px;
    padding: 3px 11px;
    font-size: 12px;
}

.tv-dict-chip {
    background-color: #EEF3FF;
    color: #1E5BF0;
    border: 1px solid rgba(30, 91, 240, 0.18);
    border-radius: 999px;
    padding: 2px 6px 2px 11px;
    font-size: 12.5px;
    font-weight: 500;
}

button.tv-dict-chip-del {
    background-image: none;
    background-color: transparent;
    border: none;
    box-shadow: none;
    color: rgba(30, 91, 240, 0.55);
    padding: 0px 4px;
    min-width: 16px;
    min-height: 16px;
    font-size: 13px;
    font-weight: 600;
}

button.tv-dict-chip-del:hover {
    color: #EF4444;
    background-color: rgba(239, 68, 68, 0.08);
    border-radius: 10px;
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

GVariant* make_radio_menu_item(int id, const std::string& label, bool checked) {
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&props, "{sv}", "label", g_variant_new_string(label.c_str()));
    g_variant_builder_add(&props, "{sv}", "enabled", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&props, "{sv}", "visible", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&props, "{sv}", "toggle-type", g_variant_new_string("radio"));
    g_variant_builder_add(&props, "{sv}", "toggle-state", g_variant_new_int32(checked ? 1 : 0));
    GVariantBuilder empty_children;
    g_variant_builder_init(&empty_children, G_VARIANT_TYPE("av"));
    return g_variant_new_variant(g_variant_new("(ia{sv}av)", id, &props, &empty_children));
}

GVariant* build_dbusmenu_layout(int parent_id,
                                const std::vector<AudioDeviceInfo>& devices,
                                const std::string& cur_backend,
                                const std::string& cur_device,
                                uint32_t revision) {
    auto build_mic_children = [&]() -> GVariantBuilder {
        GVariantBuilder mic_children;
        g_variant_builder_init(&mic_children, G_VARIANT_TYPE("av"));
        if (devices.empty()) {
            g_variant_builder_add_value(&mic_children, make_menu_item(100, "未检测到录音设备", false));
        } else {
            for (size_t i = 0; i < devices.size(); ++i) {
                bool active = (devices[i].backend == cur_backend && devices[i].id == cur_device);
                g_variant_builder_add_value(
                    &mic_children,
                    make_radio_menu_item(100 + static_cast<int>(i), devices[i].label, active));
            }
        }
        return mic_children;
    };

    if (parent_id == 6) {
        GVariantBuilder mic_props;
        g_variant_builder_init(&mic_props, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&mic_props, "{sv}", "label", g_variant_new_string("选择麦克风"));
        g_variant_builder_add(&mic_props, "{sv}", "enabled", g_variant_new_boolean(TRUE));
        g_variant_builder_add(&mic_props, "{sv}", "visible", g_variant_new_boolean(TRUE));
        g_variant_builder_add(&mic_props, "{sv}", "children-display", g_variant_new_string("submenu"));
        GVariantBuilder mic_children = build_mic_children();
        return g_variant_new("(u(ia{sv}av))", revision, 6, &mic_props, &mic_children);
    }

    GVariantBuilder root_props;
    g_variant_builder_init(&root_props, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&root_props, "{sv}", "children-display", g_variant_new_string("submenu"));

    // Build "选择麦克风 >" submenu node (id=6)
    GVariantBuilder mic_props;
    g_variant_builder_init(&mic_props, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&mic_props, "{sv}", "label", g_variant_new_string("选择麦克风"));
    g_variant_builder_add(&mic_props, "{sv}", "enabled", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&mic_props, "{sv}", "visible", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&mic_props, "{sv}", "children-display", g_variant_new_string("submenu"));
    GVariantBuilder mic_children = build_mic_children();
    GVariant* mic_submenu = g_variant_new_variant(g_variant_new("(ia{sv}av)", 6, &mic_props, &mic_children));

    GVariantBuilder children;
    g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
    g_variant_builder_add_value(&children, make_menu_item(1, "打开 Typevoice 主页"));
    g_variant_builder_add_value(&children, make_menu_item(2, "显示历史记录"));
    g_variant_builder_add_value(&children, make_menu_item(3, "开始 / 停止录音"));
    g_variant_builder_add_value(&children, make_menu_item(4, "", true, true));
    g_variant_builder_add_value(&children, make_menu_item(5, "偏好设置..."));
    g_variant_builder_add_value(&children, mic_submenu);
    g_variant_builder_add_value(&children, make_menu_item(7, "", true, true));
    g_variant_builder_add_value(&children, make_menu_item(8, "版本 1.0.0", false));
    g_variant_builder_add_value(&children, make_menu_item(9, "退出 Typevoice"));

    return g_variant_new("(u(ia{sv}av))", revision, 0, &root_props, &children);
}

}  // namespace

// ============================================================================
// HudOverlay — Crisp light frosted bottom-center pill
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
        if (self->window_ && gtk_widget_get_visible(self->window_)) {
            self->target_alpha_ = 0.0;
            self->hiding_ = true;
            if (self->tick_id_ == 0) {
                self->last_tick_ = std::chrono::steady_clock::now();
                self->tick_id_ = g_timeout_add(16, on_tick, self);
            }
        }
        return G_SOURCE_REMOVE;
    }

    self->hiding_ = false;
    self->target_alpha_ = 1.0;

    if (self->window_) {
        bool was_visible = gtk_widget_get_visible(self->window_);
        if (!was_visible) {
            self->alpha_ = 0.0;
            self->reposition();
            gtk_widget_show_all(self->window_);
        }
        gtk_widget_queue_draw(self->drawing_area_);
    }

    if (self->tick_id_ == 0) {
        self->last_tick_ = std::chrono::steady_clock::now();
        self->tick_id_ = g_timeout_add(16, on_tick, self);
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
    }
    if (self->window_ && gtk_widget_get_visible(self->window_)) {
        self->target_alpha_ = 0.0;
        self->hiding_ = true;
        if (self->tick_id_ == 0) {
            self->last_tick_ = std::chrono::steady_clock::now();
            self->tick_id_ = g_timeout_add(16, on_tick, self);
        }
    }
    return G_SOURCE_REMOVE;
}

gboolean HudOverlay::on_tick(gpointer data) {
    auto* self = static_cast<HudOverlay*>(data);
    auto now = std::chrono::steady_clock::now();
    double dt = std::chrono::duration<double>(now - self->last_tick_).count();
    self->last_tick_ = now;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.05) dt = 0.05;

    // Smooth exponential fade-in / fade-out
    double alpha_speed = (self->target_alpha_ > self->alpha_) ? 24.0 : 18.0;
    double alpha_k = 1.0 - std::exp(-dt * alpha_speed);
    self->alpha_ += (self->target_alpha_ - self->alpha_) * alpha_k;

    if (self->hiding_ && self->alpha_ < 0.02) {
        self->alpha_ = 0.0;
        self->hiding_ = false;
        {
            std::lock_guard<std::mutex> lk(self->state_mtx_);
            if (self->state_ == UiState::Done || self->state_ == UiState::Error) {
                self->state_ = UiState::Hidden;
            }
        }
        if (self->window_ && gtk_widget_get_visible(self->window_)) {
            gtk_widget_hide(self->window_);
        }
        self->tick_id_ = 0;
        return G_SOURCE_REMOVE;
    }

    UiState st;
    {
        std::lock_guard<std::mutex> lk(self->state_mtx_);
        st = self->state_;
    }

    if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
        float rms = self->rms_source_ ? self->rms_source_->load() : 0.0f;
        double lvl = std::min(1.0, std::pow(static_cast<double>(rms) * 15.0, 0.72));
        double k = 1.0 - std::exp(-dt * 24.0);
        for (size_t i = 0; i + 1 < self->bars_.size(); ++i) {
            self->bars_[i] += (self->bars_[i + 1] - self->bars_[i]) * k;
        }
        self->bars_.back() += (lvl - self->bars_.back()) * k;
        self->spinner_angle_ += dt * 4.5;
    } else if (st == UiState::Processing) {
        self->spinner_angle_ += dt * 7.5;
    } else if (!self->hiding_ && self->alpha_ > 0.995) {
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
    gtk_window_move(GTK_WINDOW(window_),
                    geom.x + (geom.width - kHudWidth) / 2,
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
    const double scale = 0.92 + 0.08 * a;
    const double cx_all = w * 0.5;
    const double cy_all = h * 0.5;
    cairo_translate(cr, cx_all, cy_all + (1.0 - a) * 6.0);
    cairo_scale(cr, scale, scale);
    cairo_translate(cr, -cx_all, -cy_all);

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
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.99);
    cairo_fill(cr);

    // Ultra-crisp hairline border
    cairo_rounded_rect(cr, px + 0.5, py + 0.5, pw - 1.0, ph - 1.0, r - 0.5);
    cairo_set_source_rgba(cr, 0.07, 0.08, 0.11, 0.11);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    UiState st;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        st = state_;
    }

    if (st == UiState::RecordingPTT || st == UiState::RecordingHandsFree) {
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

// ============================================================================
// MainWindow — Airy Light 3-Column Editorial Layout (940 x 580, ~1.62 Golden Ratio)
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
    if (search_debounce_id_ != 0) {
        g_source_remove(search_debounce_id_);
        search_debounce_id_ = 0;
    }
    cleanup_status_notifier();
    if (window_) {
        gtk_widget_destroy(window_);
        window_ = nullptr;
    }
}

void MainWindow::apply_css() {
    GtkCssProvider* provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, kEditorialLightCss, -1, nullptr);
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
    // Golden ratio ~1.62:1 (940 x 580)
    gtk_window_set_default_size(GTK_WINDOW(window_), 940, 580);
    gtk_widget_set_size_request(window_, 820, 510);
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
    gtk_stack_set_transition_type(GTK_STACK(stack_), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack_), 120);
    gtk_stack_add_named(GTK_STACK(stack_), build_home_page(), "home");
    gtk_stack_add_named(GTK_STACK(stack_), build_history_page(), "history");
    gtk_stack_add_named(GTK_STACK(stack_), build_persona_page(), "persona");
    gtk_stack_add_named(GTK_STACK(stack_), build_settings_page(), "settings");
    gtk_box_pack_start(GTK_BOX(hbox), stack_, TRUE, TRUE, 0);

    select_page("home");
    refresh_home_dynamic();
    refresh_history_list();
    populate_audio_devices_async();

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
    GtkWidget* wrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(wrap), "tv-sidebar-wrap");

    GtkWidget* side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_size_request(side, 192, -1);
    gtk_style_context_add_class(gtk_widget_get_style_context(side), "tv-sidebar");
    gtk_box_pack_start(GTK_BOX(wrap), side, TRUE, TRUE, 0);

    // Brand row: icon + Typevoice + Local pill
    GtkWidget* brand = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_bottom(brand, 16);
    gtk_widget_set_margin_start(brand, 2);
    std::string icon_path = find_icon_path();
    GtkWidget* icon_w = nullptr;
    if (!icon_path.empty()) {
        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(icon_path.c_str(), 24, 24, TRUE, nullptr);
        if (pb) {
            icon_w = gtk_image_new_from_pixbuf(pb);
            g_object_unref(pb);
        }
    }
    if (!icon_w) {
        icon_w = gtk_drawing_area_new();
        gtk_widget_set_size_request(icon_w, 24, 24);
        g_signal_connect(G_OBJECT(icon_w), "draw", G_CALLBACK(on_draw_minimal_brand_icon), nullptr);
    }
    GtkWidget* title = gtk_label_new("Typevoice");
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "tv-brand-title");
    GtkWidget* tag = gtk_label_new("Local");
    gtk_widget_set_valign(tag, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(tag), "tv-brand-tag");

    gtk_box_pack_start(GTK_BOX(brand), icon_w, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brand), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brand), tag, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(side), brand, FALSE, FALSE, 0);

    // Nav items with crisp 15x15 Cairo vector icons
    auto make_nav = [&](const char* label, const char* page_name, int icon_kind) -> GtkWidget* {
        GtkWidget* btn = gtk_button_new();
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
        gtk_widget_set_halign(row, GTK_ALIGN_START);

        GtkWidget* ico = gtk_drawing_area_new();
        gtk_widget_set_size_request(ico, 16, 16);
        gtk_widget_set_valign(ico, GTK_ALIGN_CENTER);
        auto draw_ico = +[](GtkWidget* w, cairo_t* cr, gpointer kind_ptr) -> gboolean {
            int kind = static_cast<int>(reinterpret_cast<intptr_t>(kind_ptr));
            GdkRGBA fg{};
            gtk_style_context_get_color(gtk_widget_get_style_context(w), GTK_STATE_FLAG_NORMAL, &fg);
            cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, fg.alpha);
            cairo_set_line_width(cr, 1.45);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            if (kind == 0) {
                // Home: clean minimal house
                cairo_move_to(cr, 2.2, 7.6);
                cairo_line_to(cr, 8.0, 2.6);
                cairo_line_to(cr, 13.8, 7.6);
                cairo_stroke(cr);
                cairo_move_to(cr, 3.8, 6.8);
                cairo_line_to(cr, 3.8, 13.4);
                cairo_line_to(cr, 12.2, 13.4);
                cairo_line_to(cr, 12.2, 6.8);
                cairo_stroke(cr);
                cairo_move_to(cr, 6.6, 13.4);
                cairo_line_to(cr, 6.6, 9.8);
                cairo_line_to(cr, 9.4, 9.8);
                cairo_line_to(cr, 9.4, 13.4);
                cairo_stroke(cr);
            } else if (kind == 1) {
                // History: counter-clockwise clock
                cairo_arc(cr, 8.2, 8.2, 5.4, -kPi * 0.72, kPi * 1.12);
                cairo_stroke(cr);
                cairo_move_to(cr, 3.2, 3.8);
                cairo_line_to(cr, 3.0, 6.6);
                cairo_line_to(cr, 5.8, 6.4);
                cairo_stroke(cr);
                cairo_move_to(cr, 8.2, 5.2);
                cairo_line_to(cr, 8.2, 8.4);
                cairo_line_to(cr, 10.6, 9.8);
                cairo_stroke(cr);
            } else if (kind == 2) {
                // Dictionary: clean book
                cairo_rounded_rect(cr, 3.2, 2.4, 9.6, 11.4, 1.8);
                cairo_stroke(cr);
                cairo_move_to(cr, 5.6, 5.6);
                cairo_line_to(cr, 10.4, 5.6);
                cairo_move_to(cr, 5.6, 8.4);
                cairo_line_to(cr, 9.2, 8.4);
                cairo_stroke(cr);
            } else {
                // Settings: minimal 2 horizontal sliders
                cairo_move_to(cr, 2.5, 5.4);
                cairo_line_to(cr, 13.5, 5.4);
                cairo_move_to(cr, 2.5, 10.6);
                cairo_line_to(cr, 13.5, 10.6);
                cairo_stroke(cr);
                cairo_arc(cr, 6.2, 5.4, 1.9, 0, 2 * kPi);
                cairo_set_source_rgba(cr, 0.969, 0.969, 0.973, 1.0);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, fg.alpha);
                cairo_stroke(cr);
                cairo_arc(cr, 10.2, 10.6, 1.9, 0, 2 * kPi);
                cairo_set_source_rgba(cr, 0.969, 0.969, 0.973, 1.0);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, fg.alpha);
                cairo_stroke(cr);
            }
            return FALSE;
        };
        g_signal_connect(G_OBJECT(ico), "draw", G_CALLBACK(draw_ico),
                         reinterpret_cast<gpointer>(static_cast<intptr_t>(icon_kind)));

        GtkWidget* lbl = gtk_label_new(label);
        gtk_box_pack_start(GTK_BOX(row), ico, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), lbl, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(btn), row);
        gtk_style_context_add_class(gtk_widget_get_style_context(btn), "tv-nav-btn");
        auto* ctx = new std::pair<MainWindow*, std::string>(this, page_name);
        auto cb = +[](GtkButton*, gpointer d) {
            auto* p = static_cast<std::pair<MainWindow*, std::string>*>(d);
            p->first->select_page(p->second.c_str());
        };
        auto free_cb = [](gpointer d, GClosure*) {
            delete static_cast<std::pair<MainWindow*, std::string>*>(d);
        };
        g_signal_connect_data(G_OBJECT(btn), "clicked", G_CALLBACK(cb), ctx, free_cb, static_cast<GConnectFlags>(0));
        return btn;
    };

    nav_home_btn_ = make_nav("首页", "home", 0);
    nav_history_btn_ = make_nav("历史记录", "history", 1);
    nav_persona_btn_ = make_nav("词典", "persona", 2);
    nav_settings_btn_ = make_nav("偏好设置", "settings", 3);

    gtk_box_pack_start(GTK_BOX(side), nav_home_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(side), nav_history_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(side), nav_persona_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(side), nav_settings_btn_, FALSE, FALSE, 0);

    // Spacer
    gtk_box_pack_start(GTK_BOX(side), gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), TRUE, TRUE, 0);

    // Bottom status & record card
    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "tv-sidebar-card");

    GtkWidget* status_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    engine_dot_ = gtk_label_new("●");
    gtk_style_context_add_class(gtk_widget_get_style_context(engine_dot_), "tv-dot-warn");
    engine_label_ = gtk_label_new("连接中...");
    gtk_style_context_add_class(gtk_widget_get_style_context(engine_label_), "tv-status-title");
    gtk_box_pack_start(GTK_BOX(status_row), engine_dot_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status_row), engine_label_, FALSE, FALSE, 0);

    GtkWidget* sub = gtk_label_new("Qwen3-ASR · 本地运行");
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "tv-status-sub");

    sidebar_record_btn_ = gtk_button_new_with_label("开始录音");
    gtk_widget_set_margin_top(sidebar_record_btn_, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(sidebar_record_btn_), "tv-btn-blue");
    g_signal_connect(G_OBJECT(sidebar_record_btn_), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        if (self->on_toggle_record_) self->on_toggle_record_();
    }), this);

    gtk_box_pack_start(GTK_BOX(card), status_row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), sidebar_record_btn_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(side), card, FALSE, FALSE, 0);

    return wrap;
}

GtkWidget* MainWindow::build_home_page() {
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), FALSE);

    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(page), 22);
    gtk_widget_set_hexpand(page, TRUE);
    gtk_widget_set_halign(page, GTK_ALIGN_FILL);
    gtk_container_add(GTK_CONTAINER(scroll), page);

    // Top header row: consistent page title + version
    GtkWidget* hdr_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_hexpand(hdr_row, TRUE);
    GtkWidget* headline = gtk_label_new("概览");
    gtk_widget_set_halign(headline, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(headline), "tv-page-title");
    GtkWidget* ver = gtk_label_new("v1.0.0");
    gtk_widget_set_halign(ver, GTK_ALIGN_END);
    gtk_widget_set_valign(ver, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(ver, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(ver), "tv-version-footer");
    gtk_box_pack_start(GTK_BOX(hdr_row), headline, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(hdr_row), ver, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), hdr_row, FALSE, FALSE, 0);

    // 2-column top section: Shortcut Keycaps Card (left) + Stats & Mic Cards (right)
    GtkWidget* cols = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_set_hexpand(cols, TRUE);
    gtk_widget_set_halign(cols, GTK_ALIGN_FILL);
    gtk_box_pack_start(GTK_BOX(page), cols, FALSE, FALSE, 0);

    // --- Left: Shortcut Keycaps Card ---
    GtkWidget* sc_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(sc_card, TRUE);
    gtk_widget_set_halign(sc_card, GTK_ALIGN_FILL);
    gtk_style_context_add_class(gtk_widget_get_style_context(sc_card), "tv-card-white");

    // Row 1: Dictate
    GtkWidget* r1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(r1), "tv-shortcut-row");
    GtkWidget* r1_l = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget* r1_t = gtk_label_new("语音输入");
    gtk_widget_set_halign(r1_t, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(r1_t), "tv-shortcut-title");
    home_mode_desc_ = gtk_label_new("按一下开始，再按一下结束");
    gtk_widget_set_halign(home_mode_desc_, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(home_mode_desc_), "tv-shortcut-desc");
    gtk_box_pack_start(GTK_BOX(r1_l), r1_t, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(r1_l), home_mode_desc_, FALSE, FALSE, 0);
    home_hotkey_cap_ = gtk_label_new("Right Alt");
    gtk_widget_set_valign(home_hotkey_cap_, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(home_hotkey_cap_), "tv-keycap-accent");
    gtk_box_pack_start(GTK_BOX(r1), r1_l, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(r1), home_hotkey_cap_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sc_card), r1, FALSE, FALSE, 0);

    // Row 2: Cancel
    GtkWidget* r2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(r2), "tv-shortcut-row");
    GtkWidget* r2_l = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget* r2_t = gtk_label_new("取消录音");
    gtk_widget_set_halign(r2_t, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(r2_t), "tv-shortcut-title");
    GtkWidget* r2_d = gtk_label_new("中断当前录音，不写入内容");
    gtk_widget_set_halign(r2_d, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(r2_d), "tv-shortcut-desc");
    gtk_box_pack_start(GTK_BOX(r2_l), r2_t, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(r2_l), r2_d, FALSE, FALSE, 0);
    GtkWidget* cap_esc = gtk_label_new("Esc");
    gtk_widget_set_valign(cap_esc, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(cap_esc), "tv-keycap");
    gtk_box_pack_start(GTK_BOX(r2), r2_l, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(r2), cap_esc, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sc_card), r2, FALSE, FALSE, 0);

    // Row 3: Auto Paste
    GtkWidget* r3 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(r3), "tv-shortcut-row-last");
    GtkWidget* r3_l = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget* r3_t = gtk_label_new("自动粘贴");
    gtk_widget_set_halign(r3_t, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(r3_t), "tv-shortcut-title");
    GtkWidget* r3_d = gtk_label_new("区分终端与普通窗口，粘贴后恢复剪贴板");
    gtk_widget_set_halign(r3_d, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(r3_d), "tv-shortcut-desc");
    gtk_box_pack_start(GTK_BOX(r3_l), r3_t, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(r3_l), r3_d, FALSE, FALSE, 0);
    GtkWidget* cap_auto = gtk_label_new("Ctrl + V");
    gtk_widget_set_valign(cap_auto, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(cap_auto), "tv-keycap");
    gtk_box_pack_start(GTK_BOX(r3), r3_l, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(r3), cap_auto, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sc_card), r3, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(cols), sc_card, TRUE, TRUE, 0);

    // --- Right Rail (Stats Card + Active Mic Card) ---
    GtkWidget* right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_size_request(right, 204, -1);
    gtk_box_pack_end(GTK_BOX(cols), right, FALSE, FALSE, 0);

    // Stats card
    GtkWidget* stats_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(stats_card), "tv-right-card");

    auto add_stat_row = [&](const char* lbl, GtkWidget*& val_out, const char* init_val) {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* l = gtk_label_new(lbl);
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(l), "tv-stat-lbl");
        val_out = gtk_label_new(init_val);
        gtk_widget_set_halign(val_out, GTK_ALIGN_END);
        gtk_style_context_add_class(gtk_widget_get_style_context(val_out), "tv-stat-val");
        gtk_box_pack_start(GTK_BOX(row), l, TRUE, TRUE, 0);
        gtk_box_pack_end(GTK_BOX(row), val_out, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(stats_card), row, FALSE, FALSE, 0);
    };

    add_stat_row("累计字数", stat_chars_lbl_, "0 字");
    add_stat_row("听写次数", stat_sessions_lbl_, "0 次");
    add_stat_row("平均延迟", stat_latency_lbl_, "-- ms");

    gtk_box_pack_start(GTK_BOX(right), stats_card, FALSE, FALSE, 0);

    // Active microphone quick card
    GtkWidget* mic_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(mic_card), "tv-right-card");
    GtkWidget* mic_hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* mic_t = gtk_label_new("麦克风");
    gtk_widget_set_halign(mic_t, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(mic_t), "tv-shortcut-title");

    GtkWidget* switch_mic_btn = gtk_button_new_with_label("更改");
    gtk_style_context_add_class(gtk_widget_get_style_context(switch_mic_btn), "tv-link-btn");
    g_signal_connect(G_OBJECT(switch_mic_btn), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        static_cast<MainWindow*>(d)->select_page("settings");
    }), this);
    gtk_box_pack_start(GTK_BOX(mic_hdr), mic_t, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(mic_hdr), switch_mic_btn, FALSE, FALSE, 0);

    home_mic_lbl_ = gtk_label_new("系统默认");
    gtk_widget_set_halign(home_mic_lbl_, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(home_mic_lbl_), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(home_mic_lbl_), 22);
    gtk_style_context_add_class(gtk_widget_get_style_context(home_mic_lbl_), "tv-shortcut-desc");

    gtk_box_pack_start(GTK_BOX(mic_card), mic_hdr, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(mic_card), home_mic_lbl_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), mic_card, TRUE, TRUE, 0);

    // Recent dictations section
    GtkWidget* rec_hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_hexpand(rec_hdr, TRUE);
    gtk_widget_set_margin_top(rec_hdr, 4);
    GtkWidget* rec_title = gtk_label_new("最近记录");
    gtk_widget_set_halign(rec_title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(rec_title), "tv-section-heading");
    GtkWidget* all_btn = gtk_button_new_with_label("查看全部");
    gtk_style_context_add_class(gtk_widget_get_style_context(all_btn), "tv-link-btn");
    g_signal_connect(G_OBJECT(all_btn), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        static_cast<MainWindow*>(d)->select_page("history");
    }), this);
    gtk_box_pack_start(GTK_BOX(rec_hdr), rec_title, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(rec_hdr), all_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), rec_hdr, FALSE, FALSE, 0);

    home_recent_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand(home_recent_box_, TRUE);
    gtk_widget_set_halign(home_recent_box_, GTK_ALIGN_FILL);
    gtk_box_pack_start(GTK_BOX(page), home_recent_box_, FALSE, FALSE, 0);

    return scroll;
}

GtkWidget* MainWindow::build_history_page() {
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(page), 22);
    gtk_widget_set_hexpand(page, TRUE);
    gtk_widget_set_halign(page, GTK_ALIGN_FILL);

    // Single compact top header row: title + inline search + actions
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_hexpand(bar, TRUE);

    GtkWidget* title = gtk_label_new("历史记录");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_valign(title, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_end(title, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "tv-page-title");

    search_entry_ = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(search_entry_), "搜索...");
    gtk_widget_set_hexpand(search_entry_, TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(search_entry_), "tv-search");
    g_signal_connect(G_OBJECT(search_entry_), "search-changed", G_CALLBACK(+[](GtkSearchEntry* e, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        self->search_query_ = gtk_entry_get_text(GTK_ENTRY(e));
        if (self->search_debounce_id_ != 0) {
            g_source_remove(self->search_debounce_id_);
            self->search_debounce_id_ = 0;
        }
        self->search_debounce_id_ = g_timeout_add(120, +[](gpointer ptr) -> gboolean {
            auto* win = static_cast<MainWindow*>(ptr);
            win->search_debounce_id_ = 0;
            if (win->alive_.load()) win->refresh_history_list();
            return G_SOURCE_REMOVE;
        }, self);
    }), this);

    history_record_btn_ = gtk_button_new_with_label("开始录音");
    gtk_style_context_add_class(gtk_widget_get_style_context(history_record_btn_), "tv-btn-blue");
    g_signal_connect(G_OBJECT(history_record_btn_), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        if (self->on_toggle_record_) self->on_toggle_record_();
    }), this);

    export_btn_ = gtk_button_new_with_label("导出");
    gtk_style_context_add_class(gtk_widget_get_style_context(export_btn_), "tv-btn-secondary");
    g_signal_connect(G_OBJECT(export_btn_), "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        GtkWidget* dialog = gtk_file_chooser_dialog_new(
            "导出听写记录",
            GTK_WINDOW(self->window_),
            GTK_FILE_CHOOSER_ACTION_SAVE,
            "取消", GTK_RESPONSE_CANCEL,
            "保存", GTK_RESPONSE_ACCEPT,
            nullptr);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
        const char* project_dir = "/home/verser/Python/Qwen3-ASR";
        if (access(project_dir, W_OK) == 0) {
            gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), project_dir);
        } else {
            const char* home = std::getenv("HOME");
            if (home) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), home);
        }
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), "Typevoice_history.md");

        GtkFileFilter* md_filter = gtk_file_filter_new();
        gtk_file_filter_set_name(md_filter, "Markdown / Text (*.md, *.txt)");
        gtk_file_filter_add_pattern(md_filter, "*.md");
        gtk_file_filter_add_pattern(md_filter, "*.txt");
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), md_filter);

        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
            char* filename = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
            if (filename) {
                if (export_history_markdown(self->history_, filename)) {
                    gtk_button_set_label(btn, "已导出");
                    g_timeout_add(1800, [](gpointer b) -> gboolean {
                        if (GTK_IS_BUTTON(b)) gtk_button_set_label(GTK_BUTTON(b), "导出");
                        return G_SOURCE_REMOVE;
                    }, btn);
                }
                g_free(filename);
            }
        }
        gtk_widget_destroy(dialog);
    }), this);

    GtkWidget* clear_btn = gtk_button_new_with_label("清空");
    gtk_style_context_add_class(gtk_widget_get_style_context(clear_btn), "tv-btn-secondary");
    g_signal_connect(G_OBJECT(clear_btn), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        self->history_.clear();
        save_history_file(self->history_);
        self->refresh_history_list();
        self->refresh_home_dynamic();
    }), this);

    gtk_box_pack_start(GTK_BOX(bar), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), search_entry_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bar), history_record_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), export_btn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), clear_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), bar, FALSE, FALSE, 0);

    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_widget_set_hexpand(scroll, TRUE);
    gtk_widget_set_vexpand(scroll, TRUE);
    history_list_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand(history_list_box_, TRUE);
    gtk_widget_set_halign(history_list_box_, GTK_ALIGN_FILL);
    gtk_container_add(GTK_CONTAINER(scroll), history_list_box_);
    gtk_box_pack_start(GTK_BOX(page), scroll, TRUE, TRUE, 0);

    return page;
}

GtkWidget* MainWindow::build_settings_page() {
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), FALSE);

    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(page), 22);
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
            self->cfg_->sound_cue = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->sound_cue_check_));
            save_config_file(*self->cfg_);
        }
        self->refresh_home_dynamic();
        if (hk_changed && self->on_hotkey_changed_) self->on_hotkey_changed_();
    });

    // 1. Audio input device
    GtkWidget* dev_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    device_combo_ = gtk_combo_box_text_new();
    gtk_widget_set_size_request(device_combo_, 210, -1);
    GList* cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(device_combo_));
    if (cells && GTK_IS_CELL_RENDERER_TEXT(cells->data)) {
        g_object_set(cells->data, "ellipsize", PANGO_ELLIPSIZE_END, "max-width-chars", 22, nullptr);
    }
    g_list_free(cells);
    g_signal_connect(G_OBJECT(device_combo_), "changed", on_changed, this);
    GtkWidget* refresh_btn = gtk_button_new_with_label("刷新");
    gtk_style_context_add_class(gtk_widget_get_style_context(refresh_btn), "tv-btn-secondary");
    g_signal_connect(G_OBJECT(refresh_btn), "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        self->populate_audio_devices_async();
    }), this);
    gtk_box_pack_start(GTK_BOX(dev_box), device_combo_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(dev_box), refresh_btn, FALSE, FALSE, 0);
    add_row("麦克风", "PulseAudio / ALSA 输入设备", dev_box);

    // 2. Hotkey
    hotkey_combo_ = gtk_combo_box_text_new();
    gtk_widget_set_size_request(hotkey_combo_, 190, -1);
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "ralt", "Right Alt");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "rctrl", "Right Ctrl");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "f9", "F9");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "f8", "F8");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hotkey_combo_), "super_r", "Right Super");
    g_signal_connect(G_OBJECT(hotkey_combo_), "changed", on_changed, this);
    add_row("快捷键", "全局触发语音输入", hotkey_combo_);

    // 3. Mode
    mode_combo_ = gtk_combo_box_text_new();
    gtk_widget_set_size_request(mode_combo_, 190, -1);
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode_combo_), "toggle", "单按切换");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mode_combo_), "ptt", "按住说话");
    g_signal_connect(G_OBJECT(mode_combo_), "changed", on_changed, this);
    add_row("触发方式", "按一下切换，或按住说话松开结束", mode_combo_);

    // 4. Language
    lang_combo_ = gtk_combo_box_text_new();
    gtk_widget_set_size_request(lang_combo_, 190, -1);
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "auto", "自动识别");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Chinese", "中文");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "English", "English");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Cantonese", "粤语");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Japanese", "日本語");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang_combo_), "Korean", "한국어");
    g_signal_connect(G_OBJECT(lang_combo_), "changed", on_changed, this);
    add_row("语言", "默认自动检测中英混说与常见方言", lang_combo_);

    // 5. Toggles
    paste_check_ = gtk_check_button_new_with_label("开启");
    gtk_style_context_add_class(gtk_widget_get_style_context(paste_check_), "tv-check");
    g_signal_connect(G_OBJECT(paste_check_), "toggled", on_changed, this);
    add_row("自动粘贴", "识别后直接输入到光标处", paste_check_);

    restore_clip_check_ = gtk_check_button_new_with_label("开启");
    gtk_style_context_add_class(gtk_widget_get_style_context(restore_clip_check_), "tv-check");
    g_signal_connect(G_OBJECT(restore_clip_check_), "toggled", on_changed, this);
    add_row("还原剪贴板", "粘贴后恢复原有剪贴板内容", restore_clip_check_);

    polish_check_ = gtk_check_button_new_with_label("开启");
    gtk_style_context_add_class(gtk_widget_get_style_context(polish_check_), "tv-check");
    g_signal_connect(G_OBJECT(polish_check_), "toggled", on_changed, this);
    add_row("口语整理", "去除口癖与重复，需服务端开启润色", polish_check_);

    sound_cue_check_ = gtk_check_button_new_with_label("开启");
    gtk_style_context_add_class(gtk_widget_get_style_context(sound_cue_check_), "tv-check");
    g_signal_connect(G_OBJECT(sound_cue_check_), "toggled", on_changed, this);
    add_row("提示音", "录音开始与结束时播放提示音", sound_cue_check_, true);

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
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sound_cue_check_), cfg_->sound_cue);
    }
    updating_settings_ui_ = false;

    return scroll;
}

namespace {

std::vector<std::string> parse_dict_tokens(const std::string& raw) {
    std::vector<std::string> tokens;
    std::string cur;
    for (size_t i = 0; i < raw.size(); ) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        bool is_sep = (c == ',' || c == ';' || c == '\n' || c == '\r');
        size_t step = 1;
        if (i + 2 < raw.size() &&
            ((static_cast<unsigned char>(raw[i]) == 0xEF &&
              static_cast<unsigned char>(raw[i + 1]) == 0xBC &&
              static_cast<unsigned char>(raw[i + 2]) == 0x8C) ||
             (static_cast<unsigned char>(raw[i]) == 0xE3 &&
              static_cast<unsigned char>(raw[i + 1]) == 0x80 &&
              static_cast<unsigned char>(raw[i + 2]) == 0x81))) {
            is_sep = true;
            step = 3;
        }
        if (is_sep) {
            size_t a = cur.find_first_not_of(" \t\r\n");
            size_t b = cur.find_last_not_of(" \t\r\n");
            if (a != std::string::npos) tokens.push_back(cur.substr(a, b - a + 1));
            cur.clear();
        } else {
            cur.push_back(raw[i]);
        }
        i += step;
    }
    size_t a = cur.find_first_not_of(" \t\r\n");
    size_t b = cur.find_last_not_of(" \t\r\n");
    if (a != std::string::npos) tokens.push_back(cur.substr(a, b - a + 1));
    return tokens;
}

std::string format_dict_display(const std::string& item) {
    size_t pos = item.find("=>");
    if (pos == std::string::npos) return item;
    std::string lhs = item.substr(0, pos);
    std::string rhs = item.substr(pos + 2);
    auto trim = [](std::string s) {
        size_t a = s.find_first_not_of(" \t\r\n");
        size_t b = s.find_last_not_of(" \t\r\n");
        return (a == std::string::npos) ? std::string() : s.substr(a, b - a + 1);
    };
    return trim(lhs) + " → " + trim(rhs);
}

}  // namespace

GtkWidget* MainWindow::build_persona_page() {
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_widget_set_hexpand(scroll, TRUE);
    gtk_widget_set_vexpand(scroll, TRUE);

    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(page), 22);
    gtk_widget_set_hexpand(page, TRUE);
    gtk_container_add(GTK_CONTAINER(scroll), page);

    // Clean consumer header
    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* hdr_left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget* title = gtk_label_new("词典");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "tv-page-title");
    GtkWidget* subtitle = gtk_label_new("添加常用专有名词、人名或术语，说话时自动精准识别。");
    gtk_widget_set_halign(subtitle, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(subtitle), "tv-setting-desc");
    gtk_box_pack_start(GTK_BOX(hdr_left), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hdr_left), subtitle, FALSE, FALSE, 0);

    persona_status_label_ = gtk_label_new("");
    gtk_widget_set_valign(persona_status_label_, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(persona_status_label_), "tv-setting-desc");

    gtk_box_pack_start(GTK_BOX(hdr), hdr_left, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(hdr), persona_status_label_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), hdr, FALSE, FALSE, 0);

    // Card 1: My Dictionary (add word + removable pills)
    GtkWidget* dict_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(dict_card), "tv-settings-group");
    gtk_box_pack_start(GTK_BOX(page), dict_card, FALSE, FALSE, 0);

    GtkWidget* add_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(add_row), "tv-setting-row");

    dict_word_entry_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(dict_word_entry_), "添加常用词，如 GitHub、Typevoice");
    gtk_widget_set_hexpand(dict_word_entry_, TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(dict_word_entry_), "tv-search");

    dict_alias_entry_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(dict_alias_entry_), "常听错成（选填）");
    gtk_widget_set_size_request(dict_alias_entry_, 165, -1);
    gtk_style_context_add_class(gtk_widget_get_style_context(dict_alias_entry_), "tv-search");

    GtkWidget* add_btn = gtk_button_new_with_label("添加");
    gtk_style_context_add_class(gtk_widget_get_style_context(add_btn), "tv-btn-blue");

    gtk_box_pack_start(GTK_BOX(add_row), dict_word_entry_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(add_row), dict_alias_entry_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(add_row), add_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(dict_card), add_row, FALSE, FALSE, 0);

    GtkWidget* list_row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(list_row), "tv-setting-row-last");
    dict_user_flow_ = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(dict_user_flow_), GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(dict_user_flow_), FALSE);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(dict_user_flow_), 6);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(dict_user_flow_), 6);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(dict_user_flow_), 12);
    gtk_widget_set_halign(dict_user_flow_, GTK_ALIGN_FILL);
    gtk_widget_set_hexpand(dict_user_flow_, TRUE);
    gtk_box_pack_start(GTK_BOX(list_row), dict_user_flow_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(dict_card), list_row, FALSE, FALSE, 0);

    auto do_add_word = +[](GtkWidget*, gpointer d) {
        auto* self = static_cast<MainWindow*>(d);
        std::string word = gtk_entry_get_text(GTK_ENTRY(self->dict_word_entry_));
        std::string alias = gtk_entry_get_text(GTK_ENTRY(self->dict_alias_entry_));
        auto trim = [](std::string s) {
            size_t a = s.find_first_not_of(" \t\r\n");
            size_t b = s.find_last_not_of(" \t\r\n");
            return (a == std::string::npos) ? std::string() : s.substr(a, b - a + 1);
        };
        word = trim(word);
        alias = trim(alias);
        if (word.empty()) return;

        std::string entry = alias.empty() ? word : (alias + "=>" + word);
        auto words = parse_dict_tokens(self->persona_cache_.keywords);
        bool exists = false;
        for (const auto& w : words) {
            if (w == entry) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            words.push_back(entry);
            self->save_dictionary_words(words);
        }
        gtk_entry_set_text(GTK_ENTRY(self->dict_word_entry_), "");
        gtk_entry_set_text(GTK_ENTRY(self->dict_alias_entry_), "");
    };
    g_signal_connect(G_OBJECT(add_btn), "clicked", G_CALLBACK(do_add_word), this);
    g_signal_connect(G_OBJECT(dict_word_entry_), "activate", G_CALLBACK(do_add_word), this);
    g_signal_connect(G_OBJECT(dict_alias_entry_), "activate", G_CALLBACK(do_add_word), this);

    // Card 2: Frequently used words (auto-remembered quietly)
    GtkWidget* freq_hdr = gtk_label_new("常用词");
    gtk_widget_set_halign(freq_hdr, GTK_ALIGN_START);
    gtk_widget_set_margin_top(freq_hdr, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(freq_hdr), "tv-section-heading");
    gtk_box_pack_start(GTK_BOX(page), freq_hdr, FALSE, FALSE, 0);

    GtkWidget* freq_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(freq_card), "tv-settings-group");
    gtk_box_pack_start(GTK_BOX(page), freq_card, FALSE, FALSE, 0);

    GtkWidget* auto_kw_row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(auto_kw_row), "tv-setting-row-last");
    auto_kw_label_ = gtk_label_new("平时说话时会自动记住你的常用词");
    gtk_widget_set_halign(auto_kw_label_, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(auto_kw_label_), "tv-setting-desc");
    gtk_box_pack_start(GTK_BOX(auto_kw_row), auto_kw_label_, FALSE, FALSE, 0);

    auto_kw_flow_ = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(auto_kw_flow_), GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(auto_kw_flow_), FALSE);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(auto_kw_flow_), 6);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(auto_kw_flow_), 6);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(auto_kw_flow_), 16);
    gtk_widget_set_halign(auto_kw_flow_, GTK_ALIGN_FILL);
    gtk_widget_set_hexpand(auto_kw_flow_, TRUE);
    gtk_box_pack_start(GTK_BOX(auto_kw_row), auto_kw_flow_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(freq_card), auto_kw_row, FALSE, FALSE, 0);

    load_persona_async();
    return scroll;
}

void MainWindow::save_dictionary_words(const std::vector<std::string>& words) {
    std::string joined;
    for (size_t i = 0; i < words.size(); ++i) {
        if (i > 0) joined += ", ";
        joined += words[i];
    }
    PersonaState in = persona_cache_;
    in.keywords = joined;
    persona_cache_.keywords = joined;

    std::string url;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        url = cfg_->server_url;
    }
    if (persona_status_label_) gtk_label_set_text(GTK_LABEL(persona_status_label_), "保存中...");
    std::thread([this, url, in]() {
        PersonaState out;
        bool ok = update_persona(url, in, out);
        struct CbData { MainWindow* win; PersonaState st; bool ok; };
        auto* cb = new CbData{this, std::move(out), ok};
        g_idle_add(+[](gpointer ptr) -> gboolean {
            std::unique_ptr<CbData> c(static_cast<CbData*>(ptr));
            if (!c->win->alive_.load()) return G_SOURCE_REMOVE;
            if (c->ok) {
                c->win->apply_persona_ui(c->st);
                if (c->win->persona_status_label_) {
                    gtk_label_set_text(GTK_LABEL(c->win->persona_status_label_), "已更新");
                }
            } else if (c->win->persona_status_label_) {
                gtk_label_set_text(GTK_LABEL(c->win->persona_status_label_), "服务未连接");
            }
            return G_SOURCE_REMOVE;
        }, cb);
    }).detach();
}

void MainWindow::apply_persona_ui(const PersonaState& st) {
    persona_cache_ = st;

    if (dict_user_flow_) {
        GList* children = gtk_container_get_children(GTK_CONTAINER(dict_user_flow_));
        for (GList* it = children; it != nullptr; it = it->next) {
            gtk_widget_destroy(GTK_WIDGET(it->data));
        }
        g_list_free(children);

        auto words = parse_dict_tokens(st.keywords);
        if (words.empty()) {
            GtkWidget* empty = gtk_label_new("还没有添加词汇，在上方输入即可添加");
            gtk_widget_set_halign(empty, GTK_ALIGN_START);
            gtk_style_context_add_class(gtk_widget_get_style_context(empty), "tv-empty-label");
            gtk_container_add(GTK_CONTAINER(dict_user_flow_), empty);
        } else {
            for (const auto& raw_w : words) {
                GtkWidget* chip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
                gtk_style_context_add_class(gtk_widget_get_style_context(chip), "tv-dict-chip");

                std::string disp = format_dict_display(raw_w);
                GtkWidget* lbl = gtk_label_new(disp.c_str());
                GtkWidget* del = gtk_button_new_with_label("×");
                gtk_style_context_add_class(gtk_widget_get_style_context(del), "tv-dict-chip-del");

                auto* ctx = new std::pair<MainWindow*, std::string>(this, raw_w);
                auto on_del = +[](GtkButton*, gpointer d) {
                    auto* p = static_cast<std::pair<MainWindow*, std::string>*>(d);
                    auto cur = parse_dict_tokens(p->first->persona_cache_.keywords);
                    cur.erase(std::remove(cur.begin(), cur.end(), p->second), cur.end());
                    p->first->save_dictionary_words(cur);
                };
                auto free_del = [](gpointer d, GClosure*) {
                    delete static_cast<std::pair<MainWindow*, std::string>*>(d);
                };
                g_signal_connect_data(G_OBJECT(del), "clicked", G_CALLBACK(on_del), ctx, free_del,
                                      static_cast<GConnectFlags>(0));

                gtk_box_pack_start(GTK_BOX(chip), lbl, FALSE, FALSE, 0);
                gtk_box_pack_start(GTK_BOX(chip), del, FALSE, FALSE, 0);
                gtk_container_add(GTK_CONTAINER(dict_user_flow_), chip);
            }
        }
        gtk_widget_show_all(dict_user_flow_);
    }

    if (auto_kw_flow_) {
        GList* children = gtk_container_get_children(GTK_CONTAINER(auto_kw_flow_));
        for (GList* it = children; it != nullptr; it = it->next) {
            gtk_widget_destroy(GTK_WIDGET(it->data));
        }
        g_list_free(children);

        auto tokens = parse_dict_tokens(st.auto_keywords);
        if (tokens.empty()) {
            GtkWidget* empty = gtk_label_new("平时多说几句，会自动记住你的常用词");
            gtk_widget_set_halign(empty, GTK_ALIGN_START);
            gtk_style_context_add_class(gtk_widget_get_style_context(empty), "tv-empty-label");
            gtk_container_add(GTK_CONTAINER(auto_kw_flow_), empty);
        } else {
            for (const auto& kw : tokens) {
                GtkWidget* chip = gtk_label_new(kw.c_str());
                gtk_style_context_add_class(gtk_widget_get_style_context(chip), "tv-kw-chip");
                gtk_container_add(GTK_CONTAINER(auto_kw_flow_), chip);
            }
        }
        gtk_widget_show_all(auto_kw_flow_);
    }
}

void MainWindow::load_persona_async() {
    std::string url;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        url = cfg_->server_url;
    }
    std::thread([this, url]() {
        PersonaState st;
        if (!fetch_persona(url, st)) return;
        struct CbData { MainWindow* win; PersonaState st; };
        auto* cb = new CbData{this, std::move(st)};
        g_idle_add(+[](gpointer ptr) -> gboolean {
            auto* c = static_cast<CbData*>(ptr);
            c->win->apply_persona_ui(c->st);
            delete c;
            return G_SOURCE_REMOVE;
        }, cb);
    }).detach();
}

void MainWindow::select_page(const char* page_name) {
    gtk_stack_set_visible_child_name(GTK_STACK(stack_), page_name);
    if (std::strcmp(page_name, "persona") == 0) {
        load_persona_async();
    }
    auto set_active = [](GtkWidget* btn, bool on) {
        GtkStyleContext* sc = gtk_widget_get_style_context(btn);
        if (on) gtk_style_context_add_class(sc, "active");
        else gtk_style_context_remove_class(sc, "active");
    };
    set_active(nav_home_btn_, std::strcmp(page_name, "home") == 0);
    set_active(nav_history_btn_, std::strcmp(page_name, "history") == 0);
    set_active(nav_persona_btn_, std::strcmp(page_name, "persona") == 0);
    set_active(nav_settings_btn_, std::strcmp(page_name, "settings") == 0);
}

void MainWindow::populate_audio_devices_async() {
    if (devices_refresh_in_flight_.exchange(true)) return;
    std::thread([this]() {
        auto devs = list_audio_devices();
        devices_refresh_in_flight_.store(false);
        if (!alive_.load()) return;
        struct CbData { MainWindow* win; std::vector<AudioDeviceInfo> devs; };
        auto* cb = new CbData{this, std::move(devs)};
        g_idle_add(+[](gpointer ptr) -> gboolean {
            std::unique_ptr<CbData> c(static_cast<CbData*>(ptr));
            if (c->win->alive_.load()) c->win->apply_audio_devices(std::move(c->devs));
            return G_SOURCE_REMOVE;
        }, cb);
    }).detach();
}

void MainWindow::apply_audio_devices(std::vector<AudioDeviceInfo> devs) {
    bool changed = (devs.size() != devices_.size());
    if (!changed) {
        for (size_t i = 0; i < devs.size(); ++i) {
            if (devs[i].backend != devices_[i].backend ||
                devs[i].id != devices_[i].id ||
                devs[i].label != devices_[i].label) {
                changed = true;
                break;
            }
        }
    }
    devices_ = std::move(devs);

    updating_settings_ui_ = true;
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
    refresh_home_dynamic();

    if (changed && dbus_conn_) {
        ++menu_revision_;
        g_dbus_connection_emit_signal(
            dbus_conn_, nullptr, "/MenuBar",
            "com.canonical.dbusmenu", "LayoutUpdated",
            g_variant_new("(ui)", menu_revision_, 0), nullptr);
    }
}

void MainWindow::sync_device_combo_selection() {
    if (!device_combo_ || devices_.empty()) return;
    std::string cur_backend, cur_dev;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        cur_backend = cfg_->backend;
        cur_dev = cfg_->device;
    }
    updating_settings_ui_ = true;
    for (size_t i = 0; i < devices_.size(); ++i) {
        if (devices_[i].backend == cur_backend && devices_[i].id == cur_dev) {
            gtk_combo_box_set_active(GTK_COMBO_BOX(device_combo_), static_cast<int>(i));
            break;
        }
    }
    updating_settings_ui_ = false;
}

void MainWindow::refresh_home_dynamic() {
    Config snap;
    {
        std::lock_guard<std::mutex> lk(*cfg_mtx_);
        snap = *cfg_;
    }

    gtk_label_set_text(GTK_LABEL(home_hotkey_cap_), hotkey_display_name(snap.hotkey).c_str());
    gtk_label_set_text(GTK_LABEL(home_mode_desc_),
                       snap.mode == "toggle"
                           ? "按一下开始，再按一下结束"
                           : "按住说话，松开自动输入");

    UsageStats st = compute_stats(history_);
    gtk_label_set_text(GTK_LABEL(stat_chars_lbl_), format_chars_compact(st.total_chars).c_str());
    std::string sess = std::to_string(st.total_sessions) + " 次";
    gtk_label_set_text(GTK_LABEL(stat_sessions_lbl_), sess.c_str());
    if (st.avg_latency_ms > 0.5) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f ms", st.avg_latency_ms);
        gtk_label_set_text(GTK_LABEL(stat_latency_lbl_), buf);
    } else {
        gtk_label_set_text(GTK_LABEL(stat_latency_lbl_), "-- ms");
    }

    std::string mic_label = "系统默认";
    for (const auto& d : devices_) {
        if (d.backend == snap.backend && d.id == snap.device) {
            mic_label = d.label;
            break;
        }
    }
    gtk_label_set_text(GTK_LABEL(home_mic_lbl_), mic_label.c_str());

    // Refresh recent 4 items on home page
    GList* children = gtk_container_get_children(GTK_CONTAINER(home_recent_box_));
    for (GList* it = children; it != nullptr; it = it->next) {
        gtk_widget_destroy(GTK_WIDGET(it->data));
    }
    g_list_free(children);

    int count = 0;
    for (auto it = history_.rbegin(); it != history_.rend() && count < 4; ++it, ++count) {
        gtk_box_pack_start(GTK_BOX(home_recent_box_), create_history_row(*it, true), FALSE, TRUE, 0);
    }
    if (count == 0) {
        GtkWidget* empty = gtk_label_new("暂无记录，按快捷键即可开始");
        gtk_widget_set_halign(empty, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "tv-empty-label");
        gtk_box_pack_start(GTK_BOX(home_recent_box_), empty, FALSE, FALSE, 6);
    }
    gtk_widget_show_all(home_recent_box_);
}

void MainWindow::update_engine_badge(bool online) {
    GtkStyleContext* sc = gtk_widget_get_style_context(engine_dot_);
    gtk_style_context_remove_class(sc, online ? "tv-dot-warn" : "tv-dot-ok");
    gtk_style_context_add_class(sc, online ? "tv-dot-ok" : "tv-dot-warn");
    gtk_label_set_text(GTK_LABEL(engine_label_), online ? "引擎就绪" : "未连接");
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

GtkWidget* MainWindow::create_history_row(const HistoryEntry& entry, bool compact) {
    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_widget_set_hexpand(row, TRUE);
    gtk_widget_set_halign(row, GTK_ALIGN_FILL);
    gtk_style_context_add_class(gtk_widget_get_style_context(row), "tv-hist-row");

    GtkWidget* text_lbl = gtk_label_new(entry.text.c_str());
    gtk_widget_set_hexpand(text_lbl, TRUE);
    gtk_widget_set_halign(text_lbl, GTK_ALIGN_FILL);
    gtk_label_set_xalign(GTK_LABEL(text_lbl), 0.0f);
    gtk_label_set_width_chars(GTK_LABEL(text_lbl), 1);
    gtk_label_set_max_width_chars(GTK_LABEL(text_lbl), -1);
    gtk_label_set_line_wrap(GTK_LABEL(text_lbl), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(text_lbl), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(text_lbl), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(text_lbl), "tv-hist-text");

    GtkWidget* bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_hexpand(bottom, TRUE);
    gtk_widget_set_halign(bottom, GTK_ALIGN_FILL);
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
    auto free_pair = [](gpointer d, GClosure*) {
        delete static_cast<std::pair<MainWindow*, std::string>*>(d);
    };
    g_signal_connect_data(G_OBJECT(copy_btn), "clicked", G_CALLBACK(copy_cb),
                          copy_ctx, free_pair, static_cast<GConnectFlags>(0));

    gtk_box_pack_start(GTK_BOX(bottom), meta_lbl, TRUE, TRUE, 0);

    GtkWidget* edit_box = nullptr;
    if (!compact) {
        edit_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
        gtk_widget_set_hexpand(edit_box, TRUE);
        gtk_widget_set_no_show_all(edit_box, TRUE);

        // Optional original ASR transcript reference line (when raw_text differs from polished text)
        if (!entry.raw_text.empty() && entry.raw_text != entry.text) {
            std::string raw_hint = "原始识别：" + entry.raw_text;
            GtkWidget* raw_lbl = gtk_label_new(raw_hint.c_str());
            gtk_widget_set_halign(raw_lbl, GTK_ALIGN_FILL);
            gtk_label_set_xalign(GTK_LABEL(raw_lbl), 0.0f);
            gtk_label_set_line_wrap(GTK_LABEL(raw_lbl), TRUE);
            gtk_label_set_line_wrap_mode(GTK_LABEL(raw_lbl), PANGO_WRAP_WORD_CHAR);
            gtk_style_context_add_class(gtk_widget_get_style_context(raw_lbl), "tv-raw-hint");
            gtk_box_pack_start(GTK_BOX(edit_box), raw_lbl, FALSE, TRUE, 0);
        }

        GtkWidget* tv_frame = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(tv_frame), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(tv_frame), GTK_SHADOW_NONE);
        gtk_widget_set_size_request(tv_frame, -1, 78);
        gtk_widget_set_hexpand(tv_frame, TRUE);
        gtk_style_context_add_class(gtk_widget_get_style_context(tv_frame), "tv-edit-frame");

        GtkWidget* edit_view = gtk_text_view_new();
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(edit_view), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(edit_view), 10);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(edit_view), 10);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(edit_view), 7);
        gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(edit_view), 7);
        gtk_text_view_set_pixels_above_lines(GTK_TEXT_VIEW(edit_view), 2);
        gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(edit_view), 2);
        gtk_style_context_add_class(gtk_widget_get_style_context(edit_view), "tv-edit-view");
        gtk_container_add(GTK_CONTAINER(tv_frame), edit_view);
        gtk_box_pack_start(GTK_BOX(edit_box), tv_frame, FALSE, TRUE, 0);

        GtkWidget* act_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_set_hexpand(act_row, TRUE);

        GtkWidget* hint_lbl = gtk_label_new("Ctrl+Enter 保存 · Esc 取消");
        gtk_widget_set_halign(hint_lbl, GTK_ALIGN_START);
        gtk_widget_set_valign(hint_lbl, GTK_ALIGN_CENTER);
        gtk_style_context_add_class(gtk_widget_get_style_context(hint_lbl), "tv-raw-hint");

        GtkWidget* repolish_btn = gtk_button_new_with_label("重新润色");
        gtk_style_context_add_class(gtk_widget_get_style_context(repolish_btn), "tv-btn-secondary");

        GtkWidget* cancel_btn = gtk_button_new_with_label("取消");
        gtk_style_context_add_class(gtk_widget_get_style_context(cancel_btn), "tv-btn-secondary");

        GtkWidget* save_btn = gtk_button_new_with_label("保存");
        gtk_style_context_add_class(gtk_widget_get_style_context(save_btn), "tv-btn-blue");

        gtk_box_pack_start(GTK_BOX(act_row), hint_lbl, TRUE, TRUE, 0);
        gtk_box_pack_end(GTK_BOX(act_row), save_btn, FALSE, FALSE, 0);
        gtk_box_pack_end(GTK_BOX(act_row), cancel_btn, FALSE, FALSE, 0);
        gtk_box_pack_end(GTK_BOX(act_row), repolish_btn, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(edit_box), act_row, FALSE, TRUE, 0);

        GtkWidget* fix_btn = gtk_button_new_with_label("纠错");
        gtk_style_context_add_class(gtk_widget_get_style_context(fix_btn), "tv-link-btn");

        struct FixCtx {
            MainWindow* win;
            std::string entry_id;
            std::string orig_text;
            std::string raw_text;
            std::string language;
            GtkWidget* text_lbl;
            GtkWidget* edit_box;
            GtkWidget* edit_view;
            GtkWidget* repolish_btn;
            GtkWidget* fix_btn;
        };
        auto* fctx = new FixCtx{
            this, entry.id, entry.text, entry.raw_text, entry.language,
            text_lbl, edit_box, edit_view, repolish_btn, fix_btn
        };
        g_object_set_data_full(G_OBJECT(row), "tv-fix-ctx", fctx, +[](gpointer p) {
            delete static_cast<FixCtx*>(p);
        });

        auto get_edit_text = [](GtkWidget* tv) -> std::string {
            GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
            GtkTextIter start, end;
            gtk_text_buffer_get_bounds(buf, &start, &end);
            gchar* txt = gtk_text_buffer_get_text(buf, &start, &end, FALSE);
            std::string res = txt ? std::string(txt) : std::string();
            if (txt) g_free(txt);
            size_t a = res.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return "";
            size_t b = res.find_last_not_of(" \t\r\n");
            return res.substr(a, b - a + 1);
        };

        auto open_edit = +[](GtkButton*, gpointer d) {
            auto* c = static_cast<FixCtx*>(d);
            GtkWidget* sw = gtk_widget_get_ancestor(c->edit_box, GTK_TYPE_SCROLLED_WINDOW);
            double saved_y = 0.0;
            if (sw) {
                GtkAdjustment* vadj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw));
                if (vadj) saved_y = gtk_adjustment_get_value(vadj);
            }

            GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->edit_view));
            gtk_text_buffer_set_text(buf, c->orig_text.c_str(), -1);
            gtk_widget_hide(c->text_lbl);
            gtk_widget_set_no_show_all(c->edit_box, FALSE);
            gtk_widget_show_all(c->edit_box);

            // Defer focus until after GTK allocates edit_view's real position so
            // GtkScrolledWindow's focus-vadjustment does not jump back to y=0.
            struct FocusPin {
                GtkWidget* view;
                GtkWidget* sw;
                double y;
            };
            auto* pin = new FocusPin{c->edit_view, sw, saved_y};
            g_idle_add(+[](gpointer ptr) -> gboolean {
                std::unique_ptr<FocusPin> p(static_cast<FocusPin*>(ptr));
                if (GTK_IS_TEXT_VIEW(p->view) && gtk_widget_get_visible(p->view)) {
                    gtk_widget_grab_focus(p->view);
                    GtkTextBuffer* b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(p->view));
                    GtkTextIter end;
                    gtk_text_buffer_get_end_iter(b, &end);
                    gtk_text_buffer_place_cursor(b, &end);
                }
                if (p->sw && GTK_IS_SCROLLED_WINDOW(p->sw)) {
                    GtkAdjustment* vadj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->sw));
                    if (vadj) gtk_adjustment_set_value(vadj, p->y);
                }
                return G_SOURCE_REMOVE;
            }, pin);
        };

        auto close_edit = +[](GtkButton*, gpointer d) {
            auto* c = static_cast<FixCtx*>(d);
            gtk_widget_hide(c->edit_box);
            gtk_widget_set_no_show_all(c->edit_box, TRUE);
            gtk_widget_show(c->text_lbl);
        };

        auto on_repolish = +[](GtkButton*, gpointer d) {
            auto* c = static_cast<FixCtx*>(d);
            GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->edit_view));
            GtkTextIter s, e;
            gtk_text_buffer_get_bounds(buf, &s, &e);
            gchar* txt = gtk_text_buffer_get_text(buf, &s, &e, FALSE);
            std::string cur_txt = txt ? std::string(txt) : std::string();
            if (txt) g_free(txt);

            // Re-polish from raw_text if available and user hasn't modified yet, else from editor text
            std::string src = (!c->raw_text.empty() && cur_txt == c->orig_text) ? c->raw_text : cur_txt;
            if (src.empty()) return;

            std::string url;
            {
                std::lock_guard<std::mutex> lk(*c->win->cfg_mtx_);
                url = c->win->cfg_->server_url;
            }
            gtk_widget_set_sensitive(c->repolish_btn, FALSE);
            gtk_button_set_label(GTK_BUTTON(c->repolish_btn), "润色中...");
            GtkWidget* view_ref = c->edit_view;
            GtkWidget* btn_ref = c->repolish_btn;
            MainWindow* win_ref = c->win;
            g_object_ref(view_ref);
            g_object_ref(btn_ref);

            std::thread([win_ref, url, src, view_ref, btn_ref]() {
                std::string polished;
                bool ok = repolish_text_on_server(url, src, polished);
                struct Res {
                    MainWindow* win;
                    GtkWidget* view;
                    GtkWidget* btn;
                    std::string text;
                    bool ok;
                };
                auto* r = new Res{win_ref, view_ref, btn_ref, std::move(polished), ok};
                g_idle_add(+[](gpointer ptr) -> gboolean {
                    std::unique_ptr<Res> res(static_cast<Res*>(ptr));
                    if (res->win->alive_.load()) {
                        if (GTK_IS_BUTTON(res->btn)) {
                            gtk_widget_set_sensitive(res->btn, TRUE);
                            gtk_button_set_label(GTK_BUTTON(res->btn), res->ok ? "重新润色" : "润色失败");
                        }
                        if (res->ok && GTK_IS_TEXT_VIEW(res->view)) {
                            GtkTextBuffer* b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(res->view));
                            gtk_text_buffer_set_text(b, res->text.c_str(), -1);
                        }
                    }
                    g_object_unref(res->view);
                    g_object_unref(res->btn);
                    return G_SOURCE_REMOVE;
                }, r);
            }).detach();
        };

        auto commit_edit = +[](GtkWidget*, gpointer d) {
            auto* c = static_cast<FixCtx*>(d);
            GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->edit_view));
            GtkTextIter start, end;
            gtk_text_buffer_get_bounds(buf, &start, &end);
            gchar* txt = gtk_text_buffer_get_text(buf, &start, &end, FALSE);
            std::string updated = txt ? std::string(txt) : std::string();
            if (txt) g_free(txt);
            size_t a = updated.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return;
            size_t b = updated.find_last_not_of(" \t\r\n");
            updated = updated.substr(a, b - a + 1);

            std::string old_txt = c->orig_text;
            c->orig_text = updated;
            gtk_label_set_text(GTK_LABEL(c->text_lbl), updated.c_str());
            gtk_widget_hide(c->edit_box);
            gtk_widget_set_no_show_all(c->edit_box, TRUE);
            gtk_widget_show(c->text_lbl);

            // Update history entry & persist
            for (auto& h : c->win->history_) {
                if (h.id == c->entry_id) {
                    h.text = updated;
                    break;
                }
            }
            save_history_file(c->win->history_);
            c->win->refresh_home_dynamic();

            // 1. Always save full (raw_text, polished_text, corrected_text) triplet to data/corrections/corrections.jsonl
            bool saved_ds = false;
            if (updated != old_txt) {
                std::string ds_path = append_correction_dataset(c->raw_text, old_txt, updated, c->language);
                saved_ds = !ds_path.empty();
            }

            // 2. If it's a clean word/phrase replacement, also auto-add to Dictionary
            std::string wrong, right;
            bool added_dict = false;
            if (extract_word_correction(old_txt, updated, wrong, right)) {
                std::string rule = wrong + "=>" + right;
                auto words = parse_dict_tokens(c->win->persona_cache_.keywords);
                bool exists = false;
                for (const auto& w : words) {
                    if (w == rule) {
                        exists = true;
                        break;
                    }
                }
                if (!exists) {
                    words.push_back(rule);
                    c->win->save_dictionary_words(words);
                }
                added_dict = true;
            }

            if (saved_ds || added_dict) {
                std::string tip = added_dict ? ("已入词典并存档: " + wrong + " → " + right)
                                             : "已存入微调数据集";
                gtk_button_set_label(GTK_BUTTON(c->fix_btn), tip.c_str());
                g_timeout_add(2800, +[](gpointer btn) -> gboolean {
                    if (GTK_IS_BUTTON(btn)) gtk_button_set_label(GTK_BUTTON(btn), "纠错");
                    return G_SOURCE_REMOVE;
                }, c->fix_btn);
            }
        };
        (void)get_edit_text;

        g_signal_connect(G_OBJECT(fix_btn), "clicked", G_CALLBACK(open_edit), fctx);
        g_signal_connect(G_OBJECT(cancel_btn), "clicked", G_CALLBACK(close_edit), fctx);
        g_signal_connect(G_OBJECT(repolish_btn), "clicked", G_CALLBACK(on_repolish), fctx);
        g_signal_connect(G_OBJECT(save_btn), "clicked", G_CALLBACK(commit_edit), fctx);
        struct KeyCtx {
            FixCtx* fix;
            GtkWidget* save_btn;
        };
        auto* kctx = new KeyCtx{fctx, save_btn};
        g_object_set_data_full(G_OBJECT(row), "tv-key-ctx", kctx, +[](gpointer p) {
            delete static_cast<KeyCtx*>(p);
        });
        auto on_edit_key = +[](GtkWidget*, GdkEventKey* ev, gpointer d) -> gboolean {
            auto* kc = static_cast<KeyCtx*>(d);
            if (ev->keyval == GDK_KEY_Escape) {
                gtk_widget_hide(kc->fix->edit_box);
                gtk_widget_set_no_show_all(kc->fix->edit_box, TRUE);
                gtk_widget_show(kc->fix->text_lbl);
                return TRUE;
            }
            if ((ev->state & GDK_CONTROL_MASK) &&
                (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter)) {
                gtk_button_clicked(GTK_BUTTON(kc->save_btn));
                return TRUE;
            }
            return FALSE;
        };
        g_signal_connect(G_OBJECT(edit_view), "key-press-event", G_CALLBACK(on_edit_key), kctx);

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
            p->first->refresh_home_dynamic();
        };
        g_signal_connect_data(G_OBJECT(del_btn), "clicked", G_CALLBACK(del_cb),
                              del_ctx, free_pair, static_cast<GConnectFlags>(0));
        gtk_box_pack_end(GTK_BOX(bottom), del_btn, FALSE, FALSE, 0);
        gtk_box_pack_end(GTK_BOX(bottom), fix_btn, FALSE, FALSE, 0);
    }
    gtk_box_pack_end(GTK_BOX(bottom), copy_btn, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(row), text_lbl, FALSE, TRUE, 0);
    if (edit_box) {
        gtk_box_pack_start(GTK_BOX(row), edit_box, FALSE, TRUE, 0);
    }
    gtk_box_pack_start(GTK_BOX(row), bottom, FALSE, TRUE, 0);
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
        gtk_box_pack_start(GTK_BOX(history_list_box_), create_history_row(*it, false), FALSE, TRUE, 0);
        ++shown;
    }

    if (shown == 0) {
        history_showing_empty_ = true;
        GtkWidget* empty = gtk_label_new(q.empty() ? "暂无记录" : "无匹配结果");
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "tv-empty-label");
        gtk_widget_set_margin_top(empty, 48);
        gtk_box_pack_start(GTK_BOX(history_list_box_), empty, FALSE, FALSE, 0);
    } else {
        history_showing_empty_ = false;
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
        if (!self->alive_.load()) return G_SOURCE_REMOVE;

        bool was_rec = (self->ui_state_ == UiState::RecordingPTT || self->ui_state_ == UiState::RecordingHandsFree);
        bool now_rec = (ctx->second == UiState::RecordingPTT || ctx->second == UiState::RecordingHandsFree);
        if (now_rec && !was_rec) self->record_start_ = std::chrono::steady_clock::now();
        self->ui_state_ = ctx->second;

        if (now_rec && self->ui_tick_id_ == 0) {
            self->ui_tick_id_ = g_timeout_add(250, on_timer_tick, self);
        } else if (!now_rec && self->ui_tick_id_ != 0) {
            g_source_remove(self->ui_tick_id_);
            self->ui_tick_id_ = 0;
        }

        auto update_btn = [&](GtkWidget* btn) {
            if (!btn) return;
            GtkStyleContext* sc = gtk_widget_get_style_context(btn);
            gtk_style_context_remove_class(sc, "tv-btn-blue");
            gtk_style_context_remove_class(sc, "tv-btn-recording");
            if (now_rec) {
                gtk_style_context_add_class(sc, "tv-btn-recording");
                gtk_button_set_label(GTK_BUTTON(btn), "停止 00:00");
            } else if (ctx->second == UiState::Processing) {
                gtk_style_context_add_class(sc, "tv-btn-blue");
                gtk_button_set_label(GTK_BUTTON(btn), "识别中...");
            } else {
                gtk_style_context_add_class(sc, "tv-btn-blue");
                gtk_button_set_label(GTK_BUTTON(btn), "开始录音");
            }
        };
        update_btn(self->sidebar_record_btn_);
        update_btn(self->history_record_btn_);
        return G_SOURCE_REMOVE;
    }, p);
}

void MainWindow::add_entry_async(const HistoryEntry& entry) {
    append_history_file(entry);
    auto* p = new std::pair<MainWindow*, HistoryEntry>(this, entry);
    g_idle_add([](gpointer d) -> gboolean {
        std::unique_ptr<std::pair<MainWindow*, HistoryEntry>> ctx(
            static_cast<std::pair<MainWindow*, HistoryEntry>*>(d));
        MainWindow* self = ctx->first;
        if (!self->alive_.load()) return G_SOURCE_REMOVE;
        self->history_.push_back(ctx->second);
        if (self->search_query_.empty() && !self->history_showing_empty_ && self->history_list_box_) {
            GtkWidget* row = self->create_history_row(self->history_.back(), false);
            gtk_box_pack_start(GTK_BOX(self->history_list_box_), row, FALSE, TRUE, 0);
            gtk_box_reorder_child(GTK_BOX(self->history_list_box_), row, 0);
            gtk_widget_show_all(row);
        } else {
            self->refresh_history_list();
        }
        self->refresh_home_dynamic();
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
        if (self->sidebar_record_btn_) gtk_button_set_label(GTK_BUTTON(self->sidebar_record_btn_), lbl.c_str());
        if (self->history_record_btn_) gtk_button_set_label(GTK_BUTTON(self->history_record_btn_), lbl.c_str());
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
// Ubuntu GNOME Top-Right System Tray (SNI + com.canonical.dbusmenu)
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
        +[](GDBusConnection*, const gchar*, const gchar*, const gchar*,
            const gchar* method_name, GVariant*, GDBusMethodInvocation* inv, gpointer data) {
            auto* self = static_cast<MainWindow*>(data);
            if (std::strcmp(method_name, "Activate") == 0 ||
                std::strcmp(method_name, "SecondaryActivate") == 0) {
                self->toggle_visibility();
            }
            g_dbus_method_invocation_return_value(inv, nullptr);
        },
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

    menu_node_info_ = g_dbus_node_info_new_for_xml(kDbusMenuIntrospectionXml, &err);
    if (menu_node_info_) {
        static const GDBusInterfaceVTable menu_vtable = {
            +[](GDBusConnection*, const gchar*, const gchar*, const gchar*,
                const gchar* method_name, GVariant* params, GDBusMethodInvocation* inv, gpointer data) {
                auto* self = static_cast<MainWindow*>(data);
                if (std::strcmp(method_name, "GetLayout") == 0) {
                    gint32 parent_id = 0;
                    g_variant_get(params, "(ii@as)", &parent_id, nullptr, nullptr);
                    std::string cur_b, cur_d;
                    {
                        std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
                        cur_b = self->cfg_->backend;
                        cur_d = self->cfg_->device;
                    }
                    g_dbus_method_invocation_return_value(
                        inv, build_dbusmenu_layout(parent_id, self->devices_, cur_b, cur_d, self->menu_revision_));
                } else if (std::strcmp(method_name, "GetGroupProperties") == 0) {
                    GVariantBuilder empty;
                    g_variant_builder_init(&empty, G_VARIANT_TYPE("a(ia{sv})"));
                    g_dbus_method_invocation_return_value(inv, g_variant_new("(a(ia{sv}))", &empty));
                } else if (std::strcmp(method_name, "AboutToShow") == 0) {
                    gint32 id = 0;
                    g_variant_get(params, "(i)", &id);
                    if (id == 0 || id == 6) {
                        self->populate_audio_devices_async();
                    }
                    g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", FALSE));
                } else if (std::strcmp(method_name, "Event") == 0) {
                    gint32 id = 0;
                    const gchar* ev = nullptr;
                    g_variant_get(params, "(isvu)", &id, &ev, nullptr, nullptr);
                    if (ev && std::strcmp(ev, "clicked") == 0) {
                        if (id == 1) {
                            self->select_page("home");
                            self->present();
                        } else if (id == 2) {
                            self->select_page("history");
                            self->present();
                        } else if (id == 3) {
                            if (self->on_toggle_record_) self->on_toggle_record_();
                        } else if (id == 5) {
                            self->select_page("settings");
                            self->present();
                        } else if (id >= 100) {
                            size_t idx = static_cast<size_t>(id - 100);
                            if (idx < self->devices_.size()) {
                                {
                                    std::lock_guard<std::mutex> lk(*self->cfg_mtx_);
                                    self->cfg_->backend = self->devices_[idx].backend;
                                    self->cfg_->device = self->devices_[idx].id;
                                    save_config_file(*self->cfg_);
                                }
                                self->sync_device_combo_selection();
                                self->refresh_home_dynamic();
                                ++self->menu_revision_;
                                if (self->dbus_conn_) {
                                    g_dbus_connection_emit_signal(
                                        self->dbus_conn_, nullptr, "/MenuBar",
                                        "com.canonical.dbusmenu", "LayoutUpdated",
                                        g_variant_new("(ui)", self->menu_revision_, 0), nullptr);
                                }
                            }
                        } else if (id == 9) {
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
