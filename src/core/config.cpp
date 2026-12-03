// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "config.hpp"

#include "log.hpp"
#include "theme.hpp"
#include "util.hpp"

#include <glib.h>

#include <algorithm>
#include <memory>
#include <set>

namespace fs = std::filesystem;

namespace onboard {

namespace {

constexpr std::string_view LOG = "Config";

struct KeyFileDeleter {
    void operator()(GKeyFile* k) const { g_key_file_free(k); }
};
using KeyFilePtr = std::unique_ptr<GKeyFile, KeyFileDeleter>;

std::optional<std::string> get_string(GKeyFile* kf, const char* group, const char* key)
{
    gchar* v = g_key_file_get_string(kf, group, key, nullptr);
    if (!v)
        return std::nullopt;
    std::string s = v;
    g_free(v);
    return s;
}

void read_bool(GKeyFile* kf, const char* group, const char* key, bool& out)
{
    if (auto s = get_string(kf, group, key)) {
        const std::string v = to_lower(trim(*s));
        if (v == "true" || v == "1" || v == "yes")
            out = true;
        else if (v == "false" || v == "0" || v == "no")
            out = false;
    }
}

void read_double(GKeyFile* kf, const char* group, const char* key, double& out)
{
    if (auto s = get_string(kf, group, key))
        if (auto v = parse_double(*s))
            out = *v;
}

void read_int(GKeyFile* kf, const char* group, const char* key, int& out)
{
    if (auto s = get_string(kf, group, key))
        if (auto v = parse_int(*s))
            out = static_cast<int>(*v);
}

void read_string(GKeyFile* kf, const char* group, const char* key, std::string& out)
{
    if (auto s = get_string(kf, group, key))
        out = std::string(trim(*s));
}

/// As written: device names may end in spaces.
void read_string_untrimmed(GKeyFile* kf, const char* group, const char* key, std::string& out)
{
    if (auto s = get_string(kf, group, key))
        out = *s;
}

std::string fmt_double(double v)
{
    // locale independent
    gchar buf[G_ASCII_DTOSTR_BUF_SIZE];
    return g_ascii_formatd(buf, sizeof(buf), "%.3g", v);
}

/// False if the key is missing or can't be decoded; 'out' is left alone then.
bool read_list(GKeyFile* kf, const char* group, const char* key, std::vector<std::string>& out)
{
    if (!g_key_file_has_key(kf, group, key, nullptr))
        return false;
    gsize n = 0;
    GError* error = nullptr;
    gchar** v = g_key_file_get_string_list(kf, group, key, &n, &error);
    if (error) {
        OB_WARN(LOG, "ignoring [", group, "] ", key, ": ", error->message);
        g_error_free(error);
        g_strfreev(v);
        return false;
    }
    out.assign(v, v + n);  // an empty list is a valid one
    g_strfreev(v);
    return true;
}

void write_list(GKeyFile* kf, const char* group, const char* key, const std::vector<std::string>& v)
{
    std::vector<const gchar*> ptrs;
    for (const auto& s : v)
        ptrs.push_back(s.c_str());
    g_key_file_set_string_list(kf, group, key, ptrs.data(), ptrs.size());
}

/// "1:0;3:5" style int maps
void read_int_map(GKeyFile* kf, const char* group, const char* key, std::map<int, int>& out)
{
    std::vector<std::string> items;
    if (!read_list(kf, group, key, items))
        return;  // keep the bindings rather than losing them to a typo
    out.clear();
    for (const auto& item : items) {
        const auto colon = item.find(':');
        if (colon == std::string::npos)
            continue;
        const auto a = parse_int(item.substr(0, colon)), b = parse_int(item.substr(colon + 1));
        if (a && b)
            out[static_cast<int>(*a)] = static_cast<int>(*b);
    }
}

void write_int_map(GKeyFile* kf, const char* group, const char* key, const std::map<int, int>& m)
{
    std::vector<std::string> items;
    for (const auto& [a, b] : m)
        items.push_back(std::to_string(a) + ":" + std::to_string(b));
    write_list(kf, group, key, items);
}

void read_geometry(GKeyFile* kf, const char* group, WindowGeometry& g)
{
    read_int(kf, group, "x", g.x);
    read_int(kf, group, "y", g.y);
    read_int(kf, group, "width", g.width);
    read_int(kf, group, "height", g.height);
}

void write_geometry(GKeyFile* kf, const char* group, const WindowGeometry& g)
{
    g_key_file_set_integer(kf, group, "x", g.x);
    g_key_file_set_integer(kf, group, "y", g.y);
    g_key_file_set_integer(kf, group, "width", g.width);
    g_key_file_set_integer(kf, group, "height", g.height);
}

}  // namespace

Config::Config(fs::path data_dir) : data_dir_(std::move(data_dir)) {}

fs::path Config::user_dir() const
{
    return fs::path(g_get_user_data_dir()) / "onboard-cpp";
}

fs::path Config::user_config_file() const
{
    return fs::path(g_get_user_config_dir()) / "onboard-cpp" / "onboard-cpp.conf";
}

std::vector<fs::path> Config::layout_dirs() const { return {user_dir() / "layouts", data_dir_ / "layouts"}; }

std::vector<fs::path> Config::theme_dirs() const { return {user_dir() / "themes", data_dir_ / "themes"}; }

fs::path Config::emoji_image_dir() const { return data_dir_ / "emojione" / "svg"; }

std::vector<fs::path> Config::image_dirs() const
{
    return {user_dir() / "layouts" / "images", data_dir_ / "layouts" / "images", emoji_image_dir()};
}

void Config::load()
{
    load_file("/etc/onboard-cpp/onboard-cpp.conf");
    load_file(user_config_file());
}

void Config::load_file(const fs::path& file)
{
    if (!fs::exists(file))
        return;
    KeyFilePtr kf(g_key_file_new());
    GError* error = nullptr;
    if (!g_key_file_load_from_file(kf.get(), file.c_str(), G_KEY_FILE_NONE, &error)) {
        OB_WARN(LOG, "failed to read '", file.string(), "': ", error ? error->message : "?");
        if (error)
            g_error_free(error);
        return;
    }
    OB_INFO(LOG, "reading '", file.string(), "'");
    GKeyFile* k = kf.get();
    Settings& s = settings_;

    read_string(k, "main", "layout", s.layout);
    read_string(k, "main", "theme", s.theme);
    read_bool(k, "main", "show-secondary-labels", s.show_secondary_labels);
    read_bool(k, "main", "start-hidden", s.start_hidden);

    if (auto v = get_string(k, "keyboard", "default-key-action")) {
        if (auto a = key_action_from_string(trim(*v)))
            s.default_key_action = *a;
    }
    if (auto v = get_string(k, "keyboard", "sticky-key-behavior")) {
        // "all=cycle;modifiers=latch" or just "cycle"
        s.sticky_key_behavior.clear();
        for (const auto& part : split(*v, ';')) {
            const auto p = trim(part);
            if (p.empty())
                continue;
            const size_t eq = p.find('=');
            if (eq == std::string_view::npos)
                s.sticky_key_behavior["all"] = std::string(p);
            else
                s.sticky_key_behavior[std::string(trim(p.substr(0, eq)))] = std::string(trim(p.substr(eq + 1)));
        }
    }
    read_double(k, "keyboard", "long-press-delay", s.long_press_delay);
    read_double(k, "keyboard", "modifier-update-delay", s.modifier_update_delay);
    read_double(k, "keyboard", "sticky-key-release-delay", s.sticky_key_release_delay);
    read_bool(k, "keyboard", "touch-feedback-enabled", s.touch_feedback_enabled);
    read_int(k, "keyboard", "touch-feedback-size", s.touch_feedback_size);
    read_bool(k, "keyboard", "show-click-buttons", s.show_click_buttons);
    read_bool(k, "keyboard", "audio-feedback-enabled", s.audio_feedback_enabled);
    read_bool(k, "keyboard", "audio-feedback-place-in-space", s.audio_feedback_place_in_space);
    read_double(k, "keyboard", "popup-duration", s.popup_duration);
    if (auto v = get_string(k, "keyboard", "key-synth")) {
        const std::string ks = to_lower(trim(*v));
        s.key_synth = ks == "xtest"  ? KeySynthKind::XTest
                      : ks == "uinput" ? KeySynthKind::UInput
                      : ks == "none"   ? KeySynthKind::Disabled
                                       : KeySynthKind::Auto;
    }
    if (auto v = get_string(k, "keyboard", "physical-layout")) {
        const std::string pl = to_lower(trim(*v));
        s.physical_layout = pl == "ansi" ? PhysicalLayout::Ansi : pl == "iso" ? PhysicalLayout::Iso : PhysicalLayout::Auto;
    }

    read_bool(k, "window", "window-state-sticky", s.window_state_sticky);
    read_int(k, "window", "window-handles", s.window_handles);
    read_double(k, "window", "transparency", s.transparency);
    read_bool(k, "window", "enable-inactive-transparency", s.enable_inactive_transparency);
    read_double(k, "window", "inactive-transparency", s.inactive_transparency);
    read_double(k, "window", "inactive-transparency-delay", s.inactive_transparency_delay);
    read_int(k, "preferences", "current-page", s.current_settings_page);
    read_bool(k, "window", "force-to-top", s.force_to_top);
    read_bool(k, "window", "window-decoration", s.window_decoration);
    read_bool(k, "window", "prevent-fullscreen", s.prevent_fullscreen);
    read_bool(k, "window", "transparent-background", s.transparent_background);
    read_double(k, "window", "background-transparency", s.background_transparency);
    read_bool(k, "window", "keep-aspect-ratio", s.keep_aspect_ratio);
    read_bool(k, "window", "docking-enabled", s.docking_enabled);
    if (auto v = get_string(k, "window", "docking-edge"))
        s.docking_edge = to_lower(trim(*v)) == "top" ? DockingEdge::Top : DockingEdge::Bottom;
    read_bool(k, "window", "dock-expand", s.dock_expand);
    read_bool(k, "window", "docking-shrink-workarea", s.docking_shrink_workarea);
    read_int(k, "window", "dock-height", s.dock_height);
    read_geometry(k, "window.landscape", s.landscape);
    read_geometry(k, "window.portrait", s.portrait);

    read_bool(k, "icon-palette", "enabled", s.icon_palette_enabled);
    read_int(k, "icon-palette", "x", s.icon_palette_x);
    read_int(k, "icon-palette", "y", s.icon_palette_y);
    read_int(k, "icon-palette", "size", s.icon_palette_size);

    read_bool(k, "auto-show", "enabled", s.auto_show_enabled);
    read_bool(k, "auto-show", "hide-on-key-press", s.auto_show_hide_on_key_press);
    read_double(k, "auto-show", "hide-on-key-press-pause", s.auto_show_hide_on_key_press_pause);
    read_bool(k, "auto-show", "keyboard-device-detection-enabled", s.auto_show_keyboard_device_detection);
    read_list(k, "auto-show", "keyboard-device-detection-exceptions", s.auto_show_keyboard_device_detection_exceptions);

    read_string(k, "typing-assistance", "active-language", s.active_language);
    read_list(k, "typing-assistance", "recent-languages", s.recent_languages);
    read_string(k, "typing-assistance", "spell-check-backend", s.spell_check_backend);
    read_bool(k, "typing-assistance", "auto-capitalization", s.auto_capitalization);
    read_bool(k, "typing-assistance", "auto-correction", s.auto_correction);
    read_bool(k, "word-suggestions", "enabled", s.word_suggestions_enabled);
    read_bool(k, "word-suggestions", "spelling-suggestions-enabled", s.spelling_suggestions_enabled);
    read_bool(k, "word-suggestions", "auto-learn", s.auto_learn);
    std::string paused = s.learn_known_only_when_paused ? "known-only" : "nothing";
    read_string(k, "word-suggestions", "learning-behavior-paused", paused);
    s.learn_known_only_when_paused = paused == "known-only";
    read_bool(k, "word-suggestions", "punctuation-assistance", s.punctuation_assistance);
    read_bool(k, "word-suggestions", "accent-insensitive", s.accent_insensitive);
    read_int(k, "word-suggestions", "max-word-choices", s.max_word_choices);
    read_list(k, "word-suggestions", "wordlist-buttons", s.wordlist_buttons);

    read_bool(k, "main", "show-status-icon", s.show_status_icon);
    read_string(k, "main", "status-icon-provider", s.status_icon_provider);
    read_string(k, "main", "status-icon-left-click-action", s.status_icon_left_click_action);

    read_bool(k, "scanner", "enabled", s.scanner_enabled);
    read_string(k, "scanner", "mode", s.scanner_mode);
    read_double(k, "scanner", "interval", s.scanner_interval);
    read_double(k, "scanner", "interval-fast", s.scanner_interval_fast);
    read_int(k, "scanner", "cycles", s.scanner_cycles);
    read_int(k, "scanner", "backtrack", s.scanner_backtrack);
    read_bool(k, "scanner", "user-scan", s.scanner_user_scan);
    read_bool(k, "scanner", "alternate", s.scanner_alternate);
    read_string_untrimmed(k, "scanner", "device-name", s.scanner_device_name);
    read_bool(k, "scanner", "device-detach", s.scanner_device_detach);
    read_int_map(k, "scanner", "device-key-map", s.scanner_device_key_map);
    read_int_map(k, "scanner", "device-button-map", s.scanner_device_button_map);
    read_bool(k, "scanner", "feedback-flash", s.scanner_feedback_flash);

    read_bool(k, "universal-access", "hover-click-enabled", s.hover_click_enabled);
    read_double(k, "universal-access", "hover-click-delay", s.hover_click_delay);
    read_int(k, "universal-access", "hover-click-motion-threshold", s.hover_click_motion_threshold);
    read_bool(k, "universal-access", "hide-click-type-window", s.hide_click_type_window);
    read_bool(k, "universal-access", "enable-click-type-window-on-exit", s.enable_click_type_window_on_exit);

    gsize n = 0;
    if (gchar** keys = g_key_file_get_keys(k, "snippets", &n, nullptr)) {
        for (gsize i = 0; i < n; ++i) {
            const auto idx = parse_int(keys[i]);
            auto v = get_string(k, "snippets", keys[i]);
            if (!idx || !v)
                continue;
            // "label|text" or just "text"
            const size_t bar = v->find('|');
            Snippet sn;
            if (bar == std::string::npos)
                sn.label = sn.text = *v;
            else {
                sn.label = v->substr(0, bar);
                sn.text = v->substr(bar + 1);
            }
            s.snippets[static_cast<int>(*idx)] = sn;
        }
        g_strfreev(keys);
    }
}

bool Config::save() const
{
    const fs::path file = user_config_file();
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);

