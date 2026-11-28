// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "theme.hpp"

#include "log.hpp"
#include "util.hpp"

#include <pugixml.hpp>

#include <cmath>

namespace onboard {

KeyStyle key_style_from_string(std::string_view s)
{
    if (s == "gradient")
        return KeyStyle::Gradient;
    if (s == "dish")
        return KeyStyle::Dish;
    return KeyStyle::Flat;
}

std::string_view to_string(KeyStyle s)
{
    switch (s) {
    case KeyStyle::Gradient:
        return "gradient";
    case KeyStyle::Dish:
        return "dish";
    case KeyStyle::Flat:
        break;
    }
    return "flat";
}

namespace {

// Text of the first descendant element named tag, like Onboard's xml_get_text().
std::optional<std::string> get_text(const pugi::xml_node& root, const char* tag)
{
    pugi::xpath_node xn = root.select_node((std::string(".//") + tag).c_str());
    if (!xn)
        return std::nullopt;
    std::string text;
    for (pugi::xml_node child : xn.node().children())
        if (child.type() == pugi::node_pcdata || child.type() == pugi::node_cdata)
            text += child.value();
    return std::string(trim(text));
}

}  // namespace

std::optional<Theme> Theme::load(const std::filesystem::path& filename)
{
    pugi::xml_document doc;
    const pugi::xml_parse_result res = doc.load_file(filename.c_str());
    if (!res) {
        OB_ERROR("Theme", "Error loading theme '", filename.string(), "': ", res.description());
        return std::nullopt;
    }
    const pugi::xml_node root = doc.document_element();
    Theme theme;
    theme.filename = filename;
    theme.name = root.attribute("name").as_string(theme.basename().c_str());

    const Version format = root.attribute("format") ? Version::from_string(root.attribute("format").value())
                                                    : Version{1, 0};

    if (auto t = get_text(root, "color_scheme"))
        theme.color_scheme_basename = *t;

    if (pugi::xpath_node overrides = root.select_node(".//key_label_overrides")) {
        for (pugi::xml_node key : overrides.node().children("key")) {
            const char* id = key.attribute("id").value();
            if (*id)
                theme.key_label_overrides[id] = {key.attribute("label").value(), key.attribute("group").value()};
        }
    }

    auto read_double = [&](const char* tag, double& out) {
        if (auto t = get_text(root, tag)) {
            if (auto v = parse_double(*t))
                out = *v;
        }
    };
    read_double("background_gradient", theme.background_gradient);
    if (auto t = get_text(root, "key_style"))
        theme.key_style = key_style_from_string(*t);
    read_double("roundrect_radius", theme.roundrect_radius);
    read_double("key_size", theme.key_size);
    read_double("key_stroke_width", theme.key_stroke_width);
    read_double("key_fill_gradient", theme.key_fill_gradient);
    read_double("key_stroke_gradient", theme.key_stroke_gradient);
    read_double("key_gradient_direction", theme.key_gradient_direction);
    if (auto t = get_text(root, "key_label_font"))
        theme.key_label_font = *t;
    read_double("key_shadow_strength", theme.key_shadow_strength);
    read_double("key_shadow_size", theme.key_shadow_size);

    // upgrade from format 1.0: direction was 0..360 ccw, is now -180..180 cw
    if (format < Version{1, 1}) {
        double m = std::fmod(theme.key_gradient_direction, 360.0);
        if (m < 0.0)
            m += 360.0;  // Python modulo semantics
        double v = -m;
        if (v <= -180.0)
            v += 360.0;
        theme.key_gradient_direction = v;
    }

    return theme;
}

}  // namespace onboard
