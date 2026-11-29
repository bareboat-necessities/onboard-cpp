// Copyright © 2014, 2016-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "physical_keys.hpp"

#include "core/log.hpp"
#include "core/timer.hpp"
#include "key_synth.hpp"
#include "switch_device.hpp"

#include <fcntl.h>
#include <gdk/gdk.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <linux/input.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <map>

#ifdef ONBOARD_HAVE_X11
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <gdk/gdkx.h>
#endif

namespace onboard {

namespace {

constexpr std::string_view LOG = "PhysicalKeys";

/// For tests under Xvfb, where XTest is the only keyboard there is.
bool xtest_counts() { return std::getenv("ONBOARD_CPP_TEST_XTEST_IS_PHYSICAL") != nullptr; }

bool contains_nocase(const std::string& s, std::string_view part)
{
    return std::search(s.begin(), s.end(), part.begin(), part.end(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
           }) != s.end();
}

// ---------------------------------------------------------------------------
// X11: XInput 2 raw key events, on a connection of our own

#ifdef ONBOARD_HAVE_X11

class XiKeyMonitor final : public PhysicalKeyMonitor {
public:
    explicit XiKeyMonitor(Handler handler) : PhysicalKeyMonitor(std::move(handler)) {}

    ~XiKeyMonitor() override
    {
        if (watch_)
            g_source_remove(watch_);
        if (dpy_)
            XCloseDisplay(dpy_);
    }

    const char* backend() const override { return "XInput2"; }

    bool init(const char* display_name)
    {
        dpy_ = XOpenDisplay(display_name);
        if (!dpy_)
            return false;
        int event = 0, error = 0;
        if (!XQueryExtension(dpy_, "XInputExtension", &xi_opcode_, &event, &error))
            return false;
        int major = 2, minor = 2;  // raw events reach root regardless of grabs since 2.2
        if (XIQueryVersion(dpy_, &major, &minor) != Success || major < 2 || (major == 2 && minor < 1))
            return false;
        unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {};
        XISetMask(bits, XI_RawKeyPress);
        XISetMask(bits, XI_HierarchyChanged);
        XIEventMask mask{XIAllDevices, static_cast<int>(sizeof(bits)), bits};
        XISelectEvents(dpy_, DefaultRootWindow(dpy_), &mask, 1);
        update_devices();
        XFlush(dpy_);
        watch_ = g_unix_fd_add(ConnectionNumber(dpy_), G_IO_IN, &XiKeyMonitor::on_readable, this);
        return true;
    }

private:
    /// Keyboards attached to a master: XTest and our own uinput device aren't.
    void update_devices()
    {
        keyboards_.clear();
        int n = 0;
        XIDeviceInfo* info = XIQueryDevice(dpy_, XIAllDevices, &n);
        std::string names;
        for (int i = 0; i < n; ++i) {
            const std::string name = info[i].name ? info[i].name : "";
            if (info[i].use != XISlaveKeyboard || !info[i].enabled)
                continue;
            if (!is_physical_keyboard(name) && !(xtest_counts() && name.find("XTEST") != std::string::npos))
                continue;
            keyboards_[info[i].deviceid] = name;
            names += (names.empty() ? "'" : ", '") + name + "'";
        }
        if (info)
            XIFreeDeviceInfo(info);
        OB_INFO(LOG, "watching keyboards: ", names.empty() ? std::string("none") : names);
    }

    static gboolean on_readable(int, GIOCondition, gpointer data)
    {
        auto* self = static_cast<XiKeyMonitor*>(data);
        std::string pressed;
        while (XPending(self->dpy_)) {
            XEvent ev;
            XNextEvent(self->dpy_, &ev);
            XGenericEventCookie* cookie = &ev.xcookie;
            if (cookie->type != GenericEvent || cookie->extension != self->xi_opcode_ ||
                !XGetEventData(self->dpy_, cookie))
                continue;
            if (cookie->evtype == XI_RawKeyPress) {
                // Raw events come for the slave and its master: count the slave.
                const auto* raw = static_cast<const XIRawEvent*>(cookie->data);
                if (const auto it = self->keyboards_.find(raw->deviceid); it != self->keyboards_.end())
                    pressed = it->second;
            }
            else if (cookie->evtype == XI_HierarchyChanged) {
                self->update_devices();  // plugged in or out
            }
            XFreeEventData(self->dpy_, cookie);
        }
        if (!pressed.empty() && !self->is_ignored(pressed))
            self->handler_(pressed);  // last; may destroy us
        return G_SOURCE_CONTINUE;
    }