    KeyFilePtr kf(g_key_file_new());
    GKeyFile* k = kf.get();
    const Settings& s = settings_;

    g_key_file_set_string(k, "main", "layout", s.layout.c_str());
    g_key_file_set_string(k, "main", "theme", s.theme.c_str());
    g_key_file_set_boolean(k, "main", "show-secondary-labels", s.show_secondary_labels);
    g_key_file_set_boolean(k, "main", "start-hidden", s.start_hidden);

    const char* action = s.default_key_action == KeyAction::SingleStroke ? "single-stroke" : "delayed-stroke";
    g_key_file_set_string(k, "keyboard", "default-key-action", action);
    std::string sticky;
    for (const auto& [group, behavior] : s.sticky_key_behavior)
        sticky += (sticky.empty() ? "" : ";") + group + "=" + behavior;
    g_key_file_set_string(k, "keyboard", "sticky-key-behavior", sticky.c_str());
    g_key_file_set_string(k, "keyboard", "long-press-delay", fmt_double(s.long_press_delay).c_str());
    g_key_file_set_string(k, "keyboard", "modifier-update-delay", fmt_double(s.modifier_update_delay).c_str());
    g_key_file_set_string(k, "keyboard", "sticky-key-release-delay",
                          fmt_double(s.sticky_key_release_delay).c_str());
    g_key_file_set_boolean(k, "keyboard", "touch-feedback-enabled", s.touch_feedback_enabled);
    g_key_file_set_integer(k, "keyboard", "touch-feedback-size", s.touch_feedback_size);
    g_key_file_set_boolean(k, "keyboard", "show-click-buttons", s.show_click_buttons);
    g_key_file_set_boolean(k, "keyboard", "audio-feedback-enabled", s.audio_feedback_enabled);
    g_key_file_set_boolean(k, "keyboard", "audio-feedback-place-in-space", s.audio_feedback_place_in_space);
    g_key_file_set_string(k, "keyboard", "popup-duration", fmt_double(s.popup_duration).c_str());
    const char* synth = s.key_synth == KeySynthKind::XTest    ? "xtest"
                        : s.key_synth == KeySynthKind::UInput ? "uinput"
                        : s.key_synth == KeySynthKind::Disabled   ? "none"
                                                              : "auto";
    g_key_file_set_string(k, "keyboard", "key-synth", synth);
    const char* pl = s.physical_layout == PhysicalLayout::Ansi  ? "ansi"
                     : s.physical_layout == PhysicalLayout::Iso ? "iso"
                                                                : "auto";
    g_key_file_set_string(k, "keyboard", "physical-layout", pl);

