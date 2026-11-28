// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Abstract view on the system keyboard mapping, used to label keycode keys
// with the characters of the active keyboard layout.

#pragma once

#include <cstdint>
#include <string>

namespace onboard {

struct SystemKeyboardLayout {
    std::string layout;   // e.g. "de"
    std::string variant;  // e.g. "nodeadkeys"
    std::string model;    // e.g. "pc105"
};

class Keymap {
public:
    virtual ~Keymap() = default;

    /// Display label for a hardware keycode (X11 numbering, evdev + 8) with
    /// the given modifier mask in the active layout group.
    virtual std::string label_from_keycode(int keycode, uint32_t mod_mask) const = 0;
    /// Keysym produced by keycode + modifiers in the active group, 0 if none.
    virtual uint32_t keysym_from_keycode(int keycode, uint32_t mod_mask) const = 0;
    virtual SystemKeyboardLayout system_layout() const = 0;
};

}  // namespace onboard
