// Copyright © 2016 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "dbus_service.hpp"

#include "application.hpp"
#include "core/log.hpp"

#include <cstring>

namespace onboard {

namespace {

constexpr std::string_view LOG = "DBus";

constexpr const char* INTROSPECTION_XML = R"(
<node>
  <interface name='org.onboard.Onboard.Keyboard'>
    <method name='Show'/>
    <method name='Hide'/>
    <method name='ToggleVisible'/>
    <property name='Visible' type='b' access='read'/>
    <property name='AutoShowPaused' type='b' access='readwrite'/>
  </interface>
</node>)";

}  // namespace

DBusService::DBusService(Application& app) : app_(app)
{
    introspection_ = g_dbus_node_info_new_for_xml(INTROSPECTION_XML, nullptr);
    owner_id_ = g_bus_own_name(G_BUS_TYPE_SESSION, DBUS_NAME, G_BUS_NAME_OWNER_FLAGS_NONE, &on_bus_acquired, nullptr,
                               &on_name_lost, this, nullptr);
}

DBusService::~DBusService()
{
    if (connection_ && registration_id_)
        g_dbus_connection_unregister_object(connection_, registration_id_);
    if (owner_id_)
        g_bus_unown_name(owner_id_);
    if (introspection_)
        g_dbus_node_info_unref(introspection_);
}

void DBusService::on_bus_acquired(GDBusConnection* connection, const gchar*, gpointer data)
{
    auto* self = static_cast<DBusService*>(data);
    static const GDBusInterfaceVTable vtable = {&DBusService::on_method_call, &DBusService::on_get_property,
                                                &DBusService::on_set_property, {nullptr}};
    self->connection_ = connection;
    GError* error = nullptr;
    self->registration_id_ = g_dbus_connection_register_object(
        connection, DBUS_PATH, self->introspection_->interfaces[0], &vtable, self, nullptr, &error);
    if (!self->registration_id_) {
        OB_WARN(LOG, "failed to register object: ", error ? error->message : "?");
        if (error)
            g_error_free(error);
    }
}

void DBusService::on_name_lost(GDBusConnection*, const gchar* name, gpointer)
{
    OB_INFO(LOG, "D-Bus name '", name, "' not acquired; another Onboard instance may own it");
}

void DBusService::on_method_call(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method,
                                 GVariant*, GDBusMethodInvocation* invocation, gpointer data)
{
    auto* self = static_cast<DBusService*>(data);
    if (std::strcmp(method, "Show") == 0)
        self->app_.show_keyboard();
    else if (std::strcmp(method, "Hide") == 0)
        self->app_.hide_keyboard();
    else if (std::strcmp(method, "ToggleVisible") == 0)
        self->app_.toggle_keyboard();
    g_dbus_method_invocation_return_value(invocation, nullptr);
}

GVariant* DBusService::on_get_property(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                       const gchar* property, GError**, gpointer data)
{
    auto* self = static_cast<DBusService*>(data);
    if (std::strcmp(property, "Visible") == 0)
        return g_variant_new_boolean(self->app_.is_keyboard_visible());
    if (std::strcmp(property, "AutoShowPaused") == 0)
        return g_variant_new_boolean(self->auto_show_paused_);
    return nullptr;
}

gboolean DBusService::on_set_property(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                      const gchar* property, GVariant* value, GError**, gpointer data)
{
    auto* self = static_cast<DBusService*>(data);
    if (std::strcmp(property, "AutoShowPaused") == 0) {
        const bool paused = g_variant_get_boolean(value);
        if (paused != self->auto_show_paused_) {
            self->auto_show_paused_ = paused;
            if (paused)
                self->app_.hide_keyboard();
            self->emit_property_changed("AutoShowPaused", g_variant_new_boolean(paused));
        }
        return TRUE;
    }
    return FALSE;
}

void DBusService::emit_visible_changed(bool visible)
{
    emit_property_changed("Visible", g_variant_new_boolean(visible));
}

void DBusService::emit_property_changed(const char* name, GVariant* value)
{
    if (!connection_ || !registration_id_) {
        g_variant_unref(g_variant_ref_sink(value));
        return;
    }
    GVariantBuilder changed;
    g_variant_builder_init(&changed, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&changed, "{sv}", name, value);
    g_dbus_connection_emit_signal(connection_, nullptr, DBUS_PATH, "org.freedesktop.DBus.Properties",
                                  "PropertiesChanged",
                                  g_variant_new("(sa{sv}as)", DBUS_IFACE, &changed, nullptr), nullptr);
}

bool forward_to_running_instance(bool toggle)
{
    GError* error = nullptr;
    GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
    if (!bus) {
        if (error)
            g_error_free(error);
        return false;
    }
    bool handled = false;
    GVariant* owner = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                  "org.freedesktop.DBus", "NameHasOwner",
                                                  g_variant_new("(s)", DBUS_NAME), G_VARIANT_TYPE("(b)"),
                                                  G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, nullptr);
    gboolean has_owner = FALSE;
    if (owner) {
        g_variant_get(owner, "(b)", &has_owner);
        g_variant_unref(owner);
    }
    if (has_owner) {
        GVariant* r = g_dbus_connection_call_sync(bus, DBUS_NAME, DBUS_PATH, DBUS_IFACE,
                                                  toggle ? "ToggleVisible" : "Show", nullptr, nullptr,
                                                  G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error);
        if (r) {
            g_variant_unref(r);
            handled = true;
        }
        else if (error) {
            OB_WARN(LOG, "calling the running instance failed: ", error->message);
            g_error_free(error);
        }
    }
    g_object_unref(bus);
    return handled;
}

}  // namespace onboard
