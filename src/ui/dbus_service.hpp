// Copyright © 2016 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// D-Bus service compatible with Onboard's (see DBUS.md in Onboard):
//   bus name   org.onboard.Onboard
//   object     /org/onboard/Onboard/Keyboard
//   interface  org.onboard.Onboard.Keyboard
//     Show(), Hide(), ToggleVisible(), Visible (b, read-only),
//     AutoShowPaused (b, read-write)

#pragma once

#include <gio/gio.h>

namespace onboard {

class Application;

inline constexpr const char* DBUS_NAME = "org.onboard.Onboard";
inline constexpr const char* DBUS_PATH = "/org/onboard/Onboard/Keyboard";
inline constexpr const char* DBUS_IFACE = "org.onboard.Onboard.Keyboard";

class DBusService {
public:
    explicit DBusService(Application& app);
    ~DBusService();
    DBusService(const DBusService&) = delete;
    DBusService& operator=(const DBusService&) = delete;

    void emit_visible_changed(bool visible);
    bool auto_show_paused() const { return auto_show_paused_; }

private:
    static void on_bus_acquired(GDBusConnection* connection, const gchar* name, gpointer self);
    static void on_name_lost(GDBusConnection* connection, const gchar* name, gpointer self);
    static void on_method_call(GDBusConnection*, const gchar* sender, const gchar* path, const gchar* iface,
                               const gchar* method, GVariant* params, GDBusMethodInvocation* invocation,
                               gpointer self);
    static GVariant* on_get_property(GDBusConnection*, const gchar* sender, const gchar* path, const gchar* iface,
                                     const gchar* property, GError** error, gpointer self);
    static gboolean on_set_property(GDBusConnection*, const gchar* sender, const gchar* path, const gchar* iface,
                                    const gchar* property, GVariant* value, GError** error, gpointer self);
    void emit_property_changed(const char* name, GVariant* value);

    Application& app_;
    guint owner_id_ = 0;
    guint registration_id_ = 0;
    GDBusConnection* connection_ = nullptr;
    GDBusNodeInfo* introspection_ = nullptr;
    bool auto_show_paused_ = false;
};

/// If another instance owns the bus name, ask it to show (or toggle) its
/// keyboard. Returns true if a running instance handled the request.
bool forward_to_running_instance(bool toggle);

}  // namespace onboard
