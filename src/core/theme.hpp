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
    /// Write a .theme file (format 1.3, like Onboard's Theme.save_as()).
    bool save(const std::filesystem::path& filename) const;

    bool operator==(const Theme& o) const
    {
        return name == o.name && color_scheme_basename == o.color_scheme_basename &&
               background_gradient == o.background_gradient && key_style == o.key_style &&
               roundrect_radius == o.roundrect_radius && key_size == o.key_size &&
               key_stroke_width == o.key_stroke_width && key_fill_gradient == o.key_fill_gradient &&
               key_stroke_gradient == o.key_stroke_gradient && key_gradient_direction == o.key_gradient_direction &&
               key_label_font == o.key_label_font && key_shadow_strength == o.key_shadow_strength &&
               key_shadow_size == o.key_shadow_size && overrides_equal(o);
    }

private:
    bool overrides_equal(const Theme& o) const
    {
        if (key_label_overrides.size() != o.key_label_overrides.size())
            return false;
        for (const auto& [id, lo] : key_label_overrides) {
            const auto it = o.key_label_overrides.find(id);
            if (it == o.key_label_overrides.end() || it->second.label != lo.label || it->second.group != lo.group)
                return false;
        }
        return true;
    }
};

}  // namespace onboard
