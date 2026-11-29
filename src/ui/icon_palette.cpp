// Copyright © 2011-2016 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "icon_palette.hpp"

#include "application.hpp"
#include "render/drawing.hpp"
#include "window_utils.hpp"

#include <algorithm>
#include <cmath>

namespace onboard {

namespace {
constexpr double DRAG_THRESHOLD = 8.0;
}

IconPalette::IconPalette(Application& app) : app_(app)
{
    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    g_object_ref_sink(window_);
    GtkWindow* w = GTK_WINDOW(window_);
    gtk_window_set_title(w, "Onboard");
    gtk_window_set_icon_name(w, "onboard-cpp");
    gtk_widget_set_app_paintable(window_, TRUE);
    supports_alpha_ = set_rgba_visual(window_);
    init_popup_window(window_, app.use_layer_shell());
    if (!app.use_layer_shell()) {
        gtk_window_set_type_hint(w, GDK_WINDOW_TYPE_HINT_UTILITY);
        gtk_window_stick(w);
    }
    gtk_widget_add_events(window_, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                       GDK_TOUCH_MASK);
    g_signal_connect(window_, "draw", G_CALLBACK(on_draw), this);
    g_signal_connect(window_, "button-press-event", G_CALLBACK(on_button_press), this);
    g_signal_connect(window_, "button-release-event", G_CALLBACK(on_button_release), this);
    g_signal_connect(window_, "motion-notify-event", G_CALLBACK(on_motion), this);
    g_signal_connect(window_, "touch-event", G_CALLBACK(on_touch), this);
    update_window();
}

IconPalette::~IconPalette()
{
    g_signal_handlers_disconnect_by_data(window_, this);
    gtk_widget_destroy(window_);
    g_object_unref(window_);
}

void IconPalette::update_window()
{
    const Settings& s = app_.settings();
    const int size = std::max(24, s.icon_palette_size);
    GdkRectangle area{0, 0, 1024, 768};
    if (GdkMonitor* m = monitor_for_window(window_))
        gdk_monitor_get_workarea(m, &area);
    int x = s.icon_palette_x, y = s.icon_palette_y;
    if (x < 0 || y < 0) {  // default: bottom right corner
        x = area.x + area.width - size - 8;
        y = area.y + area.height - size - 8;
    }
    const GdkRectangle r = limit_to_monitor(window_, {x, y, size, size});
    x_ = r.x;
    y_ = r.y;
    place_popup_window(window_, r.x, r.y, size, size, app_.use_layer_shell());
}

void IconPalette::set_visible(bool visible)
{
    if (visible) {
        update_window();
        gtk_widget_show(window_);
    }
    else {
        gtk_widget_hide(window_);
    }
}

void IconPalette::move_to(int x, int y)
{
    const int size = gtk_widget_get_allocated_width(window_);
    const GdkRectangle r = limit_to_monitor(window_, {x, y, size, size});
    x_ = r.x;
    y_ = r.y;
    place_popup_window(window_, r.x, r.y, size, size, app_.use_layer_shell());
}

void IconPalette::press(Point root)
{
    pressed_ = true;
    dragging_ = false;
    press_root_ = root;
    start_x_ = x_;
    start_y_ = y_;
    if (!app_.use_layer_shell()) {
        gtk_window_get_position(GTK_WINDOW(window_), &start_x_, &start_y_);
        x_ = start_x_;
        y_ = start_y_;
    }
}

void IconPalette::drag(Point root)
{
    if (!pressed_)
        return;
    const double dx = root.x - press_root_.x, dy = root.y - press_root_.y;
    if (!dragging_ && std::hypot(dx, dy) > DRAG_THRESHOLD)
        dragging_ = true;
    if (dragging_)
        move_to(start_x_ + static_cast<int>(dx), start_y_ + static_cast<int>(dy));
}

void IconPalette::release()
{
    if (!pressed_)
        return;
    pressed_ = false;
    if (dragging_) {
        Settings& s = app_.settings();
        s.icon_palette_x = x_;
        s.icon_palette_y = y_;
        app_.save_config_delayed();
    }
    else {
        app_.toggle_keyboard();
    }
    dragging_ = false;
}

gboolean IconPalette::on_draw(GtkWidget* widget, cairo_t* cr, gpointer data)
{
    auto* self = static_cast<IconPalette*>(data);
    const double w = gtk_widget_get_allocated_width(widget);
    const double h = gtk_widget_get_allocated_height(widget);
    const ColorScheme* scheme = self->app_.color_scheme();
    const Rgba bg = scheme ? scheme->icon_rgba("background") : Rgba{0.88, 0.88, 0.88, 1.0};
    const Rgba layer = self->app_.renderer().layer_fill_rgba(0);

    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_restore(cr);

    const Rect frame{0, 0, w, h};
    if (self->supports_alpha_)
        roundrect_arc(cr, frame.deflate(1), std::min(w, h) * 0.18);
    else
        rectangle(cr, frame);
    set_source(cr, layer);
    cairo_fill_preserve(cr);
    set_source(cr, brighten(-0.2, layer));
    cairo_set_line_width(cr, 2.0);
    cairo_stroke(cr);

    // a small keyboard: three rows of keys and a space bar
    const Rect area = frame.deflate(w * 0.16, h * 0.24);
    const int cols = 4;
    const double gap = std::max(1.5, w * 0.03);
    const double kw = (area.w - gap * (cols - 1)) / cols;
    const double kh = (area.h - gap * 3) / 4;
    set_source(cr, bg);
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < cols; ++col) {
            const Rect k{area.x + col * (kw + gap), area.y + row * (kh + gap), kw, kh};
            roundrect_curve(cr, k, 30);
            cairo_fill(cr);
        }
    }
    const Rect space{area.x + kw + gap, area.y + 3 * (kh + gap), 2 * kw + gap, kh};
    roundrect_curve(cr, space, 30);
    cairo_fill(cr);
    return TRUE;
}

