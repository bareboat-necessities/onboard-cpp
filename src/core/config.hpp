// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// User settings, stored as an INI style key file:
//   system defaults  /etc/onboard-cpp/onboard-cpp.conf
//   user settings    $XDG_CONFIG_HOME/onboard-cpp/onboard-cpp.conf
// Replaces Onboard's GSettings schema with the subset this port supports.

#pragma once

#include "layout.hpp"
#include "layout_loader.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace onboard {

enum class KeySynthKind { Auto, XTest, UInput, Disabled };
enum class DockingEdge { Bottom, Top };

struct Snippet {
    std::string label;
    std::string text;
};

struct WindowGeometry {
    int x = -1;  // -1: use the default position at the bottom of the monitor
    int y = -1;
    int width = 700;
    int height = 205;
};

struct Settings {
    // [main]
    std::string layout = "Compact";
    std::string theme = "Nightshade";
    bool show_secondary_labels = false;
    bool start_hidden = false;

    // [keyboard]
    KeyAction default_key_action = KeyAction::DelayedStroke;
    std::map<std::string, std::string> sticky_key_behavior{{"all", "cycle"}};
    double long_press_delay = 0.5;
    double modifier_update_delay = 1.0;
    double sticky_key_release_delay = 0.0;
    bool touch_feedback_enabled = false;
    int touch_feedback_size = 0;  // 0 = automatic
    double popup_duration = 0.06;
    KeySynthKind key_synth = KeySynthKind::Auto;
    PhysicalLayout physical_layout = PhysicalLayout::Auto;
    bool show_click_buttons = false;
    bool audio_feedback_enabled = false;
    bool audio_feedback_place_in_space = false;  // accepted, like Onboard it has no effect

    // [window]
    bool window_state_sticky = true;  // on all workspaces
    int window_handles = 3;  // frame handles: 0 none, 1 move only, 2 corners, 3 corners and edges
    double transparency = 0.0;        // percent, whole window
    bool enable_inactive_transparency = false;
    double inactive_transparency = 50.0;     // percent
    double inactive_transparency_delay = 1.0;  // s without input
    bool force_to_top = false;
    bool window_decoration = false;
    bool prevent_fullscreen = true;
    bool transparent_background = false;
    double background_transparency = 10.0;  // percent
    bool keep_aspect_ratio = false;
    bool docking_enabled = false;
    DockingEdge docking_edge = DockingEdge::Bottom;
    bool dock_expand = true;
    bool docking_shrink_workarea = true;
    int dock_height = 0;  // 0 = automatic
    WindowGeometry landscape;
    WindowGeometry portrait;

    // [icon-palette]
    bool icon_palette_enabled = true;
    int icon_palette_x = -1;
    int icon_palette_y = -1;
    int icon_palette_size = 64;

    // [auto-show]
    bool auto_show_enabled = false;
    bool auto_show_hide_on_key_press = true;            // typing on a real keyboard hides it
    double auto_show_hide_on_key_press_pause = 1800.0;  // seconds without auto-show after; -1: until shown
    bool auto_show_keyboard_device_detection = false;   // no auto-show while keyboards are plugged in
    std::vector<std::string> auto_show_keyboard_device_detection_exceptions;  // hardware ids that don't count

    // [typing-assistance]
    std::string active_language;  // "" = system default
    std::vector<std::string> recent_languages;
    std::string spell_check_backend = "hunspell";  // or "aspell"
    bool auto_capitalization = false;
    bool auto_correction = false;

    // [word-suggestions]
    bool word_suggestions_enabled = false;
    bool spelling_suggestions_enabled = true;
    bool auto_learn = true;
    bool learn_known_only_when_paused = false;  // learning-behavior-paused: nothing / known-only
    bool punctuation_assistance = true;
    bool accent_insensitive = true;
    int max_word_choices = 5;
    std::vector<std::string> wordlist_buttons{"previous-predictions", "next-predictions", "language", "hide"};

    // [main] status icon
    bool show_status_icon = true;
    std::string status_icon_provider = "auto";        // auto, GtkStatusIcon, AppIndicator
    std::string status_icon_left_click_action = "menu";  // menu, toggle

    // [scanner]
    bool scanner_enabled = false;
    std::string scanner_mode = "Autoscan";  // Autoscan, Overscan, Stepscan, Directed
    double scanner_interval = 1.2;
    double scanner_interval_fast = 0.05;
    int scanner_cycles = 2;
    int scanner_backtrack = 5;
    bool scanner_user_scan = false;
    bool scanner_alternate = false;
    std::string scanner_device_name = "Default";
    bool scanner_device_detach = false;
    std::map<int, int> scanner_device_key_map;                // keycode -> scanner action
    std::map<int, int> scanner_device_button_map{{1, 0}, {3, 5}};  // button -> scanner action
    bool scanner_feedback_flash = true;

    // [universal-access]
    bool hover_click_enabled = false;
    double hover_click_delay = 1.2;        // s, as mousetweaks' dwell-time
    int hover_click_motion_threshold = 10;  // px, as mousetweaks' dwell-threshold
    bool hide_click_type_window = true;
    bool enable_click_type_window_on_exit = true;

    // [preferences]
    int current_settings_page = 0;

    // [snippets]
    std::map<int, Snippet> snippets;

    double background_opacity() const { return 1.0 - background_transparency / 100.0; }
};

class Config {
public:
    /// data_dir: installed layouts/themes, e.g. /usr/share/onboard-cpp
    explicit Config(std::filesystem::path data_dir);

    Settings& settings() { return settings_; }
    const Settings& settings() const { return settings_; }

    /// Load system defaults, then user settings.
    void load();
    /// Save user settings. Returns false on error.
    bool save() const;

    const std::filesystem::path& data_dir() const { return data_dir_; }
    std::filesystem::path user_dir() const;
    std::filesystem::path user_config_file() const;
    std::vector<std::filesystem::path> layout_dirs() const;
    std::vector<std::filesystem::path> theme_dirs() const;
    std::vector<std::filesystem::path> image_dirs() const;
    /// EmojiOne images for the emoji palette.
    std::filesystem::path emoji_image_dir() const;

    /// Resolve a layout name ("Compact") or path to a file.
    std::optional<std::filesystem::path> find_layout(const std::string& name) const;
    std::optional<std::filesystem::path> find_theme(const std::string& name) const;
    std::optional<std::filesystem::path> find_color_scheme(const std::string& basename) const;

    std::vector<LayoutInfo> list_layouts() const;
    /// (basename, display name) of all themes.
    std::vector<std::pair<std::string, std::string>> list_themes() const;

private:
    void load_file(const std::filesystem::path& file);

    std::filesystem::path data_dir_;
    Settings settings_;
};

}  // namespace onboard
