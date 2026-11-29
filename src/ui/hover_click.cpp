// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "hover_click.hpp"

#include "application.hpp"
#include "core/log.hpp"
#include "keyboard_window.hpp"
#include "platform/key_synth.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace onboard {

namespace {
constexpr std::string_view LOG = "HoverClick";
constexpr int INDICATOR_SIZE = 22;
constexpr double INDICATOR_AFTER = 0.2;  // part of the delay before it shows
double now() { return static_cast<double>(g_get_monotonic_time()) / 1e6; }
}  // namespace

bool HoverClick::is_global_available(Application& app)
{
    // X11 only: a click at any pointer position through the click simulator
    return !is_wayland_session() && app.click_simulator() &&
           std::string_view(app.click_simulator()->name()).find("X11") != std::string_view::npos;
}

HoverClick::HoverClick(Application& app) : app_(app)
{
    timer_.start(TICK, [this] { return tick(); });
    OB_INFO(LOG, "hover click enabled, delay ", app_.settings().hover_click_delay, " s");
}

HoverClick::~HoverClick()
{
    timer_.stop();
    if (indicator_)
        gtk_widget_destroy(indicator_);
}

bool HoverClick::tick()
{
    GdkDisplay* display = gdk_display_get_default();
    GdkDevice* pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(display));
    if (!pointer)
        return true;
    int x = 0, y = 0;
    gdk_device_get_position(pointer, nullptr, &x, &y);
    // no clicks while a button is held (dragging) or the user clicks himself
    GdkModifierType mods{};
    gdk_window_get_device_position(gdk_get_default_root_window(), pointer, nullptr, nullptr, &mods);
    const bool buttons = mods & (GDK_BUTTON1_MASK | GDK_BUTTON2_MASK | GDK_BUTTON3_MASK);

    const Settings& s = app_.settings();
    const int threshold = std::max(1, s.hover_click_motion_threshold);
    const double t = now();
    if (std::abs(x - anchor_x_) > threshold || std::abs(y - anchor_y_) > threshold || buttons) {
        anchor_x_ = x;
        anchor_y_ = y;
        rest_start_ = t;
        armed_ = !buttons;
        hide_indicator();
        return true;
    }
    if (!armed_)
        return true;
    const double delay = std::max(0.2, s.hover_click_delay);
    const double progress = (t - rest_start_) / delay;
    if (progress < 1.0) {
        if (progress >= INDICATOR_AFTER)
            show_indicator(x, y, progress);
        return true;
    }
    hide_indicator();
    armed_ = false;
    // Clicks on the keyboard go through as well: X11 delivers them to it.
    if (ClickSimulator* cs = app_.click_simulator())
        cs->click_primary();
    return true;
}

void HoverClick::show_indicator(int x, int y, double progress)
{
    if (!indicator_) {
        indicator_ = gtk_window_new(GTK_WINDOW_POPUP);
        gtk_window_set_type_hint(GTK_WINDOW(indicator_), GDK_WINDOW_TYPE_HINT_TOOLTIP);
        gtk_widget_set_app_paintable(indicator_, TRUE);
        if (GdkVisual* v = gdk_screen_get_rgba_visual(gtk_widget_get_screen(indicator_)))
            gtk_widget_set_visual(indicator_, v);
        gtk_window_set_default_size(GTK_WINDOW(indicator_), INDICATOR_SIZE, INDICATOR_SIZE);
        gtk_window_set_accept_focus(GTK_WINDOW(indicator_), FALSE);
        g_signal_connect(indicator_, "draw", G_CALLBACK(on_draw), this);
        gtk_widget_realize(indicator_);
        // click-through
        GdkWindow* gw = gtk_widget_get_window(indicator_);
        cairo_region_t* empty = cairo_region_create();
        gdk_window_input_shape_combine_region(gw, empty, 0, 0);
        cairo_region_destroy(empty);
        // round even without a compositor
        if (!gdk_screen_is_composited(gtk_widget_get_screen(indicator_))) {
            cairo_surface_t* mask = cairo_image_surface_create(CAIRO_FORMAT_A1, INDICATOR_SIZE, INDICATOR_SIZE);
            cairo_t* cr = cairo_create(mask);
            cairo_arc(cr, INDICATOR_SIZE / 2.0, INDICATOR_SIZE / 2.0, INDICATOR_SIZE / 2.0, 0, 2 * std::numbers::pi);
            cairo_fill(cr);
            cairo_destroy(cr);
            cairo_region_t* round = gdk_cairo_region_create_from_surface(mask);
            gdk_window_shape_combine_region(gw, round, 0, 0);
            cairo_region_destroy(round);
            cairo_surface_destroy(mask);
        }
    }
    progress_ = progress;
    gtk_window_move(GTK_WINDOW(indicator_), x + 12, y + 12);
    if (!gtk_widget_get_visible(indicator_))
        gtk_widget_show(indicator_);
    gtk_widget_queue_draw(indicator_);
}

void HoverClick::hide_indicator()
{
    if (indicator_ && gtk_widget_get_visible(indicator_))
        gtk_widget_hide(indicator_);
}

gboolean HoverClick::on_draw(GtkWidget* w, cairo_t* cr, gpointer data)
{
    auto* self = static_cast<HoverClick*>(data);
    using std::numbers::pi;
    const double size = gtk_widget_get_allocated_width(w);
    const double c = size / 2.0, r = size / 2.0 - 1.0;
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_arc(cr, c, c, r, 0, 2 * pi);
    cairo_set_source_rgba(cr, 0.1, 0.1, 0.1, 0.6);
    cairo_fill(cr);
    cairo_move_to(cr, c, c);
    cairo_arc(cr, c, c, r - 2.0, -pi / 2, -pi / 2 + 2 * pi * std::min(1.0, self->progress_));
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, 0.95, 0.35, 0.25, 0.9);  // like Onboard's dwell progress
    cairo_fill(cr);
    return TRUE;
}

}  // namespace onboard
