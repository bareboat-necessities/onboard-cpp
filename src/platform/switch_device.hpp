// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Switch input devices for scanning, read with evdev. Works on X11 and
// Wayland alike; reading needs access to /dev/input (group "input").
// "Detaching" a device grabs it exclusively, so its events don't reach
// other applications (Onboard's device-detach).

#pragma once

#include <functional>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

namespace onboard {

struct InputDeviceInfo {
    std::string id;           // the name, made unique with the physical location if needed
    std::string name;
    std::string phys;         // e.g. usb-0000:01:00.0-1.3/input0
    std::string event_node;   // /dev/input/eventN
    std::string hardware_id;  // vendor:product:name, e.g. 046d:c52b:Logitech_K400 (Onboard's style)
    bool has_buttons = false; // mouse, joystick or generic buttons (BTN_*): sends buttons
    bool is_mouse = false;
    bool has_keys = false;
    bool is_keyboard = false; // letters and space: a keyboard to type on, not a remote or a power button
    bool readable = false;
};

/// Input devices with buttons or keys, from /proc/bus/input/devices.
std::vector<InputDeviceInfo> list_input_devices();
/// The same from text in the format of /proc/bus/input/devices.
std::vector<InputDeviceInfo> parse_input_devices(std::istream& in);

/// evdev BTN_* -> X button number (BTN_LEFT -> 1, BTN_RIGHT -> 3, ...);
/// other buttons get distinct numbers from 10 up. 0 for codes that aren't
/// buttons.
int x_button_from_evdev(int code);

class SwitchDevice {
public:
    /// is_button: detail is an X button number, else an X keycode
    using Handler = std::function<void(int detail, bool pressed, bool is_button)>;

    ~SwitchDevice();
    SwitchDevice(const SwitchDevice&) = delete;
    SwitchDevice& operator=(const SwitchDevice&) = delete;

    /// The device with this id (or, from older settings, this name).
    /// nullptr if it isn't there, can't be opened or, with 'detach', can't
    /// be grabbed: then its events would reach the desktop too.
    /// 'quiet': looking again for a missing device, don't log it each time.
    static std::unique_ptr<SwitchDevice> open(const std::string& id, bool detach, Handler handler,
                                              bool quiet = false);
    const std::string& id() const { return id_; }
    bool has_buttons() const { return has_buttons_; }
    bool detached() const { return detached_; }
    /// False once the device was unplugged.
    bool is_connected() const { return watch_ != 0; }
    /// Called when the device goes away (after is_connected() turned false).
    std::function<void()> on_gone;

private:
    SwitchDevice() = default;
    static int on_readable(int fd, unsigned condition, void* self);

    std::string id_;
    bool has_buttons_ = false;
    bool detached_ = false;
    int fd_ = -1;
    unsigned watch_ = 0;
    Handler handler_;
};

}  // namespace onboard
