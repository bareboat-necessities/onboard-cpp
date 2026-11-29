// Copyright © 2012-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Port of Onboard's CSButtonMapper/osk_click_mapper.c convert_primary_click:
// a passive, synchronous grab of button 1 on the root window intercepts the
// next primary click. Clicks inside the exclusion rectangles are replayed
// unchanged; others are consumed and, on release, replaced by the requested
// click through XTest.

#include "click_sim.hpp"

#include "core/log.hpp"
#include "core/timer.hpp"

#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>

#include <array>
#include <cmath>

namespace onboard {

namespace {

constexpr std::string_view LOG = "ClickSimX11";
constexpr double MAX_GRAB_DURATION = 15.0;  // s; a stuck grab blocks all clicks
constexpr double MIN_DRAG_VELOCITY = 60.0;  // px/s; slower counts as stopped
constexpr gint64 DRAG_END_DELAY = 1000;     // ms below MIN_DRAG_VELOCITY ends a drag

class ClickSimX11 final : public ClickSimulator {
public:
    ClickSimX11(GdkDisplay* display, ExclusionRects exclusion)
        : gdk_display_(display), dpy_(GDK_DISPLAY_XDISPLAY(display)), exclusion_(std::move(exclusion))
    {
    }

    ~ClickSimX11() override { stop(true); }

    const char* name() const override { return "X11 button grab"; }
    bool supports(int, ClickType) const override { return true; }
    int button() const override { return button_; }
    ClickType click_type() const override { return type_; }

    void map_primary_click(int button, ClickType type) override
    {
        stop(true);
        if (button == PRIMARY_BUTTON && type == ClickType::Single)
            return;  // cancelled

        modifier_ = modifier_state();
        if (!grab()) {
            OB_WARN(LOG, "failed to grab the primary button");
            ungrab();
            return;
        }
        button_ = button;
        type_ = type;
        gdk_window_add_filter(nullptr, &ClickSimX11::filter, this);
        filter_installed_ = true;
        grab_timer_.start_once(MAX_GRAB_DURATION, [this] {
            OB_INFO(LOG, "click mapping timed out");
            finish(true);
        });
    }

    bool click_primary() override
    {
        // through the server like a real click, so a mapping applies
        XTestFakeButtonEvent(dpy_, PRIMARY_BUTTON, True, CurrentTime);
        XTestFakeButtonEvent(dpy_, PRIMARY_BUTTON, False, CurrentTime);
        XFlush(dpy_);
        return true;
    }

    void modifiers_changed() override
    {
        // The passive grab matches one modifier combination: follow the
        // state, e.g. Shift latched on the keyboard after arming.
        if (!grabbed_)
            return;
        const unsigned m = modifier_state();
        if (m == modifier_)
            return;
        ungrab();
        modifier_ = m;
        if (!grab()) {
            OB_WARN(LOG, "failed to grab the primary button");
            finish(false);
        }
    }

private:
    static constexpr std::array<unsigned, 4> IGNORED_MODS{0, LockMask, Mod2Mask, LockMask | Mod2Mask};

    unsigned modifier_state() const
    {
        Window root, child;
        int x, y, rx, ry;
        unsigned mask = 0;
        XQueryPointer(dpy_, DefaultRootWindow(dpy_), &root, &child, &rx, &ry, &x, &y, &mask);
        return mask & 0xFF & ~(LockMask | Mod2Mask);  // no mouse buttons; Caps/NumLock grabbed below
    }

    bool grab()
    {
        gdk_x11_display_error_trap_push(gdk_display_);
        // owner_events False: the keyboard itself is clicked through the
        // replay path. Grab regardless of CapsLock/NumLock.
        for (unsigned extra : IGNORED_MODS)
            XGrabButton(dpy_, Button1, modifier_ | extra, DefaultRootWindow(dpy_), False,
                        ButtonPressMask | ButtonReleaseMask, GrabModeSync, GrabModeAsync, None, None);
        gdk_display_flush(gdk_display_);
        grabbed_ = !gdk_x11_display_error_trap_pop(gdk_display_);
        return grabbed_;
    }

    void ungrab()
    {
        gdk_x11_display_error_trap_push(gdk_display_);
        for (unsigned extra : IGNORED_MODS)
            XUngrabButton(dpy_, Button1, modifier_ | extra, DefaultRootWindow(dpy_));
        gdk_display_flush(gdk_display_);
        gdk_x11_display_error_trap_pop_ignored(gdk_display_);
        grabbed_ = false;
    }

    /// End the mapping. release_drag: let go of a button held for a drag.
    void stop(bool release_drag)
    {
        grab_timer_.stop();
        drag_timer_.stop();
        if (filter_installed_) {
            gdk_window_remove_filter(nullptr, &ClickSimX11::filter, this);
            filter_installed_ = false;
        }
        if (grabbed_)
            ungrab();
        if (drag_button_ && release_drag) {
            XTestFakeButtonEvent(dpy_, static_cast<unsigned>(drag_button_), False, CurrentTime);
            XFlush(dpy_);
        }
        drag_button_ = 0;
        button_ = PRIMARY_BUTTON;
        type_ = ClickType::Single;
    }

