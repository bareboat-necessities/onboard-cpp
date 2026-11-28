// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "wayland_vkbd.hpp"

#include "core/log.hpp"
#include "keymap_gdk.hpp"

#include <glib.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace onboard {

namespace {

constexpr std::string_view LOG = "WaylandVKbd";
constexpr std::size_t MAX_KEYSYMS = 200;    // keycodes 9..208 stay below 255
constexpr uint32_t KEYMAP_FORMAT_XKB_V1 = 1;  // wl_keyboard.keymap_format.xkb_v1
constexpr uint32_t KEY_STATE_RELEASED = 0, KEY_STATE_PRESSED = 1;

// Client side of virtual-keyboard-unstable-v1, as wayland-scanner would
// generate it (two interfaces, requests only).
extern const wl_interface zwp_virtual_keyboard_v1_interface;
const wl_interface* const protocol_types[] = {
    nullptr, nullptr, nullptr, nullptr, &wl_seat_interface, &zwp_virtual_keyboard_v1_interface,
};
const wl_message keyboard_requests[] = {
    {"keymap", "uhu", const_cast<const wl_interface**>(protocol_types + 0)},
    {"key", "uuu", const_cast<const wl_interface**>(protocol_types + 0)},
    {"modifiers", "uuuu", const_cast<const wl_interface**>(protocol_types + 0)},
    {"destroy", "", const_cast<const wl_interface**>(protocol_types + 0)},
};
const wl_interface zwp_virtual_keyboard_v1_interface = {"zwp_virtual_keyboard_v1", 1, 4, keyboard_requests, 0,
                                                        nullptr};
const wl_message manager_requests[] = {
    {"create_virtual_keyboard", "on", const_cast<const wl_interface**>(protocol_types + 4)},
};
const wl_interface zwp_virtual_keyboard_manager_v1_interface = {"zwp_virtual_keyboard_manager_v1", 1, 1,
                                                                manager_requests, 0, nullptr};

enum : uint32_t { REQ_KEYMAP = 0, REQ_KEY = 1, REQ_MODIFIERS = 2, REQ_DESTROY = 3 };
enum : uint32_t { REQ_CREATE_VIRTUAL_KEYBOARD = 0 };

wl_proxy* proxy(void* p) { return static_cast<wl_proxy*>(p); }

uint32_t now_ms()
{
    using namespace std::chrono;
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

/// Keysym in XKB keymap syntax: Unicode keysyms by name (U00E9), others
/// as numbers.
std::string keysym_text(uint32_t keysym)
{
    char buf[24];
    if (keysym >= 0x01000100 && keysym <= 0x0110FFFF)
        std::snprintf(buf, sizeof buf, "U%04X", keysym - 0x01000000);
    else
        std::snprintf(buf, sizeof buf, "0x%x", keysym);
    return buf;
}

}  // namespace

std::unique_ptr<WaylandVirtualKeyboard> WaylandVirtualKeyboard::create()
{
    std::unique_ptr<WaylandVirtualKeyboard> k(new WaylandVirtualKeyboard());
    if (!k->connect())
        return nullptr;
    return k;
}

void WaylandVirtualKeyboard::on_global(void* data, wl_registry* registry, uint32_t name, const char* interface,
                                       uint32_t /*version*/)
{
    auto* self = static_cast<WaylandVirtualKeyboard*>(data);
    if (!self->seat_ && std::strcmp(interface, wl_seat_interface.name) == 0)
        self->seat_ = static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, 1));
    else if (!self->manager_ && std::strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name) == 0)
        self->manager_ = wl_registry_bind(registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
}

bool WaylandVirtualKeyboard::connect()
{
    // A connection of our own: GTK's would need gdkwayland.h and its
    // event queue; the virtual keyboard only sends requests.
    display_ = wl_display_connect(nullptr);
    if (!display_)
        return false;
    registry_ = wl_display_get_registry(display_);
    static const wl_registry_listener listener{&WaylandVirtualKeyboard::on_global,
                                               &WaylandVirtualKeyboard::on_global_remove};
    wl_registry_add_listener(registry_, &listener, this);
    wl_display_roundtrip(display_);
    if (!seat_ || !manager_) {
        OB_INFO(LOG, "compositor has no virtual keyboard support");
        return false;
    }
    keyboard_ = wl_proxy_marshal_flags(proxy(manager_), REQ_CREATE_VIRTUAL_KEYBOARD,
                                       &zwp_virtual_keyboard_v1_interface, wl_proxy_get_version(proxy(manager_)),
                                       0, seat_, nullptr);
    wl_display_roundtrip(display_);  // a protocol error (no permission) shows up here
    if (!keyboard_)
        return false;
    // The regular keymap, to restore it once typing is done; otherwise
    // clients keep our few-key keymap until the next physical key press.
    if (xkb_context* ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS)) {
        const SystemKeyboardLayout sl = wayland_system_layout();
        xkb_rule_names names{};
        names.layout = sl.layout.empty() ? nullptr : sl.layout.c_str();
        names.variant = sl.variant.empty() ? nullptr : sl.variant.c_str();
        names.model = sl.model.empty() ? nullptr : sl.model.c_str();
        if (xkb_keymap* km = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS)) {
            if (char* text = xkb_keymap_get_as_string(km, XKB_KEYMAP_FORMAT_TEXT_V1)) {
                system_keymap_ = text;
                free(text);
            }
            xkb_keymap_unref(km);
        }
        xkb_context_unref(ctx);
    }
    OB_INFO(LOG, "virtual keyboard ready for characters outside the keymap");
    return true;
}