Point IconPalette::to_root(double x, double y, double x_root, double y_root) const
{
    // GTK 3 can't know where a layer surface is and reports surface-local
    // "root" coordinates; use the position we placed the surface at.
    if (app_.use_layer_shell())
        return {x + x_, y + y_};
    return {x_root, y_root};
}

gboolean IconPalette::on_button_press(GtkWidget*, GdkEventButton* ev, gpointer data)
{
    if (ev->type == GDK_BUTTON_PRESS && !gdk_event_get_pointer_emulated(reinterpret_cast<GdkEvent*>(ev)))
        {
        auto* self = static_cast<IconPalette*>(data);
        self->press(self->to_root(ev->x, ev->y, ev->x_root, ev->y_root));
    }
    return TRUE;
}

gboolean IconPalette::on_button_release(GtkWidget*, GdkEventButton* ev, gpointer data)
{
    if (!gdk_event_get_pointer_emulated(reinterpret_cast<GdkEvent*>(ev)))
        static_cast<IconPalette*>(data)->release();
    return TRUE;
}

gboolean IconPalette::on_motion(GtkWidget*, GdkEventMotion* ev, gpointer data)
{
    if (!gdk_event_get_pointer_emulated(reinterpret_cast<GdkEvent*>(ev)))
        {
        auto* self = static_cast<IconPalette*>(data);
        self->drag(self->to_root(ev->x, ev->y, ev->x_root, ev->y_root));
    }
    return TRUE;
}

gboolean IconPalette::on_touch(GtkWidget*, GdkEventTouch* ev, gpointer data)
{
    auto* self = static_cast<IconPalette*>(data);
    switch (ev->type) {
    case GDK_TOUCH_BEGIN:
        self->press(self->to_root(ev->x, ev->y, ev->x_root, ev->y_root));
        break;
    case GDK_TOUCH_UPDATE:
        self->drag(self->to_root(ev->x, ev->y, ev->x_root, ev->y_root));
        break;
    case GDK_TOUCH_END:
        self->release();
        break;
    case GDK_TOUCH_CANCEL:
        self->pressed_ = false;
        break;
    default:
        break;
    }
    return TRUE;
}

}  // namespace onboard
