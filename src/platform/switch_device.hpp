// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Switch input devices for scanning, read with evdev. Works on X11 and
// Wayland alike; reading needs access to /dev/input (group "input").
// "Detaching" a device grabs it exclusively, so its events don't reach
// other applications (Onboard's device-detach).

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace onboard {

struct InputDeviceInfo {
    std::string name;
    std::string event_node;  // /dev/input/eventN
    bool is_pointer = false;  // has mouse buttons
    bool has_keys = false;
    bool readable = false;
};

/// Input devices with buttons or keys, from /proc/bus/input/devices.
std::vector<InputDeviceInfo> list_input_devices();

/// evdev BTN_* -> X button number (BTN_LEFT -> 1, BTN_RIGHT -> 3, ...).
int x_button_from_evdev(int code);

class SwitchDevice {
public:
    /// is_button: detail is an X button number, else an X keycode
    using Handler = std::function<void(int detail, bool pressed, bool is_button)>;

    ~SwitchDevice();
    SwitchDevice(const SwitchDevice&) = delete;
    SwitchDevice& operator=(const SwitchDevice&) = delete;

    /// nullptr if the device doesn't exist or can't be opened.
    static std::unique_ptr<SwitchDevice> open(const std::string& name, bool detach, Handler handler);
    const std::string& name() const { return name_; }
    bool is_pointer() const { return is_pointer_; }

private:
    SwitchDevice() = default;
    static int on_readable(int fd, unsigned condition, void* self);

    std::string name_;
    bool is_pointer_ = false;
    int fd_ = -1;
    unsigned watch_ = 0;
    Handler handler_;
};

}  // namespace onboard
