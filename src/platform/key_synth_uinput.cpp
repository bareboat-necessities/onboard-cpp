// Copyright © 2016 marmuta <marmvta@gmail.com> (osk_uinput.c)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// uinput backend: a virtual evdev keyboard, works on Wayland compositors.
// Requires write access to /dev/uinput, see data/72-onboard-cpp-uinput.rules.

#include "key_synth.hpp"

#ifdef ONBOARD_HAVE_WAYLAND_VKBD
#include "wayland_vkbd.hpp"
#endif

#include "core/log.hpp"

#include <fcntl.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <chrono>
#include <thread>

namespace onboard {

namespace {

constexpr std::string_view LOG = "uinput";
constexpr const char* DEVICE_NAME = "Onboard-cpp on-screen keyboard";

struct ModKey {
    uint32_t bit;
    int evdev;
};
// CAPS and NUMLK toggle via their own keycodes and aren't held down.
constexpr ModKey MOD_KEYS[] = {
    {GDK_SHIFT_MASK, KEY_LEFTSHIFT}, {GDK_CONTROL_MASK, KEY_LEFTCTRL}, {GDK_MOD1_MASK, KEY_LEFTALT},
    {GDK_MOD4_MASK, KEY_LEFTMETA},   {GDK_MOD5_MASK, KEY_RIGHTALT},
};

class VirtKeyUInput final : public VirtKey {
public:
    explicit VirtKeyUInput(GdkDisplay* display) : keymap_(gdk_keymap_get_for_display(display)) {}

    ~VirtKeyUInput() override
    {
        if (fd_ >= 0) {
            ioctl(fd_, UI_DEV_DESTROY);
            close(fd_);
        }
    }

    bool init()
    {
        fd_ = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) {
            OB_WARN(LOG, "Failed to open /dev/uinput: ", std::strerror(errno), ". Write permission required.");
            return false;
        }
        if (ioctl(fd_, UI_SET_EVBIT, EV_KEY) < 0 || ioctl(fd_, UI_SET_EVBIT, EV_SYN) < 0) {
            OB_WARN(LOG, "UI_SET_EVBIT failed: ", std::strerror(errno));
            return false;
        }
        for (int code = 1; code < 256; ++code)
            ioctl(fd_, UI_SET_KEYBIT, code);

        uinput_setup setup{};
        setup.id.bustype = BUS_VIRTUAL;
        setup.id.vendor = 0x1;
        setup.id.product = 0x1;
        setup.id.version = 1;
        std::strncpy(setup.name, DEVICE_NAME, UINPUT_MAX_NAME_SIZE - 1);
        if (ioctl(fd_, UI_DEV_SETUP, &setup) < 0) {
            // kernels < 4.5: legacy setup through write()
            uinput_user_dev dev{};
            std::strncpy(dev.name, DEVICE_NAME, UINPUT_MAX_NAME_SIZE - 1);
            dev.id = setup.id;
            if (write(fd_, &dev, sizeof(dev)) != static_cast<ssize_t>(sizeof(dev))) {
                OB_WARN(LOG, "uinput device setup failed: ", std::strerror(errno));
                return false;
            }
        }
        if (ioctl(fd_, UI_DEV_CREATE) < 0) {
            OB_WARN(LOG, "UI_DEV_CREATE failed: ", std::strerror(errno));
            return false;
        }
        // Give the compositor a moment to pick up the new device.
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return true;
    }

    const char* name() const override { return "uinput"; }

    void press_keycode(int keycode) override { key(keycode, true); }
    void release_keycode(int keycode) override { key(keycode, false); }

    std::pair<int, uint32_t> keycode_from_keysym(uint32_t keysym) override
    {
        auto r = keycode_from_keysym_gdk(keymap_, keysym, 0);
#ifdef ONBOARD_HAVE_WAYLAND_VKBD
        // Not in the system keymap (emoji, foreign letters): type it with
        // the Wayland virtual keyboard and its own keymap instead.
        if (!r.first && keysym) {
            if (!vkbd_tried_) {
                vkbd_tried_ = true;
                vkbd_ = WaylandVirtualKeyboard::create();
            }
            if (vkbd_) {
                const int slot = vkbd_->slot_for_keysym(keysym);
                if (slot >= 0)
                    return {VKBD_KEYCODE | slot, 0};
            }
        }
#endif
        return r;
    }

    uint32_t keysym_from_unicode(char32_t ch) const override { return gdk_unicode_to_keyval(ch); }

    void lock_mod(uint32_t mask) override { set_mods(mask, true); }
    void unlock_mod(uint32_t mask) override { set_mods(mask, false); }

private:
    static constexpr int VKBD_KEYCODE = 0x100000;  // marks virtual keyboard slots

    void key(int keycode, bool press)
    {
#ifdef ONBOARD_HAVE_WAYLAND_VKBD
        if (keycode & VKBD_KEYCODE) {
            if (vkbd_)
                vkbd_->key(keycode & ~VKBD_KEYCODE, press);
            return;
        }
#endif
        send(keycode - 8, press);
    }

    void set_mods(uint32_t mask, bool press)
    {
        for (const ModKey& m : MOD_KEYS)
            if (mask & m.bit)
                send(m.evdev, press);
    }

    void emit(int type, int code, int value)
    {
        input_event ev{};
        ev.type = static_cast<__u16>(type);
        ev.code = static_cast<__u16>(code);
        ev.value = value;
        if (write(fd_, &ev, sizeof(ev)) < 0)
            OB_WARN(LOG, "write failed: ", std::strerror(errno));
    }

    void send(int code, bool press)
    {
        if (fd_ < 0 || code <= 0 || code >= 256)
            return;
        emit(EV_KEY, code, press ? 1 : 0);
        emit(EV_SYN, SYN_REPORT, 0);
    }

    GdkKeymap* keymap_;
#ifdef ONBOARD_HAVE_WAYLAND_VKBD
    std::unique_ptr<WaylandVirtualKeyboard> vkbd_;  // created on first need
    bool vkbd_tried_ = false;
#endif
    int fd_ = -1;
};

}  // namespace

std::unique_ptr<VirtKey> create_virtkey_uinput(GdkDisplay* display)
{
    auto vk = std::make_unique<VirtKeyUInput>(display);
    if (!vk->init())
        return nullptr;
    return vk;
}

}  // namespace onboard
