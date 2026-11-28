// Copyright © 2012-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Click simulation (Onboard's click helpers):
//   X11     - passive grab of the primary button on the root window; the
//             next click is consumed and replayed through XTest as the
//             requested click (port of osk_click_mapper.c)
//   Wayland - see ui/click_sim_overlay.cpp; injects through a virtual
//             absolute pointer (uinput) created here

#pragma once

#include "core/geometry.hpp"
#include "core/keyboard.hpp"

#include <gdk/gdk.h>

#include <functional>
#include <memory>
#include <vector>

namespace onboard {

/// Rectangles (root window coordinates, GDK logical pixels) where clicks
/// stay untouched, e.g. the keyboard itself.
using ExclusionRects = std::function<std::vector<Rect>()>;

#ifdef ONBOARD_HAVE_X11
/// nullptr if the display isn't X11 or lacks XTest.
std::unique_ptr<ClickSimulator> create_click_simulator_x11(GdkDisplay* display, ExclusionRects exclusion);
#endif

/// Injects pointer events at absolute screen positions.
class PointerInjector {
public:
    virtual ~PointerInjector() = default;
    virtual void move_to(int x, int y) = 0;
    virtual void button(int button, bool press) = 0;
};

#ifdef ONBOARD_HAVE_UINPUT
/// Virtual absolute pointer covering a screen of width x height logical
/// pixels. nullptr if /dev/uinput can't be used.
std::unique_ptr<PointerInjector> create_uinput_pointer(int width, int height);
#endif

}  // namespace onboard
