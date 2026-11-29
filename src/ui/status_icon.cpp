// Copyright © 2011-2017 Onboard developers
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "status_icon.hpp"

#include "application.hpp"
#include "keyboard_window.hpp"
#include "core/log.hpp"
#include "platform/key_synth.hpp"

#include <unistd.h>

#include <functional>
#include <utility>
#include <vector>

#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#endif

namespace onboard {

namespace {

constexpr std::string_view LOG = "StatusIcon";
constexpr const char* ICON_NAME = "onboard-cpp";
constexpr const char* HELP_URI = "https://github.com/bareboat-necessities/onboard-cpp#readme";
const char* tr(const char* s) { return g_dgettext("onboard", s); }

/// Onboard's context menu: what each backend shows.
struct MenuItem {
    int id;
    enum Kind { Label, Separator, Action } kind;
    std::function<std::string()> label;
    std::function<void()> activate;
};

std::vector<MenuItem> menu_items(Application& app)
{
    std::vector<MenuItem> items;
    items.push_back({1, MenuItem::Label, [] { return std::string(tr("Onboard on-screen keyboard")); }, nullptr});
    items.push_back({2, MenuItem::Separator, nullptr, nullptr});
    items.push_back({3, MenuItem::Action,
                     [&app] { return std::string(app.is_keyboard_visible() ? tr("_Hide Onboard") : tr("_Show Onboard")); },
                     [&app] { app.toggle_keyboard(); }});
    items.push_back({4, MenuItem::Action, [] { return std::string(tr("_Preferences")); }, [&app] { app.show_settings(); }});
    items.push_back({5, MenuItem::Separator, nullptr, nullptr});
    items.push_back({6, MenuItem::Action, [] { return std::string(tr("_Help")); }, [] {
                         GError* error = nullptr;
                         if (!gtk_show_uri_on_window(nullptr, HELP_URI, GDK_CURRENT_TIME, &error)) {
                             OB_WARN(LOG, "can't open help: ", error ? error->message : "?");
                             g_clear_error(&error);
                         }
                     }});
    items.push_back({7, MenuItem::Separator, nullptr, nullptr});
    items.push_back({8, MenuItem::Action, [] { return std::string(tr("_Quit")); }, [&app] { app.quit(); }});
    return items;
}

GtkWidget* build_gtk_menu(std::vector<MenuItem>& items)
{
    GtkWidget* menu = gtk_menu_new();
    for (MenuItem& item : items) {
        GtkWidget* w = nullptr;
        if (item.kind == MenuItem::Separator) {
            w = gtk_separator_menu_item_new();
        }
        else {
            w = gtk_menu_item_new_with_mnemonic(item.label().c_str());
            if (item.kind == MenuItem::Label)
                gtk_widget_set_sensitive(w, FALSE);
            else
                g_signal_connect(w, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
                                     (*static_cast<std::function<void()>*>(d))();
                                 }),
                                 &item.activate);
        }
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), w);
    }
    gtk_widget_show_all(menu);
    return menu;
}

// ---------------------------------------------------------------------------
// StatusNotifierItem + com.canonical.dbusmenu

constexpr const char* SNI_PATH = "/StatusNotifierItem";
constexpr const char* MENU_PATH = "/StatusNotifierItem/Menu";
constexpr const char* WATCHER = "org.kde.StatusNotifierWatcher";

constexpr const char* SNI_XML = R"(<node>
  <interface name='org.kde.StatusNotifierItem'>
    <property name='Category' type='s' access='read'/>
    <property name='Id' type='s' access='read'/>
    <property name='Title' type='s' access='read'/>
    <property name='Status' type='s' access='read'/>
    <property name='WindowId' type='i' access='read'/>
    <property name='IconName' type='s' access='read'/>
    <property name='IconThemePath' type='s' access='read'/>
    <property name='ToolTip' type='(sa(iiay)ss)' access='read'/>
    <property name='ItemIsMenu' type='b' access='read'/>
    <property name='Menu' type='o' access='read'/>
    <method name='ContextMenu'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>
    <method name='Activate'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>
    <method name='SecondaryActivate'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>
    <method name='Scroll'><arg type='i' direction='in'/><arg type='s' direction='in'/></method>
    <signal name='NewTitle'/>
    <signal name='NewIcon'/>
    <signal name='NewToolTip'/>
    <signal name='NewStatus'><arg type='s'/></signal>
  </interface>
</node>)";

