// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Helpers shared by the keyboard window and its popups.

#pragma once

#include <gtk/gtk.h>

namespace onboard {

/// Use an RGBA visual when a compositor is running. Returns true if the
/// window can draw with transparency.
bool set_rgba_visual(GtkWidget* window);

/// Monitor showing window (or the primary monitor if not realized).
GdkMonitor* monitor_for_window(GtkWidget* window);

/// Make a popup window (layer surface on Wayland/layer-shell) and place it
/// at x, y in root coordinates.
void init_popup_window(GtkWidget* window, bool layer_shell);
void place_popup_window(GtkWidget* window, int x, int y, int w, int h, bool layer_shell);

/// Keep rect inside the monitor work area.
GdkRectangle limit_to_monitor(GtkWidget* window, GdkRectangle rect);

}  // namespace onboard
