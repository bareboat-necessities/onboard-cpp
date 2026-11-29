// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rule based color schemes (.colors files). Port of Onboard/Appearance.py.

#pragma once

#include "color.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace onboard {

/// Key state flags as Onboard passes them to the color scheme, e.g.
/// {"pressed": true, "active": false, ..., "sensitive": true}.
using KeyState = std::map<std::string, bool, std::less<>>;

/// Everything the color scheme needs to know about a key.
struct ColorQuery {
    std::string theme_id;
    std::string id;
    bool is_key = true;
    bool is_prediction_key = false;
    bool is_correction_key = false;
    bool is_layer_button = false;
    std::string similar_layer_theme_id;  // e.g. "layer.wordlist"
    std::optional<int> layer_index;      // index for layer buttons, if numbered
    KeyState state;
};

class ColorScheme {
public:
    struct Node {
        enum class Kind { Root, Window, Layer, Icon, KeyGroup, Color };
        Kind kind = Kind::Root;
        std::string id;
        std::string window_type;            // Window
        std::vector<std::string> key_ids;   // KeyGroup
        std::string element;                // Color
        std::optional<std::array<double, 3>> rgb;
        std::optional<double> opacity;
        KeyState state;                     // Color
        Node* parent = nullptr;
        std::vector<std::unique_ptr<Node>> items;

        const Node* find_key_id(std::string_view key_id) const;
        bool matches(std::string_view element, const KeyState& key_state) const;
        /// Walk key groups up to the root collecting rgb and opacity.
        std::pair<std::optional<std::array<double, 3>>, std::optional<double>>
        find_element_color(std::string_view element, const KeyState& key_state) const;
    };

    static std::optional<ColorScheme> load(const std::filesystem::path& filename);

    const std::string& name() const { return name_; }
    const std::filesystem::path& filename() const { return filename_; }
    std::string basename() const { return filename_.stem().string(); }

    // --- editing (theme dialog) ----------------------------------------------------
    /// Color of the default key group for a state, without a key.
    Rgba default_key_rgba(std::string_view element, const KeyState& state) const;
    /// Set it; state specific rules go first so they win.
    void set_default_key_rgba(const std::string& element, KeyState state, const Rgba& rgba);
    void set_layer_fill_rgba(int layer_index, const Rgba& rgba);
    /// Write format 2.0 to file, which becomes this scheme's file.
    bool save(const std::filesystem::path& file, const std::string& name);
    ColorScheme clone() const;

    Rgba key_rgba(const ColorQuery& q, std::string_view element) const;
    Rgba window_rgba(std::string_view window_type, std::string_view element) const;
    Rgba layer_fill_rgba(int layer_index) const;
    Rgba icon_rgba(std::string_view element) const;

    ColorScheme() = default;
    ColorScheme(ColorScheme&&) noexcept = default;
    ColorScheme& operator=(ColorScheme&&) noexcept = default;

private:
    Rgba key_default_rgba(const ColorQuery& q, std::string_view element) const;
    Rgba insensitive_color(const ColorQuery& q, std::string_view element) const;
    const Node* default_key_group() const;

    std::string name_;
    std::filesystem::path filename_;
    std::unique_ptr<Node> root_;
};

}  // namespace onboard
