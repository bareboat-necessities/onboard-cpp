// Copyright © 2011-2017 Onboard developers
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Status icon with Show/Hide, Preferences, Help and Quit, port of
// Onboard/Indicator.py. Two backends:
//   StatusNotifierItem (AppIndicator protocol) over D-Bus, with its menu
//   exported as com.canonical.dbusmenu: wf-panel-pi, KDE, waybar, ...
//   GtkStatusIcon (XEmbed tray) on X11: lxpanel, MATE, xfce4-panel.

#pragma once

#include <gtk/gtk.h>

#include <memory>
#include <string>

namespace onboard {

class Application;

class StatusIcon {
public:
    virtual ~StatusIcon() = default;
    /// Keyboard shown/hidden: updates the menu.
    virtual void update() = 0;
    virtual const char* backend() const = 0;
};

/// provider: "auto", "AppIndicator" or "GtkStatusIcon"; nullptr if no
/// backend can work in this session.
std::unique_ptr<StatusIcon> create_status_icon(Application& app, const std::string& provider);

}  // namespace onboard
