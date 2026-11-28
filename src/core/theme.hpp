// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Theme: visual parameters of the keyboard. Port of Onboard/Appearance.py.

#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace onboard {

enum class KeyStyle { Flat, Gradient, Dish };

KeyStyle key_style_from_string(std::string_view s);
std::string_view to_string(KeyStyle s);

struct LabelOverride {
    std::string label;
    std::string group;
};

struct Theme {
    std::string name;
    std::filesystem::path filename;

    std::string color_scheme_basename;
    double background_gradient = 0.0;
    KeyStyle key_style = KeyStyle::Flat;
    double roundrect_radius = 0.0;
    double key_size = 100.0;
    double key_stroke_width = 100.0;
    double key_fill_gradient = 0.0;
    double key_stroke_gradient = 0.0;
    double key_gradient_direction = 0.0;
    std::string key_label_font;
    std::map<std::string, LabelOverride> key_label_overrides;
    double key_shadow_strength = 0.0;
    double key_shadow_size = 0.0;

    std::string basename() const { return filename.stem().string(); }

    /// Load a .theme file. Returns nullopt (and logs) on errors.
    static std::optional<Theme> load(const std::filesystem::path& filename);
};

}  // namespace onboard