    void finish(bool release_drag)
    {
        stop(release_drag);
        if (on_done)
            on_done();
    }

    bool can_convert(int x_root, int y_root) const
    {
        if (!exclusion_)
            return true;
        const int scale = gdk_window_get_scale_factor(gdk_get_default_root_window());
        const Point p{static_cast<double>(x_root) / scale, static_cast<double>(y_root) / scale};
        for (const Rect& r : exclusion_())
            if (r.contains(p))
                return false;
        return true;
    }

    void fake_button(bool press, unsigned long delay_ms = CurrentTime)
    {
        XTestFakeButtonEvent(dpy_, static_cast<unsigned>(button_), press ? True : False, delay_ms);
    }

    void on_button_event(const XButtonEvent& bev)
    {
        // Clicks on the keyboard (e.g. cancelling the click type) go
        // through unchanged; the grab stays until the mapping is cancelled.
        if (!can_convert(bev.x_root, bev.y_root)) {
            XAllowEvents(dpy_, ReplayPointer, bev.time);
            return;
        }
        XAllowEvents(dpy_, AsyncPointer, bev.time);  // consume the original
        if (bev.type != ButtonRelease)
            return;

        ungrab();  // before faking anything
        // Move to the click position first; touch screens may report the
        // pointer elsewhere otherwise.
        XTestFakeMotionEvent(dpy_, -1, bev.x_root, bev.y_root, CurrentTime);
        constexpr unsigned long delay = 40;
        switch (type_) {
        case ClickType::Single:
            fake_button(true);
            fake_button(false, 50);
            break;
        case ClickType::Double:
            fake_button(true);
            fake_button(false, delay);
            fake_button(true, delay);
            fake_button(false, delay);
            break;
        case ClickType::Drag:
            fake_button(true);
            start_drag(bev.x_root, bev.y_root);
            break;
        }
        XFlush(dpy_);
        if (type_ != ClickType::Drag)
            finish(false);
    }

    /// The drag ends when the pointer stays (almost) still for a second.
    void start_drag(int x, int y)
    {
        drag_button_ = button_;
        drag_x_ = x;
        drag_y_ = y;
        drag_last_time_ = drag_slowdown_time_ = g_get_monotonic_time();
        drag_timer_.start(0.1, [this] {
            Window root, child;
            int rx, ry, wx, wy;
            unsigned mask;
            XQueryPointer(dpy_, DefaultRootWindow(dpy_), &root, &child, &rx, &ry, &wx, &wy, &mask);
            const gint64 now = g_get_monotonic_time();
            const double d = std::hypot(rx - drag_x_, ry - drag_y_);
            const double elapsed = static_cast<double>(std::max<gint64>(1, now - drag_last_time_));
            if (d / elapsed * 1e6 > MIN_DRAG_VELOCITY)
                drag_slowdown_time_ = now;
            drag_x_ = rx;
            drag_y_ = ry;
            drag_last_time_ = now;
            if ((now - drag_slowdown_time_) / 1000 > DRAG_END_DELAY) {
                finish(true);  // releases the button
                return false;
            }
            return true;
        });
    }

    static GdkFilterReturn filter(GdkXEvent* xevent, GdkEvent*, gpointer data)
    {
        auto* self = static_cast<ClickSimX11*>(data);
        const auto* ev = static_cast<XEvent*>(xevent);
        if ((ev->type == ButtonPress || ev->type == ButtonRelease) && ev->xbutton.button == Button1 &&
            self->grabbed_ && ev->xbutton.window == DefaultRootWindow(self->dpy_))
            self->on_button_event(ev->xbutton);
        return GDK_FILTER_CONTINUE;
    }

    GdkDisplay* gdk_display_;
    Display* dpy_;
    ExclusionRects exclusion_;
    int button_ = PRIMARY_BUTTON;
    ClickType type_ = ClickType::Single;
    unsigned modifier_ = 0;
    bool grabbed_ = false;
    bool filter_installed_ = false;
    Timer grab_timer_;
    Timer drag_timer_;
    int drag_button_ = 0;
    int drag_x_ = 0, drag_y_ = 0;
    gint64 drag_last_time_ = 0, drag_slowdown_time_ = 0;
};

}  // namespace

std::unique_ptr<ClickSimulator> create_click_simulator_x11(GdkDisplay* display, ExclusionRects exclusion)
{
    if (!display || !GDK_IS_X11_DISPLAY(display))
        return nullptr;
    int event_base, error_base, major, minor;
    if (!XTestQueryExtension(GDK_DISPLAY_XDISPLAY(display), &event_base, &error_base, &major, &minor))
        return nullptr;
    return std::make_unique<ClickSimX11>(display, std::move(exclusion));
}

}  // namespace onboard
