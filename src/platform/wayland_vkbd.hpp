// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Wayland virtual keyboard (zwp_virtual_keyboard_v1, supported by wlroots
// compositors such as labwc, wayfire and sway). The uinput keyboard can
// only type what the system keymap contains; for everything else (emoji,
// accented letters of other languages, symbols) this keyboard uploads its
// own small keymap with exactly those keysyms, like wtype does.

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

struct wl_display;
struct wl_registry;
struct wl_seat;

namespace onboard {

class WaylandVirtualKeyboard {
public:
    /// nullptr without a Wayland session or virtual keyboard support.
    static std::unique_ptr<WaylandVirtualKeyboard> create();
    ~WaylandVirtualKeyboard();
    WaylandVirtualKeyboard(const WaylandVirtualKeyboard&) = delete;
    WaylandVirtualKeyboard& operator=(const WaylandVirtualKeyboard&) = delete;

    /// Slot (>= 0) for typing keysym, adding it to the keymap if needed;
    /// -1 when the keymap is full.
    int slot_for_keysym(uint32_t keysym);
    void key(int slot, bool press);

private:
    WaylandVirtualKeyboard() = default;
    bool connect();
    bool upload_keymap();

    static void on_global(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version);
    static void on_global_remove(void*, wl_registry*, uint32_t) {}

    wl_display* display_ = nullptr;
    wl_registry* registry_ = nullptr;
    wl_seat* seat_ = nullptr;
    void* manager_ = nullptr;   // zwp_virtual_keyboard_manager_v1
    void* keyboard_ = nullptr;  // zwp_virtual_keyboard_v1
    std::vector<uint32_t> keysyms_;
    bool keymap_dirty_ = true;
};

}  // namespace onboard
