// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// "Customize theme", Onboard's settings_theme_dialog.ui. Changes are
// applied live and stored as a user theme (same name, in the user's theme
// folder, which takes precedence over the installed one); Revert restores
// the theme as it was when the dialog opened.

#pragma once

#include <gtk/gtk.h>

#include <string>

namespace onboard {

class Application;

/// Run the modal dialog for the current theme. Returns true if the theme
/// was changed.
bool run_theme_dialog(Application& app, GtkWindow* parent);

/// Ask for a name and save a copy of the current theme as a user theme.
/// Returns the new theme's basename, or an empty string.
std::string create_theme_copy(Application& app, GtkWindow* parent);

}  // namespace onboard