    g_key_file_set_boolean(k, "window", "force-to-top", s.force_to_top);

    g_key_file_set_boolean(k, "window", "window-state-sticky", s.window_state_sticky);
    g_key_file_set_integer(k, "window", "window-handles", s.window_handles);

    g_key_file_set_string(k, "window", "transparency", fmt_double(s.transparency).c_str());

    g_key_file_set_boolean(k, "window", "enable-inactive-transparency", s.enable_inactive_transparency);

    g_key_file_set_string(k, "window", "inactive-transparency", fmt_double(s.inactive_transparency).c_str());

    g_key_file_set_string(k, "window", "inactive-transparency-delay", fmt_double(s.inactive_transparency_delay).c_str());

    g_key_file_set_integer(k, "preferences", "current-page", s.current_settings_page);
    g_key_file_set_boolean(k, "window", "window-decoration", s.window_decoration);
    g_key_file_set_boolean(k, "window", "prevent-fullscreen", s.prevent_fullscreen);
    g_key_file_set_boolean(k, "window", "transparent-background", s.transparent_background);
    g_key_file_set_string(k, "window", "background-transparency", fmt_double(s.background_transparency).c_str());
    g_key_file_set_boolean(k, "window", "keep-aspect-ratio", s.keep_aspect_ratio);
    g_key_file_set_boolean(k, "window", "docking-enabled", s.docking_enabled);
    g_key_file_set_string(k, "window", "docking-edge", s.docking_edge == DockingEdge::Top ? "top" : "bottom");
    g_key_file_set_boolean(k, "window", "dock-expand", s.dock_expand);
    g_key_file_set_boolean(k, "window", "docking-shrink-workarea", s.docking_shrink_workarea);
    g_key_file_set_integer(k, "window", "dock-height", s.dock_height);
    write_geometry(k, "window.landscape", s.landscape);
    write_geometry(k, "window.portrait", s.portrait);