constexpr const char* MENU_XML = R"(<node>
  <interface name='com.canonical.dbusmenu'>
    <property name='Version' type='u' access='read'/>
    <property name='TextDirection' type='s' access='read'/>
    <property name='Status' type='s' access='read'/>
    <property name='IconThemePath' type='as' access='read'/>
    <method name='GetLayout'>
      <arg type='i' name='parentId' direction='in'/>
      <arg type='i' name='recursionDepth' direction='in'/>
      <arg type='as' name='propertyNames' direction='in'/>
      <arg type='u' name='revision' direction='out'/>
      <arg type='(ia{sv}av)' name='layout' direction='out'/>
    </method>
    <method name='GetGroupProperties'>
      <arg type='ai' name='ids' direction='in'/>
      <arg type='as' name='propertyNames' direction='in'/>
      <arg type='a(ia{sv})' name='properties' direction='out'/>
    </method>
    <method name='GetProperty'>
      <arg type='i' name='id' direction='in'/>
      <arg type='s' name='name' direction='in'/>
      <arg type='v' name='value' direction='out'/>
    </method>
    <method name='Event'>
      <arg type='i' name='id' direction='in'/>
      <arg type='s' name='eventId' direction='in'/>
      <arg type='v' name='data' direction='in'/>
      <arg type='u' name='timestamp' direction='in'/>
    </method>
    <method name='EventGroup'>
      <arg type='a(isvu)' name='events' direction='in'/>
      <arg type='ai' name='idErrors' direction='out'/>
    </method>
    <method name='AboutToShow'>
      <arg type='i' name='id' direction='in'/>
      <arg type='b' name='needUpdate' direction='out'/>
    </method>
    <method name='AboutToShowGroup'>
      <arg type='ai' name='ids' direction='in'/>
      <arg type='ai' name='updatesNeeded' direction='out'/>
      <arg type='ai' name='idErrors' direction='out'/>
    </method>
    <signal name='ItemsPropertiesUpdated'>
      <arg type='a(ia{sv})'/>
      <arg type='a(ias)'/>
    </signal>
    <signal name='LayoutUpdated'><arg type='u'/><arg type='i'/></signal>
    <signal name='ItemActivationRequested'><arg type='i'/><arg type='u'/></signal>
  </interface>
</node>)";

class SniStatusIcon final : public StatusIcon {
public:
    explicit SniStatusIcon(Application& app) : app_(app), items_(menu_items(app)) {}

    ~SniStatusIcon() override
    {
        // menu actions still waiting for the idle loop
        for (const guint source : std::exchange(pending_, {}))
            g_source_remove(source);
        if (watch_id_)
            g_bus_unwatch_name(watch_id_);
        if (own_id_)
            g_bus_unown_name(own_id_);
        if (conn_) {
            if (sni_reg_)
                g_dbus_connection_unregister_object(conn_, sni_reg_);
            if (menu_reg_)
                g_dbus_connection_unregister_object(conn_, menu_reg_);
            g_object_unref(conn_);
        }
        if (sni_info_)
            g_dbus_node_info_unref(sni_info_);
        if (menu_info_)
            g_dbus_node_info_unref(menu_info_);
        if (gtk_menu_)
            gtk_widget_destroy(gtk_menu_);
    }

    const char* backend() const override { return "StatusNotifierItem"; }

    /// False if there is no session bus.
    bool init()
    {
        GError* error = nullptr;
        conn_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
        if (!conn_) {
            g_clear_error(&error);
            return false;
        }
        sni_info_ = g_dbus_node_info_new_for_xml(SNI_XML, nullptr);
        menu_info_ = g_dbus_node_info_new_for_xml(MENU_XML, nullptr);
        static const GDBusInterfaceVTable sni_vtable{&SniStatusIcon::sni_method, &SniStatusIcon::sni_property,
                                                     nullptr, {}};
        static const GDBusInterfaceVTable menu_vtable{&SniStatusIcon::menu_method, &SniStatusIcon::menu_property,
                                                      nullptr, {}};
        sni_reg_ = g_dbus_connection_register_object(conn_, SNI_PATH, sni_info_->interfaces[0], &sni_vtable, this,
                                                     nullptr, &error);
        g_clear_error(&error);
        menu_reg_ = g_dbus_connection_register_object(conn_, MENU_PATH, menu_info_->interfaces[0], &menu_vtable,
                                                      this, nullptr, &error);
        g_clear_error(&error);
        bus_name_ = "org.kde.StatusNotifierItem-" + std::to_string(getpid()) + "-1";
        own_id_ = g_bus_own_name_on_connection(conn_, bus_name_.c_str(), G_BUS_NAME_OWNER_FLAGS_NONE, nullptr,
                                               nullptr, nullptr, nullptr);
        // (re-)register whenever a panel's watcher appears
        watch_id_ = g_bus_watch_name_on_connection(
            conn_, WATCHER, G_BUS_NAME_WATCHER_FLAGS_NONE,
            +[](GDBusConnection*, const gchar*, const gchar*, gpointer d) {
                static_cast<SniStatusIcon*>(d)->register_with_watcher();
            },
            +[](GDBusConnection*, const gchar*, gpointer d) { static_cast<SniStatusIcon*>(d)->registered_ = false; },
            this, nullptr);
        return sni_reg_ && menu_reg_;
    }

