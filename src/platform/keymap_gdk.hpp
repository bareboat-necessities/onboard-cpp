// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Keymap implementation on top of GdkKeymap; works on X11 and Wayland.

#pragma once

#include "core/keymap.hpp"

#include <gdk/gdk.h>

#include <string>

namespace onboard {

/// Display label for a keysym, port of virtkey_get_label_from_keysym().
std::string label_from_keysym(uint32_t keysym);

class GdkKeymapAdapter final : public Keymap {
public:
    explicit GdkKeymapAdapter(GdkDisplay* display);

    std::string label_from_keycode(int keycode, uint32_t mod_mask) const override;
    uint32_t keysym_from_keycode(int keycode, uint32_t mod_mask) const override;
    SystemKeyboardLayout system_layout() const override;

    /// Active layout group (X11 only; 0 elsewhere).
    int current_group() const;
    /// Current modifier state of the core keyboard.
    uint32_t modifier_state() const;
    GdkKeymap* gdk_keymap() const { return keymap_; }

    /// Fingerprint of everything the layout depends on: the active group,
    /// the system layout and the keysyms of the regular keycodes. X11 emits
    /// keys-changed for unrelated reasons (XTest device switches, keysym
    /// remapping on spare keycodes), so reload only when this changes.
    std::string signature() const;

private:
    GdkDisplay* display_;
    GdkKeymap* keymap_;
};

/// Keyboard layout configured for Wayland sessions, from XKB_DEFAULT_*
/// variables, labwc's environment file or /etc/default/keyboard.
SystemKeyboardLayout wayland_system_layout();

}  // namespace onboard
