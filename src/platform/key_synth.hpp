// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Key synthesis backends (port of Onboard's osk.Virtkey):
//   XTest  - X11 sessions (and XWayland clients)
//   uinput - Wayland sessions, via a virtual evdev keyboard

#pragma once

#include "core/config.hpp"
#include "core/keyboard.hpp"

#include <gdk/gdk.h>

#include <memory>
#include <string>

namespace onboard {

/// Create the best available backend. Returns nullptr if none works.
std::unique_ptr<VirtKey> create_virtkey(GdkDisplay* display, KeySynthKind kind);

/// True if this is a Wayland session (regardless of the GDK backend).
bool is_wayland_session();

#ifdef ONBOARD_HAVE_X11
std::unique_ptr<VirtKey> create_virtkey_x11(GdkDisplay* display);
#endif
#ifdef ONBOARD_HAVE_UINPUT
std::unique_ptr<VirtKey> create_virtkey_uinput(GdkDisplay* display);
#endif

/// Look up keycode + modifiers for keysym with GdkKeymap by probing the
/// usual shift levels (shared by backends that can't remap keys).
std::pair<int, uint32_t> keycode_from_keysym_gdk(GdkKeymap* keymap, uint32_t keysym, int group);

}  // namespace onboard