    Display* dpy_ = nullptr;
    int xi_opcode_ = 0;
    guint watch_ = 0;
    std::map<int, std::string> keyboards_;  // device id -> name
};

#endif  // ONBOARD_HAVE_X11

// ---------------------------------------------------------------------------
// evdev: the keyboards' event devices, read alongside the compositor

class EvdevKeyMonitor final : public PhysicalKeyMonitor {
public:
    explicit EvdevKeyMonitor(Handler handler) : PhysicalKeyMonitor(std::move(handler))
    {
        GFile* dir = g_file_new_for_path("/dev/input");
        dir_monitor_ = g_file_monitor_directory(dir, G_FILE_MONITOR_NONE, nullptr, nullptr);
        g_object_unref(dir);
        if (dir_monitor_)
            g_signal_connect(dir_monitor_, "changed",
                             G_CALLBACK(+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent, gpointer d) {
                                 // let udev set the permissions first
                                 auto* self = static_cast<EvdevKeyMonitor*>(d);
                                 self->rescan_timer_.start_once(1.0, [self] { self->rescan(); });
                             }),
                             this);
        rescan();
    }

    ~EvdevKeyMonitor() override
    {
        if (dir_monitor_) {
            g_signal_handlers_disconnect_by_data(dir_monitor_, this);
            g_object_unref(dir_monitor_);
        }
        for (auto& d : devices_)
            close_device(*d);
    }

    const char* backend() const override { return "evdev"; }

private:
    struct Device {
        EvdevKeyMonitor* self = nullptr;
        std::string name, node;
        int fd = -1;
        guint watch = 0;
    };

    void ignored_devices_changed() override { rescan(); }

    void rescan()
    {
        const auto infos = list_input_devices();
        std::vector<const InputDeviceInfo*> wanted;
        bool unreadable = false;
        for (const InputDeviceInfo& info : infos) {
            if (!info.has_keys || !is_physical_keyboard(info.name) || is_ignored(info.name) || is_ignored(info.id))
                continue;
            if (!info.readable) {
                unreadable = true;
                continue;
            }
            wanted.push_back(&info);
        }
        // close what's gone or ignored now
        std::erase_if(devices_, [&](const std::unique_ptr<Device>& d) {
            const bool keep = d->fd >= 0 && std::any_of(wanted.begin(), wanted.end(), [&](const InputDeviceInfo* i) {
                                  return i->event_node == d->node && i->name == d->name;
                              });
            if (!keep)
                close_device(*d);
            return !keep;
        });
        for (const InputDeviceInfo* info : wanted) {
            if (std::any_of(devices_.begin(), devices_.end(), [&](const auto& d) { return d->node == info->event_node; }))
                continue;
            const int fd = ::open(info->event_node.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) {
                unreadable = true;
                continue;
            }
            auto d = std::make_unique<Device>();
            d->self = this;
            d->name = info->name;
            d->node = info->event_node;
            d->fd = fd;
            d->watch = g_unix_fd_add(fd, static_cast<GIOCondition>(G_IO_IN | G_IO_ERR | G_IO_HUP),
                                     &EvdevKeyMonitor::on_readable, d.get());
            OB_INFO(LOG, "watching keyboard '", info->name, "' (", info->event_node, ")");
            devices_.push_back(std::move(d));
        }
        if (unreadable && devices_.empty() && !warned_) {
            warned_ = true;
            OB_WARN(LOG, "can't read the keyboards in /dev/input, so typing on them doesn't hide the "
                         "keyboard; add the user to the group 'input' and log in again");
        }
    }

    static void close_device(Device& d)
    {
        if (d.watch)
            g_source_remove(d.watch);
        d.watch = 0;
        if (d.fd >= 0)
            close(d.fd);
        d.fd = -1;
    }

