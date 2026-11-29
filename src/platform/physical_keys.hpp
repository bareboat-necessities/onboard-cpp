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

#include "switch_device.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

typedef struct _GFileMonitor GFileMonitor;

namespace onboard {

class Timer;

/// Keyboards to type on that are plugged in (Onboard's keyboard device
/// detection): real ones with letters, not remotes, HDMI-CEC, power buttons
/// or virtual devices; one entry per hardware id. Needs no permissions.
std::vector<InputDeviceInfo> connected_keyboards();

/// A switch device id ("name", or "name (phys)" for identical devices)
/// denotes a device of this name.
bool device_id_matches(const std::string& id, const std::string& name);

/// Calls back when input devices are plugged in or out (watches /dev/input;
/// needs no permissions).
class InputDeviceWatcher {
public:
    explicit InputDeviceWatcher(std::function<void()> on_change);
    ~InputDeviceWatcher();
    InputDeviceWatcher(const InputDeviceWatcher&) = delete;
    InputDeviceWatcher& operator=(const InputDeviceWatcher&) = delete;

private:
    std::function<void()> on_change_;
    GFileMonitor* monitor_ = nullptr;
    std::unique_ptr<Timer> settle_;
};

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
