// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "switch_device.hpp"

#include "core/log.hpp"

#include <fcntl.h>
#include <glib-unix.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>

namespace onboard {

namespace {
constexpr std::string_view LOG = "SwitchDevice";

/// Bit n of a hex bitmap like "7fff 0 0 ffffffff" (most significant word first).
bool bitmap_test(const std::string& bitmap, int bit)
{
    std::vector<unsigned long> words;
    std::istringstream in(bitmap);
    std::string w;
    while (in >> w)
        words.push_back(std::stoul(w, nullptr, 16));
    const int bits = static_cast<int>(sizeof(unsigned long) * 8);
    const std::size_t index = static_cast<std::size_t>(bit / bits);
    if (index >= words.size())
        return false;
    return (words[words.size() - 1 - index] >> (bit % bits)) & 1;
}
}  // namespace

std::vector<InputDeviceInfo> list_input_devices()
{
    std::vector<InputDeviceInfo> out;
    std::ifstream in("/proc/bus/input/devices");
    std::string line;
    InputDeviceInfo dev;
    std::string key_bits;
    auto flush = [&] {
        if (!dev.name.empty() && !dev.event_node.empty()) {
            dev.is_pointer = bitmap_test(key_bits, BTN_LEFT) || bitmap_test(key_bits, BTN_MOUSE);
            dev.has_keys = bitmap_test(key_bits, KEY_SPACE) || bitmap_test(key_bits, KEY_ENTER) ||
                           bitmap_test(key_bits, KEY_A) || bitmap_test(key_bits, KEY_F1);
            dev.readable = access(dev.event_node.c_str(), R_OK) == 0;
            if (dev.is_pointer || dev.has_keys)
                out.push_back(dev);
        }
        dev = InputDeviceInfo{};
        key_bits.clear();
    };
    while (std::getline(in, line)) {
        if (line.empty()) {
            flush();
            continue;
        }
        if (line.starts_with("N: Name=")) {
            dev.name = line.substr(8);
            if (dev.name.size() >= 2 && dev.name.front() == '"' && dev.name.back() == '"')
                dev.name = dev.name.substr(1, dev.name.size() - 2);
        }
        else if (line.starts_with("H: Handlers=")) {
            std::istringstream hs(line.substr(12));
            std::string h;
            while (hs >> h)
                if (h.starts_with("event"))
                    dev.event_node = "/dev/input/" + h;
        }
        else if (line.starts_with("B: KEY=")) {
            key_bits = line.substr(7);
        }
    }
    flush();
    // our own virtual devices aren't switches
    std::erase_if(out, [](const InputDeviceInfo& d) { return d.name.find("Onboard") != std::string::npos; });
    return out;
}

int x_button_from_evdev(int code)
{
    switch (code) {
    case BTN_LEFT: return 1;
    case BTN_MIDDLE: return 2;
    case BTN_RIGHT: return 3;
    case BTN_SIDE: return 8;
    case BTN_EXTRA: return 9;
    default: return code >= BTN_MISC && code < KEY_OK ? 10 + (code - BTN_MISC) % 32 : 0;
    }
}

SwitchDevice::~SwitchDevice()
{
    if (watch_)
        g_source_remove(watch_);
    if (fd_ >= 0) {
        ioctl(fd_, EVIOCGRAB, 0);
        close(fd_);
    }
}

std::unique_ptr<SwitchDevice> SwitchDevice::open(const std::string& name, bool detach, Handler handler)
{
    for (const InputDeviceInfo& info : list_input_devices()) {
        if (info.name != name)
            continue;
        const int fd = ::open(info.event_node.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            OB_WARN(LOG, "can't open switch device '", name, "' (", info.event_node, "): ", std::strerror(errno),
                    "; is the user in the group 'input'?");
            return nullptr;
        }
        std::unique_ptr<SwitchDevice> dev(new SwitchDevice());
        dev->name_ = name;
        dev->is_pointer_ = info.is_pointer;
        dev->fd_ = fd;
        dev->handler_ = std::move(handler);
        if (detach && ioctl(fd, EVIOCGRAB, 1) != 0)
            OB_WARN(LOG, "can't detach '", name, "': ", std::strerror(errno));
        dev->watch_ = g_unix_fd_add(fd, G_IO_IN, reinterpret_cast<GUnixFDSourceFunc>(&SwitchDevice::on_readable),
                                    dev.get());
        OB_INFO(LOG, "scanning with switch device '", name, "'", detach ? " (detached)" : "");
        return dev;
    }
    OB_WARN(LOG, "switch device '", name, "' not found");
    return nullptr;
}

int SwitchDevice::on_readable(int fd, unsigned, void* data)
{
    auto* self = static_cast<SwitchDevice*>(data);
    input_event ev[32];
    for (;;) {
        const ssize_t n = read(fd, ev, sizeof(ev));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                OB_WARN(LOG, "switch device '", self->name_, "' is gone");
                self->watch_ = 0;
                return G_SOURCE_REMOVE;
            }
            return G_SOURCE_CONTINUE;
        }
        for (std::size_t i = 0; i < static_cast<std::size_t>(n) / sizeof(input_event); ++i) {
            if (ev[i].type != EV_KEY || ev[i].value == 2)
                continue;  // no auto-repeat
            const bool pressed = ev[i].value == 1;
            const int code = ev[i].code;
            if (const int button = x_button_from_evdev(code); button && code >= BTN_MISC && code < KEY_OK)
                self->handler_(button, pressed, true);
            else
                self->handler_(code + 8, pressed, false);  // X keycode
        }
    }
}

}  // namespace onboard
