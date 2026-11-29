// Copyright © 2014, 2016-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Notices key presses on physical keyboards, for hiding the keyboard while
// a real one is in use (Onboard's GlobalKeyListener). Keys typed by
// onboard-cpp itself (XTest, its uinput device) don't count.
//
// X11: XInput 2 raw key events, no permissions needed. Wayland has no
// global key events for clients: there the keyboards are read through
// evdev, which needs read access to /dev/input (the group "input", which
// Raspberry Pi OS gives its first user). Only the fact that a key went
// down is used; which key it was is not looked at.

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace onboard {

class PhysicalKeyMonitor {
public:
    /// Called on a key press, with the name of the keyboard.
    using Handler = std::function<void(const std::string& device)>;

    /// nullptr if there's no way to watch keyboards in this session.
    static std::unique_ptr<PhysicalKeyMonitor> create(Handler handler);

    virtual ~PhysicalKeyMonitor() = default;
    PhysicalKeyMonitor(const PhysicalKeyMonitor&) = delete;
    PhysicalKeyMonitor& operator=(const PhysicalKeyMonitor&) = delete;

    /// "XInput2" or "evdev".
    virtual const char* backend() const = 0;

    /// Keyboards whose keys don't count, by name or switch device id
    /// (e.g. a keyboard used as switch for scanning).
    void set_ignored_devices(std::vector<std::string> ids);

    /// Names of virtual and special keyboards that never count: XTest,
    /// onboard-cpp's own uinput devices, power and lid buttons.
    static bool is_physical_keyboard(const std::string& name);

protected:
    explicit PhysicalKeyMonitor(Handler handler) : handler_(std::move(handler)) {}
    bool is_ignored(const std::string& name) const;
    virtual void ignored_devices_changed() {}

    Handler handler_;
    std::vector<std::string> ignored_;
};

}  // namespace onboard
