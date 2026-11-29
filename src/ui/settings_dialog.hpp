// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The preferences dialog: Onboard's own settings.ui (and docking dialog),
// loaded with GtkBuilder and bound to onboard-cpp's settings. Options that
// need features onboard-cpp doesn't have yet stay visible but insensitive.

#pragma once

#include "core/timer.hpp"

#include <gtk/gtk.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace onboard {

class Application;
class InputDeviceWatcher;

class SettingsDialog {
public:
    explicit SettingsDialog(Application& app);
    ~SettingsDialog();
    SettingsDialog(const SettingsDialog&) = delete;
    SettingsDialog& operator=(const SettingsDialog&) = delete;

    /// Show the dialog, building it if needed.
    void present();
    Application& app() { return app_; }
    GtkWidget* window() const { return window_; }

    /// One widget bound to a setting.
    struct Binding {
        SettingsDialog* dialog = nullptr;
        GtkWidget* widget = nullptr;
        std::function<void()> load;   // setting -> widget
        std::function<void()> store;  // widget -> setting
    };

private:
    bool build();
    void teardown();
    GtkWidget* w(const char* id) const;

    void bind_check(const char* id, std::function<bool()> get, std::function<void(bool)> set);
    void bind_spin(const char* id, std::function<double()> get, std::function<void(double)> set);
    void bind_combo(const char* id, std::function<std::string()> get, std::function<void(const std::string&)> set);
    void unsupported(const char* id);
    void update_dependent_widgets();
    void changed();

    void init_pages();
    void init_layout_page();
    void init_theme_page();
    void fill_theme_list();
    void update_theme_buttons();
    void init_snippet_page();
    void init_keyboard_devices_view();
    void fill_keyboard_devices();
    void show_docking_dialog();

    static void on_response(GtkDialog*, int response, gpointer self);
    static gboolean on_delete(GtkWidget*, GdkEvent*, gpointer self);

    Application& app_;
    GtkBuilder* builder_ = nullptr;
    GtkWidget* window_ = nullptr;
    std::vector<std::unique_ptr<Binding>> bindings_;
    bool loading_ = false;
    Timer apply_timer_;
    Timer teardown_timer_;

    // layout, theme and snippet pages
    GtkTreeStore* layout_store_ = nullptr;
    GtkListStore* theme_store_ = nullptr;
    GtkListStore* snippet_store_ = nullptr;
    GtkWidget* snippet_view_ = nullptr;
    // auto-show's external keyboards: refreshed when keyboards come or go
    GtkListStore* keyboard_store_ = nullptr;
    std::unique_ptr<InputDeviceWatcher> device_watcher_;
};

}  // namespace onboard
