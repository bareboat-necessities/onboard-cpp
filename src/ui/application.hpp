// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Application object: owns configuration, theme, keyboard model, key
// synthesis backend and all windows. Port of Onboard/OnboardGtk.py.

#pragma once

#include "core/color_scheme.hpp"
#include "core/config.hpp"
#include "core/keyboard.hpp"
#include "core/theme.hpp"
#include "core/timer.hpp"
#include "platform/keymap_gdk.hpp"
#include "render/renderer.hpp"

#include <gtk/gtk.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace onboard {

class KeyboardWindow;
class IconPalette;
class DBusService;
class AutoShow;
class SettingsDialog;
class Sound;
class PipeSpellChecker;
class SwitchDevice;
class HoverClick;
class StatusIcon;

struct CommandLineOptions {
    std::string layout;
    std::string theme;
    std::optional<int> x, y, width, height;
    std::optional<bool> dock;
    bool start_hidden = false;
    bool use_layer_shell = false;  // decided by main()
};

class Application {
public:
    Application(Config& config, CommandLineOptions options);
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    /// Create windows and services. Returns false on fatal errors.
    bool init();
    void quit();

    // visibility, used by D-Bus, the icon palette and auto-show
    void show_keyboard();
    void hide_keyboard();
    void toggle_keyboard();
    // auto-show requests; they don't lock the visibility
    void show_keyboard_auto();
    void hide_keyboard_auto();
    bool is_keyboard_visible() const;
    void on_keyboard_visibility_changed(bool visible);

    void show_settings();
    /// Re-read settings, reload theme and layout as needed.
    void apply_settings();
    void reload_layout();
    void save_config_delayed();

    Config& config() { return config_; }
    Settings& settings() { return config_.settings(); }
    Keyboard& keyboard() { return *keyboard_; }
    Renderer& renderer() { return *renderer_; }
    GdkKeymapAdapter& keymap() { return *keymap_; }
    const Theme* theme() const { return theme_ ? &*theme_ : nullptr; }
    const ColorScheme* color_scheme() const { return color_scheme_ ? &*color_scheme_ : nullptr; }
    bool use_layer_shell() const { return options_.use_layer_shell; }
    const CommandLineOptions& options() const { return options_; }
    KeyboardWindow* keyboard_window() { return window_.get(); }
    ClickSimulator* click_simulator() const { return click_sim_.get(); }
    /// The scanner dialog learning a switch: gets the next switch press
    /// (X button number or keycode) instead of the scanner.
    std::function<void(int detail, bool is_button)> switch_capture;
    /// The open switch device for scanning, if any.
    const SwitchDevice* switch_device() const { return switch_device_.get(); }

private:
    bool load_theme();
    bool load_layout();
    void sync_modifiers();
    void init_click_simulator();
    void update_typing_assistance();
    void update_scanner();
    void update_switch_device();
    void update_hover_click();
    void update_status_icon();
    static void on_keys_changed(GdkKeymap* keymap, gpointer self);
    static void on_state_changed(GdkKeymap* keymap, gpointer self);

    Config& config_;
    CommandLineOptions options_;
    std::unique_ptr<GdkKeymapAdapter> keymap_;
    std::unique_ptr<VirtKey> virtkey_;
    std::unique_ptr<ClickSimulator> click_sim_;
    std::unique_ptr<Sound> sound_;
    std::optional<Theme> theme_;
    std::optional<ColorScheme> color_scheme_;
    std::unique_ptr<Renderer> renderer_;
    std::unique_ptr<Keyboard> keyboard_;
    std::unique_ptr<KeyboardWindow> window_;
    std::unique_ptr<IconPalette> icon_palette_;
    std::unique_ptr<DBusService> dbus_;
    std::unique_ptr<AutoShow> auto_show_;
    std::unique_ptr<SettingsDialog> settings_dialog_;
    std::unique_ptr<TextContext> text_context_;
    std::unique_ptr<PipeSpellChecker> spell_checker_;
    std::unique_ptr<SwitchDevice> switch_device_;
    std::unique_ptr<HoverClick> hover_click_;
    std::unique_ptr<StatusIcon> status_icon_;
    std::string status_icon_provider_;
    std::string switch_device_key_;  // id + detach of the wanted device
    Timer switch_retry_timer_;       // until the switch device is there
    Timer reload_timer_;
    Timer save_timer_;
    gulong keys_changed_id_ = 0;
    std::string keymap_signature_;
    gulong state_changed_id_ = 0;
    std::string loaded_layout_file_;
};

}  // namespace onboard