    g_key_file_set_boolean(k, "icon-palette", "enabled", s.icon_palette_enabled);
    g_key_file_set_integer(k, "icon-palette", "x", s.icon_palette_x);
    g_key_file_set_integer(k, "icon-palette", "y", s.icon_palette_y);
    g_key_file_set_integer(k, "icon-palette", "size", s.icon_palette_size);

    g_key_file_set_boolean(k, "auto-show", "enabled", s.auto_show_enabled);
    g_key_file_set_boolean(k, "auto-show", "hide-on-key-press", s.auto_show_hide_on_key_press);
    gchar pause[G_ASCII_DTOSTR_BUF_SIZE];  // whole seconds: "1800", not "1.8e+03"
    g_key_file_set_string(k, "auto-show", "hide-on-key-press-pause",
                          g_ascii_formatd(pause, sizeof(pause), "%g", s.auto_show_hide_on_key_press_pause));
    g_key_file_set_boolean(k, "auto-show", "keyboard-device-detection-enabled", s.auto_show_keyboard_device_detection);
    write_list(k, "auto-show", "keyboard-device-detection-exceptions", s.auto_show_keyboard_device_detection_exceptions);

    g_key_file_set_string(k, "typing-assistance", "active-language", s.active_language.c_str());
    write_list(k, "typing-assistance", "recent-languages", s.recent_languages);
    g_key_file_set_string(k, "typing-assistance", "spell-check-backend", s.spell_check_backend.c_str());
    g_key_file_set_boolean(k, "typing-assistance", "auto-capitalization", s.auto_capitalization);
    g_key_file_set_boolean(k, "typing-assistance", "auto-correction", s.auto_correction);
    g_key_file_set_boolean(k, "word-suggestions", "enabled", s.word_suggestions_enabled);
    g_key_file_set_boolean(k, "word-suggestions", "spelling-suggestions-enabled", s.spelling_suggestions_enabled);
    g_key_file_set_boolean(k, "word-suggestions", "auto-learn", s.auto_learn);
    g_key_file_set_string(k, "word-suggestions", "learning-behavior-paused",
                          s.learn_known_only_when_paused ? "known-only" : "nothing");
    g_key_file_set_boolean(k, "word-suggestions", "punctuation-assistance", s.punctuation_assistance);
    g_key_file_set_boolean(k, "word-suggestions", "accent-insensitive", s.accent_insensitive);
    g_key_file_set_integer(k, "word-suggestions", "max-word-choices", s.max_word_choices);
    write_list(k, "word-suggestions", "wordlist-buttons", s.wordlist_buttons);

