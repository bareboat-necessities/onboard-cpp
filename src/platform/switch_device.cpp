// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "switch_device.hpp"

#include "core/log.hpp"

#include <fcntl.h>
#include <glib-unix.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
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

namespace {

/// Button codes a switch may send: misc (BTN_0...), mouse, joystick,
/// gamepad; not the digitizer's BTN_TOUCH and tools.
bool is_switch_button(int code)
{
    return code >= BTN_MISC && code < BTN_DIGI;
}

bool any_bit(const std::string& bitmap, int first, int last)
{
    for (int bit = first; bit < last; ++bit)
        if (bitmap_test(bitmap, bit))
            return true;
    return false;
}

}  // namespace

std::vector<InputDeviceInfo> list_input_devices()
{
    // for tests: another file in the same format
    const char* file = std::getenv("ONBOARD_CPP_TEST_INPUT_DEVICES");
    std::ifstream in(file ? file : "/proc/bus/input/devices");
    return parse_input_devices(in);
}

std::vector<InputDeviceInfo> parse_input_devices(std::istream& in)
{
    std::vector<InputDeviceInfo> out;
    std::string line;
    InputDeviceInfo dev;
    std::string key_bits, vendor, product;
    auto flush = [&] {
        if (!dev.name.empty() && !dev.event_node.empty()) {
            std::string name = dev.name;
            std::replace(name.begin(), name.end(), ' ', '_');
            dev.hardware_id = vendor + ":" + product + ":" + name;
            dev.is_keyboard = bitmap_test(key_bits, KEY_A) && bitmap_test(key_bits, KEY_Z) &&
                              bitmap_test(key_bits, KEY_SPACE);
            dev.is_mouse = bitmap_test(key_bits, BTN_LEFT);
            dev.has_buttons = any_bit(key_bits, BTN_MISC, BTN_DIGI);
            dev.has_keys = bitmap_test(key_bits, KEY_SPACE) || bitmap_test(key_bits, KEY_ENTER) ||
                           bitmap_test(key_bits, KEY_A) || bitmap_test(key_bits, KEY_F1);
            dev.readable = access(dev.event_node.c_str(), R_OK) == 0;
            if (dev.has_buttons || dev.has_keys)
                out.push_back(dev);
        }
        dev = InputDeviceInfo{};
        key_bits.clear();
        vendor.clear();
        product.clear();
    };
    while (std::getline(in, line)) {
        if (line.empty()) {
            flush();
            continue;
        }
        if (line.starts_with("I: ")) {  // I: Bus=0003 Vendor=046d Product=c52b Version=0111
            std::istringstream is(line.substr(3));
            std::string field;
            while (is >> field) {
                if (field.starts_with("Vendor="))
                    vendor = field.substr(7);
                else if (field.starts_with("Product="))
                    product = field.substr(8);
            }
        }
        else if (line.starts_with("N: Name=")) {
            dev.name = line.substr(8);
            if (dev.name.size() >= 2 && dev.name.front() == '"' && dev.name.back() == '"')
                dev.name = dev.name.substr(1, dev.name.size() - 2);
        }
        else if (line.starts_with("P: Phys=")) {
            dev.phys = line.substr(8);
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

    // Identical switches have the same name: tell them apart by where
    // they're plugged in (stable across reboots), else by the event node.
    auto count = [&](auto member, const std::string& value) {
        return std::count_if(out.begin(), out.end(), [&](const InputDeviceInfo& d) { return d.*member == value; });
    };
    for (InputDeviceInfo& d : out)
        d.id = count(&InputDeviceInfo::name, d.name) > 1 && !d.phys.empty() ? d.name + " (" + d.phys + ")" : d.name;
    for (InputDeviceInfo& d : out)
        if (count(&InputDeviceInfo::id, d.id) > 1)
            d.id = d.name + " (" + d.event_node + ")";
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
    default: return is_switch_button(code) ? 10 + (code - BTN_MISC) : 0;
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

std::unique_ptr<SwitchDevice> SwitchDevice::open(const std::string& id, bool detach, Handler handler, bool quiet)
{
    const auto devices = list_input_devices();
    auto it = std::find_if(devices.begin(), devices.end(), [&](const InputDeviceInfo& d) { return d.id == id; });
    if (it == devices.end())  // settings from before ids, or of Onboard
        it = std::find_if(devices.begin(), devices.end(), [&](const InputDeviceInfo& d) { return d.name == id; });
    if (it == devices.end()) {
        if (quiet)
            OB_DEBUG(LOG, "switch device '", id, "' not found");
        else
            OB_WARN(LOG, "switch device '", id, "' not found");
        return nullptr;
    }
    const InputDeviceInfo& info = *it;
    const int fd = ::open(info.event_node.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        OB_WARN(LOG, "can't open switch device '", id, "' (", info.event_node, "): ", std::strerror(errno),
                "; is the user in the group 'input'?");
        return nullptr;
    }
    if (detach && ioctl(fd, EVIOCGRAB, 1) != 0) {
        const int err = errno;
        if (!quiet)
            OB_WARN(LOG, "can't detach '", id, "': ", std::strerror(err),
                    err == EBUSY ? " (another program holds it)" : "", "; not using it");
        close(fd);
        return nullptr;
    }
    std::unique_ptr<SwitchDevice> dev(new SwitchDevice());
    dev->id_ = id;
    dev->has_buttons_ = info.has_buttons;
    dev->detached_ = detach;
    dev->fd_ = fd;
    dev->handler_ = std::move(handler);
    dev->watch_ = g_unix_fd_add(fd, static_cast<GIOCondition>(G_IO_IN | G_IO_ERR | G_IO_HUP),
                                reinterpret_cast<GUnixFDSourceFunc>(&SwitchDevice::on_readable), dev.get());
    OB_INFO(LOG, "scanning with switch device '", id, "' (", info.event_node, ")", detach ? ", detached" : "");
    return dev;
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
                OB_WARN(LOG, "switch device '", self->id_, "' is gone");
                self->watch_ = 0;
                if (self->on_gone)  // may destroy self: last
                    g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer d) -> gboolean {
                        auto* gone = static_cast<std::function<void()>*>(d);
                        (*gone)();
                        return G_SOURCE_REMOVE;
                    }, new std::function<void()>(self->on_gone),
                    +[](gpointer d) { delete static_cast<std::function<void()>*>(d); });
                return G_SOURCE_REMOVE;
            }
            return G_SOURCE_CONTINUE;
        }
        for (std::size_t i = 0; i < static_cast<std::size_t>(n) / sizeof(input_event); ++i) {
            if (ev[i].type != EV_KEY || ev[i].value == 2)
                continue;  // no auto-repeat
            const bool pressed = ev[i].value == 1;
            const int code = ev[i].code;
            if (const int button = x_button_from_evdev(code))
                self->handler_(button, pressed, true);
            else
                self->handler_(code + 8, pressed, false);  // X keycode
        }
    }
}

}  // namespace onboard
