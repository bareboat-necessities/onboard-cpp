// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Preferences dialog for the settings this port supports. Changes apply
// immediately and are saved to the user configuration file.

#pragma once

#include <gtk/gtk.h>

#include <string>
#include <vector>

namespace onboard {

class Application;

class SettingsDialog {
public:
    explicit SettingsDialog(Application& app);
    ~SettingsDialog();
    SettingsDialog(const SettingsDialog&) = delete;
    SettingsDialog& operator=(const SettingsDialog&) = delete;

    void present();

private:
    GtkWidget* build_general_page();
    GtkWidget* build_window_page();
    GtkWidget* build_keyboard_page();
    GtkWidget* build_snippets_page();
    void apply();
    void schedule_apply();

    static void on_changed(GtkWidget*, gpointer self);
    static void on_response(GtkDialog*, int response, gpointer self);
    static void on_start_at_login_toggled(GtkToggleButton* button, gpointer self);

    Application& app_;
    GtkWidget* dialog_ = nullptr;
    bool updating_ = false;
    guint apply_source_ = 0;

    GtkWidget* layout_combo_ = nullptr;
    GtkWidget* theme_combo_ = nullptr;
    GtkWidget* secondary_labels_ = nullptr;
    GtkWidget* touch_feedback_ = nullptr;
    GtkWidget* start_hidden_ = nullptr;
    GtkWidget* start_at_login_ = nullptr;
    GtkWidget* icon_palette_ = nullptr;
    GtkWidget* auto_show_ = nullptr;

    GtkWidget* docking_ = nullptr;
    GtkWidget* docking_edge_ = nullptr;
    GtkWidget* dock_expand_ = nullptr;
    GtkWidget* shrink_workarea_ = nullptr;
    GtkWidget* force_to_top_ = nullptr;
    GtkWidget* decoration_ = nullptr;
    GtkWidget* transparent_bg_ = nullptr;
    GtkWidget* transparency_ = nullptr;
    GtkWidget* keep_aspect_ = nullptr;

    GtkWidget* key_action_ = nullptr;
    GtkWidget* sticky_behavior_ = nullptr;
    GtkWidget* long_press_ = nullptr;
    GtkWidget* key_synth_ = nullptr;
    GtkWidget* physical_layout_ = nullptr;

    std::vector<std::pair<GtkWidget*, GtkWidget*>> snippet_entries_;  // label, text
    std::vector<std::string> layout_names_;
    std::vector<std::string> theme_names_;
};

}  // namespace onboard