    /// Is a StatusNotifierWatcher (a panel with a tray) running?
    static bool watcher_present()
    {
        GDBusConnection* c = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
        if (!c)
            return false;
        GVariant* r = g_dbus_connection_call_sync(c, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                  "org.freedesktop.DBus", "NameHasOwner",
                                                  g_variant_new("(s)", WATCHER), G_VARIANT_TYPE("(b)"),
                                                  G_DBUS_CALL_FLAGS_NONE, 500, nullptr, nullptr);
        gboolean has = FALSE;
        if (r) {
            g_variant_get(r, "(b)", &has);
            g_variant_unref(r);
        }
        g_object_unref(c);
        return has;
    }

    void update() override
    {
        if (!conn_)
            return;
        ++revision_;
        g_dbus_connection_emit_signal(conn_, nullptr, MENU_PATH, "com.canonical.dbusmenu", "LayoutUpdated",
                                      g_variant_new("(ui)", revision_, 0), nullptr);
    }

private:
    void register_with_watcher()
    {
        g_dbus_connection_call(conn_, WATCHER, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem",
                               g_variant_new("(s)", bus_name_.c_str()), nullptr, G_DBUS_CALL_FLAGS_NONE, 2000,
                               nullptr,
                               +[](GObject* src, GAsyncResult* res, gpointer) {
                                   GError* error = nullptr;
                                   GVariant* r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &error);
                                   if (r)
                                       g_variant_unref(r);
                                   if (error) {
                                       OB_WARN(LOG, "registering the status icon failed: ", error->message);
                                       g_error_free(error);
                                   }
                               },
                               nullptr);
        registered_ = true;
        OB_INFO(LOG, "status icon registered with ", WATCHER);
    }

    bool left_click_toggles() const { return app_.settings().status_icon_left_click_action == "toggle"; }

    // --- org.kde.StatusNotifierItem ----------------------------------------

    static void sni_method(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method,
                           GVariant* params, GDBusMethodInvocation* inv, gpointer data)
    {
        auto* self = static_cast<SniStatusIcon*>(data);
        const std::string_view m = method;
        gint32 x = 0, y = 0;  // screen position of the click
        if (params && g_variant_is_of_type(params, G_VARIANT_TYPE("(ii)")))
            g_variant_get(params, "(ii)", &x, &y);
        if (m == "Activate") {
            if (self->left_click_toggles())
                self->app_.toggle_keyboard();
            else
                self->popup_gtk_menu(x, y);  // hosts without menu support
        }
        else if (m == "SecondaryActivate") {
            self->app_.toggle_keyboard();  // middle click, as Onboard
        }
        else if (m == "ContextMenu") {
            self->popup_gtk_menu(x, y);
        }
        g_dbus_method_invocation_return_value(inv, nullptr);
    }

    static GVariant* sni_property(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* prop,
                                  GError**, gpointer data)
    {
        auto* self = static_cast<SniStatusIcon*>(data);
        const std::string_view p = prop;
        if (p == "Category")
            return g_variant_new_string("ApplicationStatus");
        if (p == "Id")
            return g_variant_new_string("onboard-cpp");
        if (p == "Title")
            return g_variant_new_string(tr("Onboard on-screen keyboard"));
        if (p == "Status")
            return g_variant_new_string("Active");
        if (p == "WindowId")
            return g_variant_new_int32(0);
        if (p == "IconName")
            return g_variant_new_string(ICON_NAME);
        if (p == "IconThemePath")
            return g_variant_new_string("");
        if (p == "ItemIsMenu")
            return g_variant_new_boolean(!self->left_click_toggles());
        if (p == "Menu")
            return g_variant_new_object_path(MENU_PATH);
        if (p == "ToolTip") {
            GVariantBuilder pixmaps;
            g_variant_builder_init(&pixmaps, G_VARIANT_TYPE("a(iiay)"));
            return g_variant_new("(sa(iiay)ss)", ICON_NAME, &pixmaps, tr("Onboard on-screen keyboard"), "");
        }
        return nullptr;
    }

    // --- com.canonical.dbusmenu ---------------------------------------------------

    /// Properties of the root (id 0) or of a menu item; empty names: all of them.
    GVariant* properties(int id, const char* const* names = nullptr) const
    {
        GVariantBuilder b;
        g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
        auto add = [&](const char* name, GVariant* value) {
            bool wanted = !names || !*names;
            for (const char* const* n = names; n && *n && !wanted; ++n)
                wanted = std::string_view(*n) == name;
            if (wanted)
                g_variant_builder_add(&b, "{sv}", name, value);
            else
                g_variant_unref(g_variant_ref_sink(value));
        };
        if (id == 0) {
            add("children-display", g_variant_new_string("submenu"));
        }
        else if (const MenuItem* item = find(id)) {
            if (item->kind == MenuItem::Separator) {
                add("type", g_variant_new_string("separator"));
            }
            else {
                add("label", g_variant_new_string(item->label().c_str()));
                if (item->kind == MenuItem::Label)
                    add("enabled", g_variant_new_boolean(FALSE));
            }
        }
        return g_variant_builder_end(&b);
    }

    /// The item and, for the root with depth != 0, the items below it.
    GVariant* layout(int parent, int depth, const char* const* names) const
    {
        GVariantBuilder children;
        g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
        if (parent == 0 && depth != 0) {
            for (const MenuItem& item : items_) {
                GVariantBuilder empty;
                g_variant_builder_init(&empty, G_VARIANT_TYPE("av"));
                g_variant_builder_add(&children, "v",
                                      g_variant_new("(i@a{sv}av)", item.id, properties(item.id, names), &empty));
            }
        }
        return g_variant_new("(i@a{sv}av)", parent, properties(parent, names), &children);
    }

    /// The protocol's defaults for properties an item doesn't list.
    static GVariant* default_property(std::string_view name)
    {
        if (name == "type")
            return g_variant_new_string("standard");
        if (name == "label" || name == "icon-name" || name == "toggle-type" || name == "children-display" ||
            name == "disposition")
            return g_variant_new_string(name == "disposition" ? "normal" : "");
        if (name == "enabled" || name == "visible")
            return g_variant_new_boolean(TRUE);
        if (name == "toggle-state")
            return g_variant_new_int32(-1);
        return nullptr;
    }

    const MenuItem* find(int id) const
    {
        for (const MenuItem& item : items_)
            if (item.id == id)
                return &item;
        return nullptr;
    }

    static void menu_method(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method,
                            GVariant* params, GDBusMethodInvocation* inv, gpointer data)
    {
        auto* self = static_cast<SniStatusIcon*>(data);
        const std::string_view m = method;
        if (m == "GetLayout") {
            gint32 parent = 0, depth = -1;
            const gchar** names = nullptr;
            g_variant_get(params, "(ii^a&s)", &parent, &depth, &names);
            if (parent != 0 && !self->find(parent)) {
                g_free(names);
                g_dbus_method_invocation_return_dbus_error(inv, "org.freedesktop.DBus.Error.InvalidArgs",
                                                           "no such menu item");
                return;
            }
            GVariant* layout = self->layout(parent, depth, names);
            g_free(names);
            g_dbus_method_invocation_return_value(inv, g_variant_new("(u@(ia{sv}av))", self->revision_, layout));
        }
        else if (m == "GetGroupProperties") {
            GVariantIter* ids = nullptr;
            g_variant_get(params, "(aias)", &ids, nullptr);
            GVariantBuilder b;
            g_variant_builder_init(&b, G_VARIANT_TYPE("a(ia{sv})"));
            gint32 id = 0;
            const bool all = g_variant_iter_n_children(ids) == 0;
            if (all) {
                for (const MenuItem& item : self->items_)
                    g_variant_builder_add(&b, "(i@a{sv})", item.id, self->properties(item.id));
            }
            else {
                while (g_variant_iter_next(ids, "i", &id))
                    if (id == 0 || self->find(id))
                        g_variant_builder_add(&b, "(i@a{sv})", id, self->properties(id));
            }
            g_variant_iter_free(ids);
            g_dbus_method_invocation_return_value(inv, g_variant_new("(a(ia{sv}))", &b));
        }
        else if (m == "GetProperty") {
            gint32 id = 0;
            const gchar* name = nullptr;
            g_variant_get(params, "(i&s)", &id, &name);
            if (id != 0 && !self->find(id)) {
                g_dbus_method_invocation_return_dbus_error(inv, "org.freedesktop.DBus.Error.InvalidArgs",
                                                           "no such menu item");
                return;
            }
            GVariant* props = g_variant_ref_sink(self->properties(id));
            GVariant* value = g_variant_lookup_value(props, name, nullptr);
            g_variant_unref(props);
            if (!value)
                if (GVariant* d = default_property(name))
                    value = g_variant_ref_sink(d);
            if (!value) {
                g_dbus_method_invocation_return_dbus_error(inv, "org.freedesktop.DBus.Error.InvalidArgs",
                                                           "unknown property");
                return;
            }
            g_dbus_method_invocation_return_value(inv, g_variant_new("(v)", value));
            g_variant_unref(value);
        }
        else if (m == "Event") {
            gint32 id = 0;
            const gchar* event = nullptr;
            g_variant_get(params, "(i&svu)", &id, &event, nullptr, nullptr);
            g_dbus_method_invocation_return_value(inv, nullptr);
            if (std::string_view(event) == "clicked")
                self->activate_later(id);
        }
        else if (m == "EventGroup") {
            GVariantIter* events = nullptr;
            g_variant_get(params, "(a(isvu))", &events);
            gint32 id = 0;
            const gchar* event = nullptr;
            while (g_variant_iter_next(events, "(i&svu)", &id, &event, nullptr, nullptr))
                if (std::string_view(event) == "clicked")
                    self->activate_later(id);
            g_variant_iter_free(events);
            GVariantBuilder errors;
            g_variant_builder_init(&errors, G_VARIANT_TYPE("ai"));
            g_dbus_method_invocation_return_value(inv, g_variant_new("(ai)", &errors));
        }
        else if (m == "AboutToShow") {
            g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", FALSE));
        }
        else if (m == "AboutToShowGroup") {
            GVariantBuilder a, b;
            g_variant_builder_init(&a, G_VARIANT_TYPE("ai"));
            g_variant_builder_init(&b, G_VARIANT_TYPE("ai"));
            g_dbus_method_invocation_return_value(inv, g_variant_new("(aiai)", &a, &b));
        }
        else {
            g_dbus_method_invocation_return_dbus_error(inv, "org.freedesktop.DBus.Error.UnknownMethod", method);
        }
    }

    static GVariant* menu_property(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* prop,
                                   GError**, gpointer)
    {
        const std::string_view p = prop;
        if (p == "Version")
            return g_variant_new_uint32(3);
        if (p == "TextDirection")
            return g_variant_new_string(gtk_widget_get_default_direction() == GTK_TEXT_DIR_RTL ? "rtl" : "ltr");
        if (p == "Status")
            return g_variant_new_string("normal");
        if (p == "IconThemePath")
            return g_variant_new_strv(nullptr, 0);
        return nullptr;
    }

    void activate_later(int id)
    {
        // after the D-Bus reply; Quit destroys us, the destructor drops
        // what's still pending
        struct Pending {
            SniStatusIcon* self;
            int id;
            guint source;
        };
        auto* data = new Pending{this, id, 0};
        data->source = g_idle_add_full(
            G_PRIORITY_DEFAULT_IDLE,
            +[](gpointer d) -> gboolean {
                auto* p = static_cast<Pending*>(d);
                SniStatusIcon* self = p->self;
                std::erase(self->pending_, p->source);
                if (const MenuItem* item = self->find(p->id); item && item->activate)
                    item->activate();  // may destroy self
                return G_SOURCE_REMOVE;
            },
            data, +[](gpointer d) { delete static_cast<Pending*>(d); });
        pending_.push_back(data->source);
    }

    void popup_gtk_menu(int x, int y)
    {
        if (gtk_menu_)
            gtk_widget_destroy(gtk_menu_);
        gtk_menu_ = build_gtk_menu(items_);
        // D-Bus requests come without a GTK event to pop up at: anchor the
        // menu at the position the host sent.
        GdkWindow* anchor = nullptr;
        GdkRectangle rect{x, y, 1, 1};
#ifdef GDK_WINDOWING_X11
        if (GDK_IS_X11_DISPLAY(gdk_display_get_default()))
            anchor = gdk_get_default_root_window();
#endif
        if (!anchor) {  // no global coordinates (Wayland): at the keyboard
            if (KeyboardWindow* w = app_.keyboard_window(); w && gtk_widget_get_visible(w->widget()))
                anchor = gtk_widget_get_window(w->widget());
            rect = {0, 0, 1, 1};
        }
        if (anchor)
            gtk_menu_popup_at_rect(GTK_MENU(gtk_menu_), anchor, &rect, GDK_GRAVITY_NORTH_WEST,
                                   GDK_GRAVITY_NORTH_WEST, nullptr);
        else
            OB_INFO(LOG, "no window to show the status icon menu at");
    }

    Application& app_;
    std::vector<MenuItem> items_;
    GDBusConnection* conn_ = nullptr;
    GDBusNodeInfo* sni_info_ = nullptr;
    GDBusNodeInfo* menu_info_ = nullptr;
    guint sni_reg_ = 0, menu_reg_ = 0, own_id_ = 0, watch_id_ = 0;
    std::string bus_name_;
    guint32 revision_ = 1;
    bool registered_ = false;
    GtkWidget* gtk_menu_ = nullptr;
    std::vector<guint> pending_;  // idle sources of activate_later()
};