    g_key_file_set_boolean(k, "main", "show-status-icon", s.show_status_icon);
    g_key_file_set_string(k, "main", "status-icon-provider", s.status_icon_provider.c_str());
    g_key_file_set_string(k, "main", "status-icon-left-click-action", s.status_icon_left_click_action.c_str());

    g_key_file_set_boolean(k, "scanner", "enabled", s.scanner_enabled);
    g_key_file_set_string(k, "scanner", "mode", s.scanner_mode.c_str());
    g_key_file_set_string(k, "scanner", "interval", fmt_double(s.scanner_interval).c_str());
    g_key_file_set_string(k, "scanner", "interval-fast", fmt_double(s.scanner_interval_fast).c_str());
    g_key_file_set_integer(k, "scanner", "cycles", s.scanner_cycles);
    g_key_file_set_integer(k, "scanner", "backtrack", s.scanner_backtrack);
    g_key_file_set_boolean(k, "scanner", "user-scan", s.scanner_user_scan);
    g_key_file_set_boolean(k, "scanner", "alternate", s.scanner_alternate);
    g_key_file_set_string(k, "scanner", "device-name", s.scanner_device_name.c_str());
    g_key_file_set_boolean(k, "scanner", "device-detach", s.scanner_device_detach);
    write_int_map(k, "scanner", "device-key-map", s.scanner_device_key_map);
    write_int_map(k, "scanner", "device-button-map", s.scanner_device_button_map);
    g_key_file_set_boolean(k, "scanner", "feedback-flash", s.scanner_feedback_flash);

