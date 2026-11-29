// Copyright © 2012-2014 Onboard developers (Gerd Kohlberger)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// "Scanner Settings" dialog, Onboard's settings_scanner_dialog.ui: scan mode
// and timing, switch device and the mapping of buttons/keys to actions.

#pragma once

#include <gtk/gtk.h>

namespace onboard {

class Application;

/// Runs the dialog modally; settings are applied as they change.
void run_scanner_dialog(Application& app, GtkWindow* parent);

}  // namespace onboard
