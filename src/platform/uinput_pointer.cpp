// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Virtual absolute pointer through /dev/uinput. With ABS_X/ABS_Y and mouse
// buttons (no BTN_TOUCH/BTN_TOOL_*) udev tags it as a mouse and libinput
// reports absolute pointer motion, which compositors map onto the whole
// output layout, like a VM "tablet" mouse.

#include "click_sim.hpp"

#include "core/log.hpp"

#include <fcntl.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace onboard {

namespace {

constexpr std::string_view LOG = "UInputPointer";
constexpr const char* DEVICE_NAME = "Onboard-cpp virtual pointer";  // see the udev rule

class UInputPointer final : public PointerInjector {
public:
    UInputPointer(int width, int height) : width_(std::max(1, width)), height_(std::max(1, height)) {}

    ~UInputPointer() override
    {
        if (fd_ >= 0) {
            ioctl(fd_, UI_DEV_DESTROY);
            close(fd_);
        }
    }

    bool open_device()
    {
        fd_ = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) {
            OB_WARN(LOG, "can't open /dev/uinput: ", std::strerror(errno));
            return false;
        }
        bool ok = ioctl(fd_, UI_SET_EVBIT, EV_KEY) >= 0 && ioctl(fd_, UI_SET_EVBIT, EV_ABS) >= 0 &&
                  ioctl(fd_, UI_SET_EVBIT, EV_SYN) >= 0;
        for (int b : {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE})
            ok = ok && ioctl(fd_, UI_SET_KEYBIT, b) >= 0;
        ok = ok && setup_axis(ABS_X, width_) && setup_axis(ABS_Y, height_);

        uinput_setup setup{};
        setup.id.bustype = BUS_VIRTUAL;
        setup.id.vendor = 0x1;   // same as the virtual keyboard
        setup.id.product = 0x2;  // keyboard: 0x1
        std::strncpy(setup.name, DEVICE_NAME, UINPUT_MAX_NAME_SIZE - 1);
        ok = ok && ioctl(fd_, UI_DEV_SETUP, &setup) >= 0 && ioctl(fd_, UI_DEV_CREATE) >= 0;
        if (!ok) {
            OB_WARN(LOG, "creating the virtual pointer failed: ", std::strerror(errno));
            close(fd_);
            fd_ = -1;
            return false;
        }
        OB_INFO(LOG, "virtual pointer for ", width_, "x", height_, " created");
        return true;
    }

    void move_to(int x, int y) override
    {
        emit(EV_ABS, ABS_X, std::clamp(x, 0, width_ - 1));
        emit(EV_ABS, ABS_Y, std::clamp(y, 0, height_ - 1));
        emit(EV_SYN, SYN_REPORT, 0);
    }

    void button(int button, bool press) override
    {
        const int code = button == 3 ? BTN_RIGHT : button == 2 ? BTN_MIDDLE : BTN_LEFT;
        emit(EV_KEY, code, press ? 1 : 0);
        emit(EV_SYN, SYN_REPORT, 0);
    }

private:
    bool setup_axis(int code, int size)
    {
        uinput_abs_setup abs{};
        abs.code = static_cast<__u16>(code);
        abs.absinfo.minimum = 0;
        abs.absinfo.maximum = size - 1;
        return ioctl(fd_, UI_SET_ABSBIT, code) >= 0 && ioctl(fd_, UI_ABS_SETUP, &abs) >= 0;
    }

    void emit(int type, int code, int value)
    {
        if (fd_ < 0)
            return;
        input_event ev{};
        ev.type = static_cast<__u16>(type);
        ev.code = static_cast<__u16>(code);
        ev.value = value;
        if (write(fd_, &ev, sizeof ev) != static_cast<ssize_t>(sizeof ev))
            OB_WARN(LOG, "write failed: ", std::strerror(errno));
    }

    int width_, height_;
    int fd_ = -1;
};

}  // namespace

std::unique_ptr<PointerInjector> create_uinput_pointer(int width, int height)
{
    auto p = std::make_unique<UInputPointer>(width, height);
    if (!p->open_device())
        return nullptr;
    return p;
}

}  // namespace onboard