    g_key_file_set_boolean(k, "universal-access", "hover-click-enabled", s.hover_click_enabled);
    g_key_file_set_string(k, "universal-access", "hover-click-delay", fmt_double(s.hover_click_delay).c_str());
    g_key_file_set_integer(k, "universal-access", "hover-click-motion-threshold", s.hover_click_motion_threshold);
    g_key_file_set_boolean(k, "universal-access", "hide-click-type-window", s.hide_click_type_window);
    g_key_file_set_boolean(k, "universal-access", "enable-click-type-window-on-exit",
                           s.enable_click_type_window_on_exit);

    for (const auto& [idx, sn] : s.snippets) {
        const std::string v = sn.label == sn.text ? sn.text : sn.label + "|" + sn.text;
        g_key_file_set_string(k, "snippets", std::to_string(idx).c_str(), v.c_str());
    }

    GError* error = nullptr;
    if (!g_key_file_save_to_file(k, file.c_str(), &error)) {
        OB_ERROR(LOG, "failed to save '", file.string(), "': ", error ? error->message : "?");
        if (error)
            g_error_free(error);
        return false;
    }
    return true;
}

std::optional<fs::path> Config::find_layout(const std::string& name) const
{
    const fs::path p(name);
    if (p.has_parent_path() || p.extension() == ".onboard") {
        if (fs::exists(p))
            return p;
    }
    for (const auto& dir : layout_dirs()) {
        const fs::path candidate = dir / (name + ".onboard");
        if (fs::exists(candidate))
            return candidate;
    }
    // match by layout id, case-insensitively
    for (const auto& info : list_layouts())
        if (to_lower(info.id) == to_lower(name))
            return info.filename;
    return std::nullopt;
}