WaylandVirtualKeyboard::~WaylandVirtualKeyboard()
{
    if (restore_source_)
        g_source_remove(restore_source_);
    if (keyboard_)
        wl_proxy_marshal_flags(proxy(keyboard_), REQ_DESTROY, nullptr, wl_proxy_get_version(proxy(keyboard_)),
                               WL_MARSHAL_FLAG_DESTROY);
    if (manager_)
        wl_proxy_destroy(proxy(manager_));
    if (seat_)
        wl_seat_destroy(seat_);
    if (registry_)
        wl_registry_destroy(registry_);
    if (display_) {
        wl_display_flush(display_);
        wl_display_disconnect(display_);
    }
}

bool WaylandVirtualKeyboard::has_keysym(uint32_t keysym) const
{
    for (uint32_t k : keysyms_)
        if (k == keysym)
            return true;
    return false;
}

int WaylandVirtualKeyboard::slot_for_keysym(uint32_t keysym)
{
    for (std::size_t i = 0; i < keysyms_.size(); ++i)
        if (keysyms_[i] == keysym)
            return static_cast<int>(i);
    if (keysyms_.size() >= MAX_KEYSYMS)  // recycle: start a fresh keymap
        keysyms_.clear();
    keysyms_.push_back(keysym);
    keymap_dirty_ = true;
    return static_cast<int>(keysyms_.size() - 1);
}

bool WaylandVirtualKeyboard::upload_keymap()
{
    std::string km = "xkb_keymap {\nxkb_keycodes \"(unnamed)\" {\nminimum = 8;\nmaximum = " +
                     std::to_string(9 + MAX_KEYSYMS) + ";\n";
    for (std::size_t i = 0; i < keysyms_.size(); ++i)
        km += "<K" + std::to_string(i) + "> = " + std::to_string(9 + i) + ";\n";
    km += "};\nxkb_types \"(unnamed)\" { include \"complete\" };\n"
          "xkb_compatibility \"(unnamed)\" { include \"complete\" };\n"
          "xkb_symbols \"(unnamed)\" {\n";
    for (std::size_t i = 0; i < keysyms_.size(); ++i)
        km += "key <K" + std::to_string(i) + "> {[ " + keysym_text(keysyms_[i]) + " ]};\n";
    km += "};\n};\n";

    keymap_dirty_ = !upload(km);
    return !keymap_dirty_;
}

bool WaylandVirtualKeyboard::upload(const std::string& km)
{
    const int fd = memfd_create("onboard-keymap", MFD_CLOEXEC);
    if (fd < 0)
        return false;
    const std::size_t size = km.size() + 1;  // with the terminating NUL
    const bool ok = write(fd, km.c_str(), size) == static_cast<ssize_t>(size);
    if (ok)
        wl_proxy_marshal_flags(proxy(keyboard_), REQ_KEYMAP, nullptr, wl_proxy_get_version(proxy(keyboard_)), 0,
                               KEYMAP_FORMAT_XKB_V1, fd, static_cast<uint32_t>(size));
    close(fd);  // the request carries a duplicate
    return ok;
}

void WaylandVirtualKeyboard::restore_system_keymap()
{
    restore_source_ = 0;
    if (!keyboard_ || system_keymap_.empty())
        return;
    if (upload(system_keymap_)) {
        keymap_dirty_ = true;  // our keysyms need theirs again next time
        wl_display_flush(display_);
    }
}

int WaylandVirtualKeyboard::on_restore_timeout(void* self)
{
    static_cast<WaylandVirtualKeyboard*>(self)->restore_system_keymap();
    return G_SOURCE_REMOVE;
}

void WaylandVirtualKeyboard::key(int slot, bool press)
{
    if (!keyboard_ || slot < 0)
        return;
    if (keymap_dirty_ && !upload_keymap())
        return;
    // evdev code = xkb keycode - 8
    if (restore_source_) {
        g_source_remove(restore_source_);
        restore_source_ = 0;
    }
    wl_proxy_marshal_flags(proxy(keyboard_), REQ_KEY, nullptr, wl_proxy_get_version(proxy(keyboard_)), 0, now_ms(),
                           static_cast<uint32_t>(slot + 1), press ? KEY_STATE_PRESSED : KEY_STATE_RELEASED);
    wl_display_flush(display_);
    if (!press)  // hand the regular keymap back once typing pauses
        restore_source_ = g_timeout_add(300, &WaylandVirtualKeyboard::on_restore_timeout, this);
}

}  // namespace onboard
