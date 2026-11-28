// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "key_synth.hpp"

#include "core/log.hpp"

#include <cstdlib>
#include <cstring>

#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#endif

namespace onboard {

namespace {
constexpr std::string_view LOG = "KeySynth";
}

bool is_wayland_session()
{
    const char* wd = std::getenv("WAYLAND_DISPLAY");
    const char* st = std::getenv("XDG_SESSION_TYPE");
    return (wd && *wd) || (st && std::strcmp(st, "wayland") == 0);
}

std::pair<int, uint32_t> keycode_from_keysym_gdk(GdkKeymap* keymap, uint32_t keysym, int group)
{
    // Smallest modifier mask first; exotic levels (Level5) aren't probed.
    static constexpr uint32_t trial_masks[] = {0, GDK_SHIFT_MASK, GDK_MOD5_MASK, GDK_SHIFT_MASK | GDK_MOD5_MASK};

    GdkKeymapKey* keys = nullptr;
    gint n_keys = 0;
    if (!gdk_keymap_get_entries_for_keyval(keymap, keysym, &keys, &n_keys))
        return {0, 0};

    std::pair<int, uint32_t> result{0, 0};
    // Pass 1 prefers the active group, pass 2 takes any group.
    for (int pass = 0; pass < 2 && !result.first; ++pass) {
        for (uint32_t mask : trial_masks) {
            for (gint i = 0; i < n_keys && !result.first; ++i) {
                const GdkKeymapKey& k = keys[i];
                if (pass == 0 && k.group != group)
                    continue;
                guint produced = 0;
                if (gdk_keymap_translate_keyboard_state(keymap, k.keycode, static_cast<GdkModifierType>(mask),
                                                        pass == 0 ? group : k.group, &produced, nullptr, nullptr,
                                                        nullptr) &&
                    produced == keysym)
                    result = {static_cast<int>(k.keycode), mask};
            }
            if (result.first)
                break;
        }
    }
    g_free(keys);
    return result;
}

std::unique_ptr<VirtKey> create_virtkey(GdkDisplay* display, KeySynthKind kind)
{
    if (kind == KeySynthKind::Disabled)
        return nullptr;

    const bool wayland = is_wayland_session();
    bool x11_display = false;
#ifdef GDK_WINDOWING_X11
    x11_display = GDK_IS_X11_DISPLAY(display);
#endif

    auto try_x11 = [&]() -> std::unique_ptr<VirtKey> {
#ifdef ONBOARD_HAVE_X11
        if (x11_display)
            return create_virtkey_x11(display);
#endif
        return nullptr;
    };
    auto try_uinput = [&]() -> std::unique_ptr<VirtKey> {
#ifdef ONBOARD_HAVE_UINPUT
        return create_virtkey_uinput(display);
#else
        return nullptr;
#endif
    };

    std::unique_ptr<VirtKey> vk;
    switch (kind) {
    case KeySynthKind::XTest:
        vk = try_x11();
        break;
    case KeySynthKind::UInput:
        vk = try_uinput();
        break;
    default:
        // XTest only reaches X11 clients; on Wayland use uinput.
        if (wayland) {
            vk = try_uinput();
            if (!vk) {
                OB_WARN(LOG, "uinput unavailable, typing will only reach XWayland applications. "
                             "Install the udev rule (72-onboard-cpp-uinput.rules) to fix this.");
                vk = try_x11();
            }
        }
        else {
            vk = try_x11();
            if (!vk)
                vk = try_uinput();
        }
        break;
    }
    if (vk)
        OB_INFO(LOG, "using key-synth '", vk->name(), "'");
    else
        OB_ERROR(LOG, "no key synthesis backend available");
    return vk;
}

}  // namespace onboard
