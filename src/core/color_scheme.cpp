// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "color_scheme.hpp"

#include "log.hpp"
#include "util.hpp"

#include <pugixml.hpp>

#include <cmath>
#include <set>
#include <stdexcept>

namespace onboard {

using Node = ColorScheme::Node;
using Kind = ColorScheme::Node::Kind;

// ---------------------------------------------------------------------------
// Node
// ---------------------------------------------------------------------------

const Node* Node::find_key_id(std::string_view key_id) const
{
    if (kind == Kind::KeyGroup) {
        for (const auto& id : key_ids)
            if (id == key_id)
                return this;
    }
    for (const auto& child : items)
        if (const Node* n = child->find_key_id(key_id))
            return n;
    return nullptr;
}

bool Node::matches(std::string_view elem, const KeyState& key_state) const
{
    if (element != elem)
        return false;

    for (const auto& [attr, value] : key_state) {
        // By default the fill color applies only to the plain state, i.e.
        // unspecified states are considered False. All other elements match
        // any state permutation unless told otherwise.
        bool default_value = value;  // "don't care"
        const bool specified = state.find(attr) != state.end();
        if (!specified) {
            if (elem == "fill" &&
                (attr == "active" || attr == "locked" || attr == "pressed" || attr == "scanned" || attr == "hover"))
                default_value = false;
            if ((elem == "label" || elem == "secondary-label") &&
                (attr == "insensitive" || attr == "pressed" || attr == "hover"))
                default_value = false;
            if (elem == "stroke" && (attr == "hover" || attr == "pressed"))
                default_value = false;
        }
        const auto it = state.find(attr);
        const bool v = it != state.end() ? it->second : default_value;
        if (v != value)
            return false;
    }
    return true;
}

namespace {
template <typename F>
void for_each_depth_first(const Node& node, F&& f)
{
    for (const auto& child : node.items)
        for_each_depth_first(*child, f);
    f(node);
}
}  // namespace

std::pair<std::optional<std::array<double, 3>>, std::optional<double>>
Node::find_element_color(std::string_view elem, const KeyState& key_state) const
{
    std::optional<std::array<double, 3>> rgb;
    std::optional<double> opacity;

    for (const Node* group = this; group; group = group->parent) {
        if (group->kind != Kind::KeyGroup)
            continue;
        for (const auto& child : group->items) {
            if (child->kind != Kind::Color)
                continue;
            bool done = false;
            for_each_depth_first(*child, [&](const Node& color) {
                if (done || color.kind != Kind::Color)
                    return;
                if (color.matches(elem, key_state)) {
                    if (!rgb)
                        rgb = color.rgb;
                    if (!opacity)
                        opacity = color.opacity;
                    if (rgb && opacity)
                        done = true;
                }
            });
            if (done)
                return {rgb, opacity};
        }
    }
    return {rgb, opacity};
}

// ---------------------------------------------------------------------------
// Loading
// ---------------------------------------------------------------------------

namespace {

std::optional<std::array<double, 3>> parse_rgb(const char* value)
{
    if (auto c = parse_hex_color(value))
        return std::array<double, 3>{c->r, c->g, c->b};
    return std::nullopt;
}

// Key ids are sequences like "LFSH", "F1", "DELE.next-to-backspace".
std::vector<std::string> parse_key_ids(std::string_view text)
{
    auto is_word = [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-' || c >= 0x80; };
    std::vector<std::string> ids;
    size_t i = 0;
    while (i < text.size()) {
        if (!is_word(static_cast<unsigned char>(text[i]))) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < text.size() && is_word(static_cast<unsigned char>(text[j])))
            ++j;
        if (j + 1 < text.size() && text[j] == '.' && is_word(static_cast<unsigned char>(text[j + 1]))) {
            ++j;
            while (j < text.size() && is_word(static_cast<unsigned char>(text[j])))
                ++j;
        }
        ids.emplace_back(text.substr(i, j - i));
        i = j;
    }
    return ids;
}

void parse_state_attribute(const pugi::xml_node& node, const char* name, KeyState& state)
{
    if (pugi::xml_attribute a = node.attribute(name)) {
        const bool value = std::string_view(a.value()) == "true";
        state[name] = value;
        if (std::string_view(name) == "locked" && value)
            state["active"] = true;  // locked implies active
    }
}

std::vector<std::unique_ptr<Node>> parse_tree(const pugi::xml_node& dom, Node* parent, std::set<std::string>& used_keys)
{
    std::vector<std::unique_ptr<Node>> items;
    for (pugi::xml_node child : dom.children()) {
        if (child.type() != pugi::node_element)
            continue;
        const std::string_view tag = child.name();
        auto item = std::make_unique<Node>();
        if (tag == "window") {
            item->kind = Kind::Window;
            item->window_type = child.attribute("type").value();
        }
        else if (tag == "layer") {
            item->kind = Kind::Layer;
        }
        else if (tag == "icon") {
            item->kind = Kind::Icon;
        }
        else if (tag == "key_group") {
            item->kind = Kind::KeyGroup;
            std::string text;
            for (pugi::xml_node t : child.children())
                if (t.type() == pugi::node_pcdata)
                    text += t.value();
            item->key_ids = parse_key_ids(text);
            for (const auto& id : item->key_ids) {
                if (!used_keys.insert(id).second)
                    throw std::runtime_error("Duplicate key_id '" + id +
                                             "' found in color scheme file. Key_ids must occur only once.");
            }
        }
        else if (tag == "color") {
            item->kind = Kind::Color;
            item->element = child.attribute("element").value();
            if (pugi::xml_attribute a = child.attribute("rgb"))
                item->rgb = parse_rgb(a.value());
            if (pugi::xml_attribute a = child.attribute("opacity"))
                item->opacity = parse_double(a.value());
            for (const char* s : {"prelight", "pressed", "active", "locked", "insensitive", "scanned", "hover"})
                parse_state_attribute(child, s, item->state);
        }
        else {
            continue;
        }
        if (pugi::xml_attribute a = child.attribute("id"))
            item->id = a.value();
        item->parent = parent;
        item->items = parse_tree(child, item.get(), used_keys);
        items.push_back(std::move(item));
    }
    return items;
}

// Color schemes before Onboard 0.97 (format 1.0).
std::vector<std::unique_ptr<Node>> parse_legacy(const pugi::xml_node& dom)
{
    static const char* const attribs[] = {
        "fill",           "hovered",        "pressed",        "pressed-latched", "pressed-locked",
        "latched",        "locked",         "scanned",        "stroke",          "stroke-hovered",
        "stroke-pressed", "stroke-pressed-latched",           "stroke-pressed-locked",
        "stroke-latched", "stroke-locked",  "stroke-scanned", "label",           "label-hovered",
        "label-pressed",  "label-pressed-latched",            "label-pressed-locked",
        "label-latched",  "label-locked",   "label-scanned",  "dwell-progress"};

    std::vector<std::unique_ptr<Node>> items;

    auto layers = dom.select_nodes(".//layer");
    if (layers.empty())
        layers = dom.select_nodes(".//pane");
    for (const auto& xn : layers) {
        auto color = std::make_unique<Node>();
        color->kind = Kind::Color;
        color->element = "background";
        if (pugi::xml_attribute a = xn.node().attribute("fill"))
            color->rgb = parse_rgb(a.value());
        if (pugi::xml_attribute a = xn.node().attribute("fill-opacity"))
            color->opacity = parse_double(a.value());
        auto layer = std::make_unique<Node>();
        layer->kind = Kind::Layer;
        color->parent = layer.get();
        layer->items.push_back(std::move(color));
        items.push_back(std::move(layer));
    }

    std::set<std::string> used;
    std::unique_ptr<Node> root_group;
    std::vector<std::unique_ptr<Node>> groups;
    for (const auto& xn : dom.select_nodes(".//key_group")) {
        const pugi::xml_node group = xn.node();
        const bool is_default = static_cast<bool>(group.attribute("default"));
        std::string text;
        for (pugi::xml_node t : group.children())
            if (t.type() == pugi::node_pcdata)
                text += t.value();
        auto kg = std::make_unique<Node>();
        kg->kind = Kind::KeyGroup;
        kg->key_ids = parse_key_ids(text);
        for (const auto& id : kg->key_ids)
            if (!used.insert(id).second)
                throw std::runtime_error("Duplicate key_id '" + id + "' found in color scheme file.");

        for (const char* attrib : attribs) {
            std::optional<std::array<double, 3>> rgb;
            std::optional<double> opacity;
            if (pugi::xml_attribute a = group.attribute(attrib))
                rgb = parse_rgb(a.value());
            if (pugi::xml_attribute a = group.attribute((std::string(attrib) + "-opacity").c_str()))
                opacity = parse_double(a.value());
            if (!rgb && !opacity)
                continue;

            std::string_view at = attrib;
            std::string element = "fill";
            for (const char* e : {"fill", "stroke", "label", "dwell-progress"}) {
                if (at.starts_with(e)) {
                    element = e;
                    break;
                }
            }
            std::string state_attrib;
            if (at.starts_with(element)) {
                state_attrib = std::string(at.substr(element.size()));
                if (!state_attrib.empty() && state_attrib.front() == '-')
                    state_attrib.erase(0, 1);
            }
            else {
                state_attrib = std::string(at);
            }
            auto color = std::make_unique<Node>();
            color->kind = Kind::Color;
            color->element = element;
            color->rgb = rgb;
            color->opacity = opacity;
            if (!state_attrib.empty())
                color->state[state_attrib] = true;
            color->parent = kg.get();
            kg->items.push_back(std::move(color));
        }
        if (is_default)
            root_group = std::move(kg);
        else
            groups.push_back(std::move(kg));
    }
    if (root_group) {
        for (auto& g : groups) {
            g->parent = root_group.get();
            root_group->items.push_back(std::move(g));
        }
        items.push_back(std::move(root_group));
    }
    return items;
}

}  // namespace

std::optional<ColorScheme> ColorScheme::load(const std::filesystem::path& filename)
{
    pugi::xml_document doc;
    const pugi::xml_parse_result res = doc.load_file(filename.c_str());
    if (!res) {
        OB_ERROR("ColorScheme", "Error loading color scheme '", filename.string(), "': ", res.description());
        return std::nullopt;
    }
    const pugi::xml_node dom = doc.document_element();

    ColorScheme scheme;
    scheme.filename_ = filename;
    scheme.name_ = dom.attribute("name").as_string(filename.stem().c_str());
    scheme.root_ = std::make_unique<Node>();
    scheme.root_->kind = Kind::Root;

    const Version format =
        dom.attribute("format") ? Version::from_string(dom.attribute("format").value()) : Version{1, 0};
    try {
        std::vector<std::unique_ptr<Node>> items;
        if (format >= Version{2, 0}) {
            std::set<std::string> used;
            items = parse_tree(dom, scheme.root_.get(), used);
        }
        else {
            OB_WARN("ColorScheme", "Loading legacy color scheme format '", format.to_string(), "': ",
                    filename.string());
            items = parse_legacy(dom);
        }
        for (auto& item : items)
            item->parent = scheme.root_.get();
        scheme.root_->items = std::move(items);
    }
    catch (const std::exception& ex) {
        OB_ERROR("ColorScheme", "Error loading color scheme '", filename.string(), "': ", ex.what());
        return std::nullopt;
    }
    return scheme;
}

// ---------------------------------------------------------------------------
// Color lookup
// ---------------------------------------------------------------------------

const Node* ColorScheme::default_key_group() const
{
    for (const auto& child : root_->items)
        if (child->kind == Kind::KeyGroup)
            return child.get();
    return nullptr;
}

Rgba ColorScheme::key_rgba(const ColorQuery& q, std::string_view element) const
{
    std::optional<std::array<double, 3>> rgb, root_rgb;
    std::optional<double> opacity, root_opacity;

    // Try the theme_id first, then fall back to the generic id.
    std::vector<std::string> ids{q.theme_id, q.id};
    if (q.is_key) {
        if (q.id == "correctionsbg" || q.id == "predictionsbg")
            ids.emplace_back("wordlist");
        else if (q.is_prediction_key)
            ids.emplace_back("prediction");
        else if (q.is_correction_key)
            ids.emplace_back("correction");
        else if (q.is_layer_button) {
            ids.push_back(q.similar_layer_theme_id);
            ids.emplace_back("layer");
        }
    }

    for (const auto& id : ids) {
        if (id.empty())
            continue;
        if (const Node* group = root_->find_key_id(id)) {
            std::tie(rgb, opacity) = group->find_element_color(element, q.state);
            break;
        }
    }

    if (const Node* root_group = default_key_group())
        std::tie(root_rgb, root_opacity) = root_group->find_element_color(element, q.state);

    // Layer buttons don't take their fill from the root group; they want
    // the layer fill color (via key_default_rgba()).
    if (q.is_key && ((element == "fill" && q.is_layer_button) || (element == "label" && q.is_correction_key))) {
        if (rgb && !opacity)
            opacity = root_opacity.value_or(1.0);
    }
    else {
        if (!rgb)
            rgb = root_rgb;
        if (!opacity)
            opacity = root_opacity;
    }

    Rgba result;
    if (rgb) {
        result.r = (*rgb)[0];
        result.g = (*rgb)[1];
        result.b = (*rgb)[2];
    }
    if (!rgb || !opacity) {
        const Rgba def = key_default_rgba(q, element);
        if (!rgb) {
            result.r = def.r;
            result.g = def.g;
            result.b = def.b;
        }
        result.a = opacity ? *opacity : def.a;
    }
    else {
        result.a = *opacity;
    }
    return result;
}

Rgba ColorScheme::key_default_rgba(const ColorQuery& q, std::string_view element) const
{
    static constexpr Rgba fill{0.9, 0.85, 0.7, 1.0};
    static constexpr Rgba prelight{0.0, 0.0, 0.0, 1.0};
    static constexpr Rgba active{0.5, 0.5, 0.5, 1.0};
    static constexpr Rgba locked{1.0, 0.0, 0.0, 1.0};
    static constexpr Rgba scanned{0.45, 0.45, 0.7, 1.0};
    static constexpr Rgba stroke{0.0, 0.0, 0.0, 1.0};
    static constexpr Rgba label{0.0, 0.0, 0.0, 1.0};
    static constexpr Rgba secondary_label{0.5, 0.5, 0.5, 1.0};
    static constexpr Rgba dwell_progress{0.82, 0.19, 0.25, 1.0};
    static constexpr Rgba correction_label{1.0, 0.5, 0.5, 1.0};
    static constexpr Rgba hover{0.9, 0.85, 0.7, 1.0};

    auto state = [&](const char* name) {
        const auto it = q.state.find(name);
        return it != q.state.end() && it->second;
    };
    auto any_state = [&] {
        for (const auto& [k, v] : q.state)
            if (v)
                return true;
        return false;
    };

    if (element == "fill") {
        if (q.is_key && q.is_layer_button && !any_state()) {
            // Default fill of layer buttons is the layer fill color.
            return layer_fill_rgba(q.layer_index.value_or(0));
        }
        if (state("pressed")) {
            ColorQuery unpressed = q;
            unpressed.state["pressed"] = false;
            const Rgba c = key_rgba(unpressed, element);
            // A slightly darker or brighter variation of the unpressed color.
            const double l = rgb_to_hls(c.r, c.g, c.b).l;
            const double amount = -(std::log((l + .001) * (1 - (l - .001)))) * 0.05 + 0.08;
            return brighten(l < .5 ? +amount : -amount, c);
        }
        if (state("scanned")) {
            Rgba c = scanned;
            // Blend scanned color with the non-scanned color for active keys.
            if (state("active")) {
                ColorQuery inactive = q;
                inactive.state["active"] = false;
                inactive.state["locked"] = false;
                const Rgba s = key_rgba(inactive, element);
                ColorQuery unscanned = q;
                unscanned.state["scanned"] = false;
                const Rgba f = key_rgba(unscanned, element);
                c = {(s.r + f.r) / 2, (s.g + f.g) / 2, (s.b + f.b) / 2, (s.a + f.a) / 2};
            }
            return c;
        }
        if (state("prelight"))
            return prelight;
        if (state("locked"))
            return locked;
        if (state("active"))
            return active;
        if (state("hover"))
            return hover;
        return fill;
    }
    if (element == "stroke")
        return state("hover") ? hover : stroke;
    if (element == "label") {
        Rgba c = q.is_correction_key ? correction_label : label;
        if (state("hover"))
            c = hover;
        if (state("insensitive"))
            c = insensitive_color(q, element);
        return c;
    }
    if (element == "secondary-label") {
        if (state("insensitive"))
            return insensitive_color(q, element);
        return secondary_label;
    }
    if (element == "dwell-progress")
        return dwell_progress;
    return {0.0, 0.0, 0.0, 1.0};
}

Rgba ColorScheme::insensitive_color(const ColorQuery& q, std::string_view element) const
{
    ColorQuery sensitive = q;
    sensitive.state["insensitive"] = false;
    const Rgba f = key_rgba(sensitive, "fill");
    const Rgba c = key_rgba(sensitive, element);
    const double lf = rgb_to_hls(f.r, f.g, f.b).l;
    const double ll = rgb_to_hls(c.r, c.g, c.b).l;
    // Leave only a third of the lightness difference between label and fill.
    return brighten(-(ll - lf) * 2.0 / 3.0, c);
}

Rgba ColorScheme::window_rgba(std::string_view window_type, std::string_view element) const
{
    for (const auto& item : root_->items) {
        if (item->kind != Kind::Window || item->window_type != window_type)
            continue;
        for (const auto& c : item->items) {
            if (c->kind == Kind::Color && c->element == element) {
                const auto rgb = c->rgb.value_or(std::array<double, 3>{1.0, 1.0, 1.0});
                return {rgb[0], rgb[1], rgb[2], c->opacity.value_or(1.0)};
            }
        }
        break;
    }
    return {1.0, 1.0, 1.0, 1.0};
}

Rgba ColorScheme::layer_fill_rgba(int layer_index) const
{
    std::vector<const Node*> layers;
    for (const auto& item : root_->items)
        if (item->kind == Kind::Layer)
            layers.push_back(item.get());

    // Without a definition for this index repeat the last layer color.
    layer_index = std::min(layer_index, static_cast<int>(layers.size()) - 1);
    std::optional<std::array<double, 3>> rgb;
    std::optional<double> opacity;
    if (layer_index >= 0) {
        for (const auto& c : layers[static_cast<size_t>(layer_index)]->items) {
            if (c->kind == Kind::Color && c->element == "background") {
                rgb = c->rgb;
                opacity = c->opacity;
                break;
            }
        }
    }
    const auto v = rgb.value_or(std::array<double, 3>{0.5, 0.5, 0.5});
    return {v[0], v[1], v[2], opacity.value_or(1.0)};
}

Rgba ColorScheme::icon_rgba(std::string_view element) const
{
    std::optional<std::array<double, 3>> rgb;
    std::optional<double> opacity;
    for (const auto& icon : root_->items) {
        if (icon->kind != Kind::Icon)
            continue;
        for (const auto& c : icon->items) {
            if (c->kind == Kind::Color && c->element == element) {
                rgb = c->rgb;
                opacity = c->opacity;
                break;
            }
        }
    }
    const auto v = rgb.value_or(std::array<double, 3>{0.88, 0.88, 0.88});
    return {v[0], v[1], v[2], opacity.value_or(1.0)};
}

}  // namespace onboard