// ---------------------------------------------------------------------------
// GtkStatusIcon (X11 system tray)

G_GNUC_BEGIN_IGNORE_DEPRECATIONS

class GtkTrayStatusIcon final : public StatusIcon {
public:
    explicit GtkTrayStatusIcon(Application& app) : app_(app), items_(menu_items(app))
    {
        icon_ = gtk_status_icon_new_from_icon_name(ICON_NAME);
        gtk_status_icon_set_tooltip_text(icon_, tr("Onboard on-screen keyboard"));
        gtk_status_icon_set_title(icon_, tr("Onboard on-screen keyboard"));
        g_signal_connect(icon_, "activate", G_CALLBACK(+[](GtkStatusIcon*, gpointer d) {
                             auto* self = static_cast<GtkTrayStatusIcon*>(d);
                             if (self->app_.settings().status_icon_left_click_action == "toggle")
                                 self->app_.toggle_keyboard();
                             else
                                 self->popup(1, gtk_get_current_event_time());
                         }),
                         this);
        g_signal_connect(icon_, "popup-menu", G_CALLBACK(+[](GtkStatusIcon*, guint button, guint time, gpointer d) {
                             static_cast<GtkTrayStatusIcon*>(d)->popup(button, time);
                         }),
                         this);
        gtk_status_icon_set_visible(icon_, TRUE);
    }
    ~GtkTrayStatusIcon() override
    {
        if (menu_)
            gtk_widget_destroy(menu_);
        g_object_unref(icon_);
    }
    const char* backend() const override { return "GtkStatusIcon"; }
    void update() override {}

private:
    void popup(guint button, guint time)
    {
        if (menu_)
            gtk_widget_destroy(menu_);
        menu_ = build_gtk_menu(items_);
        gtk_menu_popup(GTK_MENU(menu_), nullptr, nullptr, gtk_status_icon_position_menu, icon_, button, time);
    }

