// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Hover click (dwell click): resting the pointer clicks. Onboard delegated
// this to GNOME's mousetweaks; onboard-cpp does it itself. On X11 it works
// anywhere: the click goes through the click simulator, so the click type
// buttons (secondary, double, drag...) apply. Wayland doesn't reveal the
// pointer position outside of our windows; there the keyboard's keys are
// hover clicked (see KeyboardWindow).

#pragma once

#include "core/timer.hpp"

#include <gtk/gtk.h>

namespace onboard {

class Application;

class HoverClick {
public:
    explicit HoverClick(Application& app);
    ~HoverClick();
    HoverClick(const HoverClick&) = delete;
    HoverClick& operator=(const HoverClick&) = delete;

    /// Can hover click work anywhere on screen in this session?
    static bool is_global_available(Application& app);

    static constexpr double TICK = 0.05;  // s, pointer polling interval

private:
    bool tick();
    void show_indicator(int x, int y, double progress);
    void hide_indicator();
    static gboolean on_draw(GtkWidget* w, cairo_t* cr, gpointer self);

    Application& app_;
    Timer timer_;
    int anchor_x_ = -1, anchor_y_ = -1;
    double rest_start_ = 0.0;
    bool armed_ = false;  // after a click, the pointer has to move first
    double progress_ = 0.0;
    GtkWidget* indicator_ = nullptr;
};

}  // namespace onboard
