// Copyright © 2011-2016 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Floating button that brings the keyboard back when it's hidden.
// Port of Onboard/IconPalette.py.

#pragma once

#include "core/geometry.hpp"

#include <gtk/gtk.h>

namespace onboard {

class Application;

class IconPalette {
public:
    explicit IconPalette(Application& app);
    ~IconPalette();
    IconPalette(const IconPalette&) = delete;
    IconPalette& operator=(const IconPalette&) = delete;

    void set_visible(bool visible);
    void update_window();

private:
    static gboolean on_draw(GtkWidget*, cairo_t* cr, gpointer self);
    static gboolean on_button_press(GtkWidget*, GdkEventButton* ev, gpointer self);
    static gboolean on_button_release(GtkWidget*, GdkEventButton* ev, gpointer self);
    static gboolean on_motion(GtkWidget*, GdkEventMotion* ev, gpointer self);
    static gboolean on_touch(GtkWidget*, GdkEventTouch* ev, gpointer self);

    Point to_root(double x, double y, double x_root, double y_root) const;
    void press(Point root);
    void drag(Point root);
    void release();
    void move_to(int x, int y);

    Application& app_;
    GtkWidget* window_ = nullptr;
    bool supports_alpha_ = false;
    bool pressed_ = false;
    bool dragging_ = false;
    Point press_root_;
    int start_x_ = 0, start_y_ = 0;
    int x_ = 0, y_ = 0;
};

}  // namespace onboard