    static gboolean on_readable(int fd, GIOCondition, gpointer data)
    {
        auto* d = static_cast<Device*>(data);
        EvdevKeyMonitor* self = d->self;
        bool pressed = false;
        input_event ev[32];
        for (;;) {
            const ssize_t n = read(fd, ev, sizeof(ev));
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                    OB_INFO(LOG, "keyboard '", d->name, "' is gone");
                    d->watch = 0;  // removed by returning G_SOURCE_REMOVE
                    close(d->fd);
                    d->fd = -1;    // dropped by the next rescan
                    self->rescan_timer_.start_once(1.0, [self] { self->rescan(); });
                    return G_SOURCE_REMOVE;
                }
                break;
            }
            for (std::size_t i = 0; i < static_cast<std::size_t>(n) / sizeof(input_event); ++i)
                // a key going down, not a mouse or joystick button
                if (ev[i].type == EV_KEY && ev[i].value == 1 && (ev[i].code < BTN_MISC || ev[i].code >= KEY_OK))
                    pressed = true;
        }
        if (pressed) {
            const std::string name = d->name;
            self->handler_(name);  // last; may destroy us
        }
        return G_SOURCE_CONTINUE;
    }

    std::vector<std::unique_ptr<Device>> devices_;
    GFileMonitor* dir_monitor_ = nullptr;
    Timer rescan_timer_;
    bool warned_ = false;
};

}  // namespace

std::vector<InputDeviceInfo> connected_keyboards()
{
    std::vector<InputDeviceInfo> out;
    for (InputDeviceInfo& d : list_input_devices()) {
        // virtual keyboards (uinput) have no physical location
        if (!d.is_keyboard || d.phys.empty() || !PhysicalKeyMonitor::is_physical_keyboard(d.name))
            continue;
        if (std::none_of(out.begin(), out.end(), [&](const InputDeviceInfo& o) { return o.hardware_id == d.hardware_id; }))
            out.push_back(std::move(d));
    }
    return out;
}

bool device_id_matches(const std::string& id, const std::string& name)
{
    return id == name || id.starts_with(name + " (");
}

InputDeviceWatcher::InputDeviceWatcher(std::function<void()> on_change)
    : on_change_(std::move(on_change)), settle_(std::make_unique<Timer>())
{
    // tests replace /proc/bus/input/devices with a file of their own
    const char* test_file = std::getenv("ONBOARD_CPP_TEST_INPUT_DEVICES");
    GFile* file = g_file_new_for_path(test_file ? test_file : "/dev/input");
    monitor_ = test_file ? g_file_monitor_file(file, G_FILE_MONITOR_NONE, nullptr, nullptr)
                         : g_file_monitor_directory(file, G_FILE_MONITOR_NONE, nullptr, nullptr);
    g_object_unref(file);
    if (!monitor_) {
        OB_INFO(LOG, "can't watch /dev/input: keyboards plugged in later aren't noticed");
        return;
    }
    g_signal_connect(monitor_, "changed", G_CALLBACK(+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent, gpointer d) {
                         // a device brings several nodes: once they're all there
                         auto* self = static_cast<InputDeviceWatcher*>(d);
                         self->settle_->start_once(0.5, [self] { self->on_change_(); });
                     }),
                     this);
}

InputDeviceWatcher::~InputDeviceWatcher()
{
    if (monitor_) {
        g_signal_handlers_disconnect_by_data(monitor_, this);
        g_object_unref(monitor_);
    }
}

bool PhysicalKeyMonitor::is_physical_keyboard(const std::string& name)
{
    if (name.find("XTEST") != std::string::npos || name.starts_with("Onboard"))
        return false;  // synthesized keys, ours or other programs'
    // buttons, and HDMI-CEC remotes (the Raspberry Pi's vc4-hdmi devices)
    for (std::string_view special : {"Power Button", "Sleep Button", "Lid Switch", "Video Bus", "pwr_button", "hdmi"})
        if (contains_nocase(name, special))
            return false;
    return true;
}

void PhysicalKeyMonitor::set_ignored_devices(std::vector<std::string> ids)
{
    if (ids == ignored_)
        return;
    ignored_ = std::move(ids);
    ignored_devices_changed();
}

bool PhysicalKeyMonitor::is_ignored(const std::string& name) const
{
    return std::any_of(ignored_.begin(), ignored_.end(),
                       [&](const std::string& id) { return device_id_matches(id, name); });
}

std::unique_ptr<PhysicalKeyMonitor> PhysicalKeyMonitor::create(Handler handler)
{
#ifdef ONBOARD_HAVE_X11
    // XWayland only sees keys for its own windows: X11 sessions only.
    GdkDisplay* display = gdk_display_get_default();
    if (!is_wayland_session() && display && GDK_IS_X11_DISPLAY(display)) {
        auto xi = std::make_unique<XiKeyMonitor>(handler);
        if (xi->init(DisplayString(GDK_DISPLAY_XDISPLAY(display))))
            return xi;
        OB_INFO(LOG, "XInput 2 unavailable, reading the keyboards through evdev");
    }
#endif
    return std::make_unique<EvdevKeyMonitor>(std::move(handler));
}

}  // namespace onboard