std::optional<fs::path> Config::find_theme(const std::string& name) const
{
    const fs::path p(name);
    if (p.has_parent_path() || p.extension() == ".theme") {
        if (fs::exists(p))
            return p;
    }
    for (const auto& dir : theme_dirs()) {
        const fs::path candidate = dir / (name + ".theme");
        if (fs::exists(candidate))
            return candidate;
    }
    for (const auto& [base, display] : list_themes())
        if (to_lower(base) == to_lower(name) || to_lower(display) == to_lower(name))
            for (const auto& dir : theme_dirs())
                if (fs::exists(dir / (base + ".theme")))
                    return dir / (base + ".theme");
    return std::nullopt;
}

std::optional<fs::path> Config::find_color_scheme(const std::string& basename) const
{
    for (const auto& dir : theme_dirs()) {
        const fs::path candidate = dir / (basename + ".colors");
        if (fs::exists(candidate))
            return candidate;
    }
    return std::nullopt;
}

std::vector<LayoutInfo> Config::list_layouts() const
{
    std::vector<LayoutInfo> result;
    std::set<std::string> seen;
    for (const auto& dir : layout_dirs()) {
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.path().extension() != ".onboard")
                continue;
            const std::string stem = entry.path().stem().string();
            if (!seen.insert(stem).second)
                continue;  // user layouts hide system layouts
            if (auto info = read_layout_info(entry.path()))
                result.push_back(*info);
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return result;
}

std::vector<std::pair<std::string, std::string>> Config::list_themes() const
{
    std::vector<std::pair<std::string, std::string>> result;
    std::set<std::string> seen;
    for (const auto& dir : theme_dirs()) {
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.path().extension() != ".theme")
                continue;
            const std::string stem = entry.path().stem().string();
            if (!seen.insert(stem).second)
                continue;
            if (auto t = Theme::load(entry.path()))
                result.emplace_back(stem, t->name);
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

}  // namespace onboard
