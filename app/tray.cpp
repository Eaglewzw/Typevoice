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

GVariant* MainWindow::build_sni_icon_pixmap() const {
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("a(iiay)"));

    auto* pb = gdk_pixbuf_new_from_resource_at_scale("/typevoice/icon.png", 32, 32, TRUE, nullptr);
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
                    g_variant_get_child(params, 0, "i", &parent_id);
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
                    g_variant_get_child(params, 0, "i", &id);
                    g_variant_get_child(params, 1, "&s", &ev);
                    if (ev && std::strcmp(ev, "clicked") == 0) {
                        if (id == 1) {
                            self->select_page("home");
                            self->present();
                        } else if (id == 2) {
                            self->select_page("past");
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
                                self->send_state();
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
