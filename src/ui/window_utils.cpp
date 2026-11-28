// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "window_utils.hpp"

#ifdef ONBOARD_HAVE_LAYER_SHELL
#include <gtk-layer-shell/gtk-layer-shell.h>
#endif

#include <algorithm>

namespace onboard {

bool set_rgba_visual(GtkWidget* window)
{
    GdkScreen* screen = gtk_widget_get_screen(window);
    GdkVisual* visual = gdk_screen_get_rgba_visual(screen);
    const bool composited = gdk_screen_is_composited(screen);
    if (visual && composited) {
        gtk_widget_set_visual(window, visual);
        return true;
    }
    gtk_widget_set_visual(window, gdk_screen_get_system_visual(screen));
    return false;
}

GdkMonitor* monitor_for_window(GtkWidget* window)
{
    GdkDisplay* display = gtk_widget_get_display(window);
    if (GdkWindow* w = gtk_widget_get_window(window))
        if (GdkMonitor* m = gdk_display_get_monitor_at_window(display, w))
            return m;
    if (GdkMonitor* m = gdk_display_get_primary_monitor(display))
        return m;
    return gdk_display_get_monitor(display, 0);
}

void init_popup_window(GtkWidget* window, bool layer_shell)
{
#ifdef ONBOARD_HAVE_LAYER_SHELL
    if (layer_shell) {
        GtkWindow* w = GTK_WINDOW(window);
        gtk_layer_init_for_window(w);
        gtk_layer_set_layer(w, GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_namespace(w, "onboard-popup");
        gtk_layer_set_keyboard_mode(w, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
        gtk_layer_set_exclusive_zone(w, -1);
        return;
    }
#endif
    (void)layer_shell;
    gtk_window_set_type_hint(GTK_WINDOW(window), GDK_WINDOW_TYPE_HINT_POPUP_MENU);
    gtk_window_set_accept_focus(GTK_WINDOW(window), FALSE);
    gtk_window_set_focus_on_map(GTK_WINDOW(window), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(window), TRUE);
}

GdkRectangle limit_to_monitor(GtkWidget* window, GdkRectangle r)
{
    GdkMonitor* m = monitor_for_window(window);
    if (!m)
        return r;
    GdkRectangle area;
    gdk_monitor_get_workarea(m, &area);
    r.x = std::clamp(r.x, area.x, std::max(area.x, area.x + area.width - r.width));
    r.y = std::clamp(r.y, area.y, std::max(area.y, area.y + area.height - r.height));
    return r;
}

void place_popup_window(GtkWidget* window, int x, int y, int w, int h, bool layer_shell)
{
    gtk_window_set_default_size(GTK_WINDOW(window), w, h);
    gtk_widget_set_size_request(window, w, h);
    gtk_window_resize(GTK_WINDOW(window), w, h);
#ifdef ONBOARD_HAVE_LAYER_SHELL
    if (layer_shell) {
        GdkRectangle geom{0, 0, 0, 0};
        if (GdkMonitor* m = monitor_for_window(window))
            gdk_monitor_get_geometry(m, &geom);
        gtk_layer_set_margin(GTK_WINDOW(window), GTK_LAYER_SHELL_EDGE_LEFT, x - geom.x);
        gtk_layer_set_margin(GTK_WINDOW(window), GTK_LAYER_SHELL_EDGE_TOP, y - geom.y);
        return;
    }
#endif
    (void)layer_shell;
    gtk_window_move(GTK_WINDOW(window), x, y);
}

}  // namespace onboard