    Application& app_;
    std::vector<MenuItem> items_;
    GtkStatusIcon* icon_ = nullptr;
    GtkWidget* menu_ = nullptr;
};

G_GNUC_END_IGNORE_DEPRECATIONS

bool x11_display()
{
#ifdef GDK_WINDOWING_X11
    return GDK_IS_X11_DISPLAY(gdk_display_get_default());
#else
    return false;
#endif
}

}  // namespace

std::unique_ptr<StatusIcon> create_status_icon(Application& app, const std::string& provider)
{
    const bool want_gtk = provider == "GtkStatusIcon" || provider == "1";
    if (!want_gtk) {
        // AppIndicator: always, the panel may come later; auto: if a tray is there
        const bool sni = provider == "AppIndicator" || provider == "2" || SniStatusIcon::watcher_present() ||
                         !x11_display();
        if (sni) {
            auto icon = std::make_unique<SniStatusIcon>(app);
            if (icon->init()) {
                OB_INFO(LOG, "status icon: StatusNotifierItem");
                return icon;
            }
        }
    }
    if (x11_display()) {
        OB_INFO(LOG, "status icon: GtkStatusIcon");
        return std::make_unique<GtkTrayStatusIcon>(app);
    }
    return nullptr;
}

}  // namespace onboard
