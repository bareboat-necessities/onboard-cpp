// Copyright © 2008-2009 Chris Jones <tortoise@tortuga>
// Copyright © 2010 Francesco Fumanti <francesco.fumanti@gmx.net>
// Copyright © 2011-2016 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "layout_loader.hpp"

#include "log.hpp"
#include "util.hpp"

#include <pugixml.hpp>

#include <map>
#include <set>

namespace fs = std::filesystem;

namespace onboard {

namespace {

constexpr std::string_view LOG = "LayoutLoader";

struct SvgNode {
    std::string id;
    Rect bounds;
    std::optional<KeyPath> path;
    std::vector<SvgNode> children;

    std::pair<Rect, std::optional<KeyGeometry>> extract_key_params() const
    {
        std::vector<const SvgNode*> nodes;
        if (!children.empty()) {
            for (size_t i = 0; i < children.size() && i < 2; ++i)
                nodes.push_back(&children[i]);
        }
        else {
            nodes.push_back(this);
        }
        std::vector<KeyPath> paths;
        for (const SvgNode* n : nodes)
            if (n->path)
                paths.push_back(*n->path);
        std::optional<KeyGeometry> geometry;
        if (!paths.empty())
            geometry = KeyGeometry::from_paths(std::move(paths));
        return {nodes[0]->bounds, std::move(geometry)};
    }
};

std::string_view local_name(const pugi::xml_node& node)
{
    std::string_view n = node.name();
    const size_t pos = n.find(':');
    return pos == std::string_view::npos ? n : n.substr(pos + 1);
}

double attr_double(const pugi::xml_node& node, const char* name)
{
    return parse_double(node.attribute(name).value()).value_or(0.0);
}

AttrMap attributes_of(const pugi::xml_node& node)
{
    AttrMap m;
    for (pugi::xml_attribute a : node.attributes())
        m[a.name()] = a.value();
    return m;
}

const std::string* get_attr(const AttrMap& m, std::string_view name)
{
    const auto it = m.find(name);
    return it != m.end() ? &it->second : nullptr;
}

std::vector<SvgNode> parse_svg(const pugi::xml_node& node)
{
    std::vector<SvgNode> nodes;
    for (pugi::xml_node child : node.children()) {
        if (child.type() != pugi::node_element)
            continue;
        const std::string_view tag = local_name(child);
        if (tag == "rect" || tag == "path" || tag == "g") {
            SvgNode sn;
            sn.id = child.attribute("id").value();
            if (tag == "rect") {
                sn.bounds = {attr_double(child, "x"), attr_double(child, "y"), attr_double(child, "width"),
                             attr_double(child, "height")};
            }
            else if (tag == "path") {
                const char* d = child.attribute("d").value();
                try {
                    sn.path = KeyPath::from_svg_path(d);
                }
                catch (const std::exception& ex) {
                    throw LayoutFileError("while reading geometry with id '" + sn.id + "': " + ex.what());
                }
                sn.bounds = sn.path->bounds();
                if (sn.bounds.is_empty())
                    throw LayoutFileError("empty bounding box of svg path while reading geometry with id '" + sn.id +
                                          "': '" + d + "'");
            }
            else {
                sn.children = parse_svg(child);
            }
            nodes.push_back(std::move(sn));
        }
        auto sub = parse_svg(child);
        nodes.insert(nodes.end(), std::make_move_iterator(sub.begin()), std::make_move_iterator(sub.end()));
    }
    return nodes;
}

struct PhysicalOverrides {
    std::map<std::string, std::string, std::less<>> svg_id_remap;
    std::set<std::string, std::less<>> hidden_keys;
};

const PhysicalOverrides& ansi_overrides()
{
    static const PhysicalOverrides o{{{"RTRN", "RTRN_ansi"}, {"BKSL", "BKSL_ansi"}, {"LFSH", "LFSH_ansi"}},
                                     {"LSGT"}};
    return o;
}

class Loader {
public:
    Loader(const LayoutLoadOptions& options, SystemKeyboardLayout sys, fs::path root_layout_dir)
        : opt_(options), sys_(std::move(sys)), root_layout_dir_(std::move(root_layout_dir))
    {
    }

    /// Load or include a layout file at any depth level.
    std::unique_ptr<LayoutPanel> load(const fs::path& filename, const LayoutItem* parent_item)
    {
        layout_filename_ = filename;
        pugi::xml_document doc;
        const pugi::xml_parse_result res = doc.load_file(filename.c_str());
        if (!res) {
            if (!fs::exists(filename)) {
                OB_WARN(LOG, "Failed to open '", filename.string(), "'");
                return nullptr;
            }
            throw LayoutFileError("error loading '" + filename.string() + "': " + res.description());
        }
        const pugi::xml_node dom = doc.document_element();

        format_ = LAYOUT_FORMAT_LEGACY;
        if (pugi::xml_attribute a = dom.attribute("format"))
            format_ = Version::from_string(a.value());

        auto root = std::make_unique<LayoutPanel>();
        root->id = "__root__";
        // Allow skipping svg filenames in includes.
        if (parent_item)
            root->filename = parent_item->get_filename();

        if (format_ >= LAYOUT_FORMAT_LAYOUT_TREE) {
            parse_dom_node(dom, *root);
        }
        else {
            throw LayoutFileError("legacy layout format " + format_.to_string() + " of '" + filename.string() +
                                  "' isn't supported, please upgrade it with Onboard 1.x");
        }
        return root;
    }

private:
    const PhysicalOverrides* layout_overrides() const
    {
        bool ansi = false;
        switch (opt_.physical_layout) {
        case PhysicalLayout::Ansi:
            ansi = true;
            break;
        case PhysicalLayout::Iso:
            ansi = false;
            break;
        case PhysicalLayout::Auto:
            ansi = sys_.model == "pc104" || sys_.model == "pc101";
            break;
        }
        return ansi ? &ansi_overrides() : nullptr;
    }

    void parse_dom_node(const pugi::xml_node& dom_node, LayoutItem& parent)
    {
        std::set<std::string> loaded_ids;

        for (pugi::xml_node child : dom_node.children()) {
            if (child.type() != pugi::node_element)
                continue;

            // Skip items with non-matching keyboard layout string. Items with
            // the same id are processed top to bottom, the first match wins.
            bool can_load = false;
            pugi::xml_attribute id_attr = child.attribute("id");
            if (!id_attr) {
                can_load = true;
            }
            else {
                const std::string cid = id_attr.value();
                if (!loaded_ids.contains(cid)) {
                    if (pugi::xml_attribute la = child.attribute("layout")) {
                        can_load = layout_string_matches(la.value(), sys_);
                        if (can_load)
                            loaded_ids.insert(cid);
                    }
                    else {
                        can_load = true;
                    }
                }
            }
            if (!can_load)
                continue;

            const std::string_view tag = child.name();
            if (tag == "include") {
                parse_include(child, parent);
            }
            else if (tag == "key_template") {
                parse_key_template(child, parent);
            }
            else if (tag == "keysym_rule") {
                parse_keysym_rule(child, parent);
            }
            else if (tag == "layout") {
                auto item = parse_panel(child);
                item->sublayout_parent = &parent;  // make templates accessible
                LayoutItem* raw = item.get();
                parent.append_sublayout(std::move(item));
                parse_dom_node(child, *raw);
            }
            else {
                std::unique_ptr<LayoutItem> item;
                if (tag == "box")
                    item = parse_box(child);
                else if (tag == "panel")
                    item = parse_panel(child);
                else if (tag == "key")
                    item = parse_key(child, parent);
                if (item) {
                    LayoutItem& added = parent.append_item(std::move(item));
                    parse_dom_node(child, added);
                }
            }
        }
    }

    fs::path find_layout_file(const std::string& name) const
    {
        const fs::path p(name);
        if (p.is_absolute())
            return p;
        for (const auto& dir : opt_.layout_dirs) {
            const fs::path candidate = dir / p;
            if (fs::exists(candidate))
                return candidate;
        }
        return root_layout_dir_ / p;
    }

    void parse_include(const pugi::xml_node& node, LayoutItem& parent)
    {
        pugi::xml_attribute fa = node.attribute("file");
        if (!fa)
            return;
        const fs::path filepath = find_layout_file(fa.value());
        OB_INFO(LOG, "Including layout '", fa.value(), "'");

        Loader loader(opt_, sys_, root_layout_dir_);
        auto incl_root = loader.load(filepath, &parent);
        if (!incl_root)
            return;
        parent.append_items(incl_root->take_items());
        for (auto& [k, v] : incl_root->keysym_rules)
            parent.keysym_rules[k] = v;
        for (auto& [k, v] : incl_root->templates)
            parent.templates[k] = v;
    }

    void parse_key_template(const pugi::xml_node& node, LayoutItem& parent)
    {
        AttrMap attributes = attributes_of(node);
        const std::string* tid = get_attr(attributes, "id");
        if (!tid || tid->empty())
            throw LayoutFileError("'id' attribute required for template in layout '" + layout_filename_.string() +
                                  "'");
        const std::string key = *tid;
        parent.templates[key] = std::move(attributes);
    }

    void parse_keysym_rule(const pugi::xml_node& node, LayoutItem& parent)
    {
        AttrMap attributes = attributes_of(node);
        const std::string* ks = get_attr(attributes, "keysym");
        if (!ks)
            return;
        uint32_t keysym = 0;
        if (ks->starts_with("0x"))
            keysym = static_cast<uint32_t>(parse_int(*ks, 16).value_or(0));
        // symbolic keysym names aren't supported, same as Onboard
        attributes.erase("keysym");
        if (keysym)
            parent.keysym_rules[keysym] = std::move(attributes);
    }

    /// Attributes common to all layout items.
    void init_item(const AttrMap& a, LayoutItem& item)
    {
        if (auto v = get_attr(a, "id"))
            item.id = *v;
        if (auto v = get_attr(a, "group"))
            item.group = *v;
        if (auto v = get_attr(a, "layer"))
            item.layer_id = *v;
        if (auto v = get_attr(a, "filename"))
            item.filename = *v;
        if (auto v = get_attr(a, "visible"))
            item.visible = *v == "true";
        if (auto v = get_attr(a, "sensitive"))
            item.sensitive = *v == "true";
        if (auto v = get_attr(a, "border"))
            item.border = parse_double(*v).value_or(0.0);
        if (auto v = get_attr(a, "expand"))
            item.expand = *v == "true";
        if (auto v = get_attr(a, "unlatch_layer"))
            item.unlatch_layer = *v == "true";
        if (auto v = get_attr(a, "scannable"); v && to_lower(*v) == "false")
            item.scannable = false;
        if (auto v = get_attr(a, "scan_priority"))
            item.scan_priority = static_cast<int>(parse_int(*v).value_or(0));
    }

    std::unique_ptr<LayoutBox> parse_box(const pugi::xml_node& node)
    {
        const AttrMap a = attributes_of(node);
        auto item = std::make_unique<LayoutBox>();
        init_item(a, *item);
        if (auto v = get_attr(a, "orientation"))
            item->horizontal = to_lower(*v) == "horizontal";
        if (auto v = get_attr(a, "spacing"))
            item->spacing = parse_double(*v).value_or(1.0);
        if (auto v = get_attr(a, "compact"))
            item->compact = *v == "true";
        return item;
    }

    std::unique_ptr<LayoutPanel> parse_panel(const pugi::xml_node& node)
    {
        const AttrMap a = attributes_of(node);
        auto item = std::make_unique<LayoutPanel>();
        init_item(a, *item);
        if (auto v = get_attr(a, "class")) {
            if (*v == "WordListPanel")
                item->panel_class = PanelClass::WordList;
            else if (*v == "EmojiPalettePanel")
                item->panel_class = PanelClass::EmojiPalette;
            else if (*v == "SymbolPalettePanel")
                item->panel_class = PanelClass::SymbolPalette;
        }
        if (auto v = get_attr(a, "compact"))
            item->compact = *v == "true";
        return item;
    }

    const AttrMap* find_template(const LayoutItem& scope, const std::string& tid) const
    {
        for (const LayoutItem* item = &scope; item; item = item->parent() ? item->parent() : item->sublayout_parent) {
            if (const auto it = item->templates.find(tid); it != item->templates.end())
                return &it->second;
        }
        return nullptr;
    }

    std::map<uint32_t, AttrMap> keysym_rules_for(const LayoutItem& scope) const
    {
        std::vector<const LayoutItem*> chain;
        for (const LayoutItem* item = &scope; item; item = item->parent())
            chain.push_back(item);
        std::map<uint32_t, AttrMap> rules;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
            for (const auto& [k, v] : (*it)->keysym_rules)
                rules[k] = v;
        return rules;
    }

    const std::map<std::string, SvgNode>& svg_keys(const std::string& filename)
    {
        auto it = svg_cache_.find(filename);
        if (it != svg_cache_.end())
            return it->second;

        const fs::path path = root_layout_dir_ / filename;
        pugi::xml_document doc;
        const pugi::xml_parse_result res = doc.load_file(path.c_str());
        std::map<std::string, SvgNode> nodes;
        if (!res) {
            OB_WARN(LOG, "Failed to load svg file '", path.string(), "': ", res.description());
        }
        else {
            try {
                for (auto& n : parse_svg(doc.document_element())) {
                    const std::string nid = n.id;
                    nodes.emplace(nid, std::move(n));
                }
            }
            catch (const LayoutFileError& ex) {
                throw LayoutFileError("error loading '" + path.string() + "': " + ex.what());
            }
        }
        return svg_cache_.emplace(filename, std::move(nodes)).first->second;
    }

    std::unique_ptr<Key> parse_key(const pugi::xml_node& node, LayoutItem& parent)
    {
        pugi::xml_attribute id_attr = node.attribute("id");
        if (!id_attr) {
            OB_WARN(LOG, "Ignoring key without id in '", layout_filename_.string(), "'");
            return nullptr;
        }

        // find template attributes, then let the node override them
        const std::string full_id = id_attr.value();
        const std::string short_id = full_id.substr(0, full_id.find('.'));
        AttrMap attributes;
        if (const AttrMap* t = find_template(parent, short_id))
            attributes = *t;
        for (const auto& [k, v] : attributes_of(node))
            attributes[k] = v;

        auto key = std::make_unique<Key>();
        init_item(attributes, *key);
        if (auto v = get_attr(attributes, "class")) {
            if (*v == "WordlistKey")
                key->variant = KeyVariant::Wordlist;
            else if (*v == "BarKey" || *v == "WordKey")
                key->variant = KeyVariant::Bar;
        }

        // Temporarily attach to the parent so get_filename() and keysym rule
        // lookups can walk up the tree.
        LayoutItem* scope = &parent;
        init_key(*key, attributes, *scope);

        std::string filename = key->filename.empty() ? parent.get_filename() : key->filename;
        if (filename.empty()) {
            if (!(get_attr(attributes, "group") && *get_attr(attributes, "group") == "wsbutton"))
                OB_WARN(LOG, "Ignoring key '", key->id, "'. No svg filename defined.");
            return nullptr;
        }

        const auto& nodes = svg_keys(filename);
        const SvgNode* svg_node = nullptr;
        if (const auto it = nodes.find(key->svg_id); it != nodes.end())
            svg_node = &it->second;
        else if (remapped_svg_id_ && key->svg_id != key->id) {
            // physical layout remap target missing in this svg -> fall back
            if (const auto it2 = nodes.find(key->id); it2 != nodes.end())
                svg_node = &it2->second;
        }
        if (!svg_node) {
            OB_INFO(LOG, "Ignoring key '", key->id, "'. No svg object found for '", key->svg_id, "' in '", filename,
                    "'.");
            return nullptr;
        }

        try {
            auto [r, geometry] = svg_node->extract_key_params();
            key->context.initial_log_rect = r;
            key->context.log_rect = r;
            key->geometry = std::move(geometry);
        }
        catch (const std::exception& ex) {
            OB_WARN(LOG, "Ignoring key '", key->id, "': ", ex.what());
            return nullptr;
        }

        if (const auto* o = layout_overrides(); o && o->hidden_keys.contains(key->id))
            key->set_visible(false);

        return key;
    }

    void init_key(Key& key, const AttrMap& a, const LayoutItem& scope)
    {
        // Distinguish the short key id from the longer theme_id.
        const std::string full_id = *get_attr(a, "id");
        const std::string* theme_id = get_attr(a, "theme_id");
        const std::string* svg_id = get_attr(a, "svg_id");
        key.set_id(full_id, theme_id ? *theme_id : std::string_view{}, svg_id ? *svg_id : std::string_view{});

        // Remap SVG ids for non-default physical layouts.
        remapped_svg_id_ = false;
        if (const auto* o = layout_overrides()) {
            if (const auto it = o->svg_id_remap.find(key.id); it != o->svg_id_remap.end()) {
                key.svg_id = it->second;
                remapped_svg_id_ = true;
            }
        }

        if (key.id.find('_') != std::string::npos)
            OB_DEBUG(LOG, "underscore in key id '", key.id, "', please use dashes");

        if (auto v = get_attr(a, "modifier"); v && !v->empty()) {
            const auto m = modifier_from_name(*v);
            if (!m)
                throw LayoutFileError("Unrecognized modifier '" + *v + "' in definition of " + full_id);
            key.modifier = *m;
        }

        if (auto v = get_attr(a, "action"); v && !v->empty()) {
            const auto act = key_action_from_string(*v);
            if (!act)
                throw LayoutFileError("Unrecognized key action '" + *v + "' in definition of " + full_id);
            key.action = act;
        }

        if (auto v = get_attr(a, "char")) {
            key.code = *v;
            key.type = KeyType::Char;
        }
        else if (auto v = get_attr(a, "keysym")) {
            key.type = KeyType::Keysym;
            const bool hex = v->size() > 1 && (*v)[1] == 'x';
            key.code = parse_int(*v, hex ? 16 : 10).value_or(0);
        }
        else if (auto v = get_attr(a, "keypress_name")) {
            key.code = *v;
            key.type = KeyType::KeypressName;
        }
        else if (auto v = get_attr(a, "macro")) {
            key.code = *v;
            key.type = KeyType::Macro;
        }
        else if (auto v = get_attr(a, "script")) {
            key.code = *v;
            key.type = KeyType::Script;
        }
        else if (auto v = get_attr(a, "keycode")) {
            key.code = parse_int(*v).value_or(0);
            key.type = KeyType::Keycode;
        }
        else if (auto v = get_attr(a, "target_layer")) {
            key.code = key.id;
            key.type = KeyType::Button;
            key.target_layer_id = *v;
        }
        else if (get_attr(a, "button")) {
            key.code = key.id;
            key.type = KeyType::Button;
        }
        else if (key.modifier) {
            key.type = KeyType::LegacyModifier;
        }
        else {
            // key without action: just draw it, do nothing on click
            key.action.reset();
        }

        std::string group_name = "_default";
        if (auto v = get_attr(a, "group"))
            group_name = *v;

        if (auto v = get_attr(a, "image"))
            key.image_filenames[ImageSlot::Normal] = split(*v, ';')[0];
        if (auto v = get_attr(a, "image_active"))
            key.image_filenames[ImageSlot::Active] = *v;
        // drop empty image names, e.g. image='' overrides
        std::erase_if(key.image_filenames, [](const auto& kv) { return kv.second.empty(); });

        auto labels = parse_key_labels(a, key, scope);

        // label and size group overrides from the theme
        if (const Theme* theme = opt_.theme) {
            if (const auto it = theme->key_label_overrides.find(key.id); it != theme->key_label_overrides.end()) {
                if (!it->second.label.empty()) {
                    labels = {{0u, it->second.label}};
                    if (!it->second.group.empty())
                        group_name = it->second.group;
                }
            }
        }
        key.labels = std::move(labels);
        key.group = group_name;

        if (auto v = get_attr(a, "key_style"))
            key.style = key_style_from_string(*v);

        if (auto v = get_attr(a, "show"); v && to_lower(*v) == "false") {
            key.show_face = false;
            key.show_border = false;
        }
        if (auto v = get_attr(a, "show_face"); v && to_lower(*v) == "false")
            key.show_face = false;
        if (auto v = get_attr(a, "show_border"); v && to_lower(*v) == "false")
            key.show_border = false;

        // legacy show_active behavior was hard-coded for layer0
        if (format_ < LAYOUT_FORMAT_3_2 && key.id == "layer0")
            key.show_active = false;
        if (auto v = get_attr(a, "show_active"); v && to_lower(*v) == "false")
            key.show_active = false;

        if (auto v = get_attr(a, "label_x_align"))
            key.label_x_align = parse_double(*v).value_or(DEFAULT_LABEL_X_ALIGN);
        if (auto v = get_attr(a, "label_y_align"))
            key.label_y_align = parse_double(*v).value_or(DEFAULT_LABEL_Y_ALIGN);

        if (auto v = get_attr(a, "label_margin")) {
            std::string s = *v;
            std::erase(s, ' ');
            const auto values = split(s, ',');
            double m[2] = {key.label_margin.x, key.label_margin.y};
            size_t n = 0;
            for (size_t i = 0; i < values.size() && i < 2; ++i, ++n)
                if (!values[i].empty())
                    m[i] = parse_double(values[i]).value_or(m[i]);
            if (n == 1)
                m[1] = m[0];
            key.label_margin = {m[0], m[1]};
        }

        if (auto v = get_attr(a, "sticky")) {
            const std::string s = to_lower(*v);
            if (s == "true")
                key.sticky = true;
            else if (s == "false")
                key.sticky = false;
            else
                throw LayoutFileError("Invalid value '" + s + "' for 'sticky' attribute of key '" + key.id + "'");
        }

        // legacy sticky key behavior was hard-coded for CAPS
        if (format_ < LAYOUT_FORMAT_2_2 && key.id == "CAPS")
            key.sticky_behavior = StickyBehavior::LockOnly;

        if (auto v = get_attr(a, "sticky_behavior"); v && !v->empty()) {
            const auto b = sticky_behavior_from_string(*v);
            if (!b)
                throw LayoutFileError("Unrecognized sticky behavior '" + *v + "' in definition of " + full_id);
            key.sticky_behavior = b;
        }

        if (auto v = get_attr(a, "tooltip"))
            key.tooltip = *v;
        if (auto v = get_attr(a, "popup_id"))
            key.popup_id = *v;
        if (auto v = get_attr(a, "chamfer_size"))
            key.chamfer_size = parse_double(*v);

        key.theme = opt_.theme;
        key.color_scheme = opt_.color_scheme;
    }

    std::map<uint32_t, std::string> parse_key_labels(const AttrMap& a, Key& key, const LayoutItem& scope)
    {
        std::map<uint32_t, std::string> labels;
        static const std::vector<uint32_t> masks = permute_mask(Mod::LABEL_MODIFIERS);

        const bool is_keycode = key.type == KeyType::Keycode;
        const long long keycode = is_keycode ? std::get<long long>(key.code) : 0;

        // Labels from the keyboard mapping first.
        if (is_keycode && key.id != "BKSP") {
            if (opt_.keymap) {
                for (uint32_t m : masks)
                    labels[m] = opt_.keymap->label_from_keycode(static_cast<int>(keycode), m);
            }
            else {
                labels[0] = to_lower(key.id) == "spce" ? "No keyboard found" : "?";
            }
        }
        // Snippets get their labels from the configuration.
        else if (key.type == KeyType::Macro) {
            const int n = static_cast<int>(parse_int(std::get<std::string>(key.code)).value_or(0));
            std::string label = opt_.snippet_label ? opt_.snippet_label(n) : std::string();
            std::string tooltip = "Snippet " + std::to_string(n);
            if (label.empty()) {
                labels[0] = "     --     ";
                tooltip += ", unassigned";
            }
            else {
                // literal "\n" in snippet labels means new line
                for (size_t p = 0; (p = label.find("\\n", p)) != std::string::npos;)
                    label.replace(p, 2, "\n");
                labels[0] = label;
            }
            key.tooltip = tooltip;
        }

        // Labels from the key/template definition in the layout.
        if (auto v = get_attr(a, "label")) {
            std::map<uint32_t, std::string> ll;
            ll[0] = *v;
            if (auto c = get_attr(a, "cap_label"))
                ll[1] = *c;
            if (auto s = get_attr(a, "shift_label"))
                ll[2] = *s;
            if (auto g = get_attr(a, "altgr_label"))
                ll[128] = *g;
            if (auto gs = get_attr(a, "altgrNshift_label"))
                ll[129] = *gs;
            labels = std::move(ll);
        }

        // Override with per-keysym labels.
        if (is_keycode && opt_.keymap) {
            const auto rules = keysym_rules_for(scope);
            if (!rules.empty()) {
                for (uint32_t m : masks) {
                    const uint32_t ks = opt_.keymap->keysym_from_keycode(static_cast<int>(keycode), m);
                    if (const auto it = rules.find(ks); it != rules.end()) {
                        if (const std::string* lab = get_attr(it->second, "label"))
                            labels[m] = *lab;
                    }
                }
            }
        }

        // Empty labels mean "no label" (None in Onboard).
        std::erase_if(labels, [](const auto& kv) { return kv.second.empty(); });
        return labels;
    }

    const LayoutLoadOptions& opt_;
    SystemKeyboardLayout sys_;
    fs::path root_layout_dir_;
    fs::path layout_filename_;
    Version format_{LAYOUT_FORMAT_LEGACY};
    std::map<std::string, std::map<std::string, SvgNode>> svg_cache_;
    bool remapped_svg_id_ = false;
};

void fill_in_target_layer_ids(LayoutRoot& root)
{
    const auto& layer_ids = root.layer_ids();
    if (layer_ids.empty())
        return;
    for (Key* key : root.item().keys()) {
        if (key->is_layer_button() && !key->target_layer_id) {
            if (const auto idx = key->layer_index(); idx && *idx >= 0 && *idx < static_cast<int>(layer_ids.size()))
                key->target_layer_id = layer_ids[static_cast<size_t>(*idx)];
        }
    }
}

void purge_loading_data(LayoutItem& root)
{
    root.for_each_global([](LayoutItem& item) {
        item.templates.clear();
        item.keysym_rules.clear();
    });
}

}  // namespace

bool layout_string_matches(std::string_view layout_str, const SystemKeyboardLayout& sys)
{
    for (const auto& part : split(layout_str, ',')) {
        const std::string_view value = trim(part);
        std::string_view layout = value;
        std::string_view variant;
        if (const size_t open = value.find('('); open != std::string_view::npos) {
            layout = trim(value.substr(0, open));
            const size_t close = value.find(')', open);
            variant = value.substr(open + 1, close == std::string_view::npos ? std::string_view::npos : close - open - 1);
        }
        if (layout == sys.layout && (variant.empty() || std::string_view(sys.variant).starts_with(variant)))
            return true;
    }
    return false;
}

void apply_word_suggestion_visibility(LayoutItem& root, bool enable)
{
    root.for_each_global([enable](LayoutItem& item) {
        if (item.kind() == LayoutItem::Kind::Panel &&
            static_cast<LayoutPanel&>(item).panel_class == PanelClass::WordList)
            item.visible = enable;
        else if (item.id == "inputline")
            item.visible = enable;
        else if (item.group == "wordlist")
            item.visible = enable;
        else if (item.group == "nowordlist")
            item.visible = !enable;
    });
}

void drop_unsupported_palettes(LayoutItem& root)
{
    // Onboard fills these panels at runtime with scrollable emoji and symbol
    // grids (CharacterPalette.py), which aren't ported. Remove their
    // sublayers and the buttons leading there, so that e.g. Compact's
    // utility layer opens on the snippets page instead of an empty one.
    std::set<std::string> dropped;
    root.for_each([&](LayoutItem& item) {
        if (item.kind() != LayoutItem::Kind::Panel)
            return;
        const PanelClass pc = static_cast<LayoutPanel&>(item).panel_class;
        if (pc != PanelClass::EmojiPalette && pc != PanelClass::SymbolPalette)
            return;
        item.visible = false;
        for (LayoutItem* p = &item; p; p = p->parent()) {
            if (!p->layer_id)
                continue;
            // only sublayers; dropping a top-level layer would renumber
            // the layer0, layer1, ... buttons
            if (p->layer_id->find('.') != std::string::npos) {
                dropped.insert(*p->layer_id);
                p->layer_id.reset();
                p->visible = false;
            }
            break;
        }
    });
    if (dropped.empty())
        return;
    for (Key* key : root.global_keys())
        if (key->target_layer_id && dropped.contains(*key->target_layer_id))
            key->visible = false;
    OB_DEBUG(LOG, "dropped ", dropped.size(), " character palette layer(s)");
}

std::unique_ptr<LayoutRoot> load_layout(const fs::path& filename, const LayoutLoadOptions& options)
{
    SystemKeyboardLayout sys;
    if (options.keymap)
        sys = options.keymap->system_layout();
    if (sys.layout.empty())
        sys.layout = "us";
    OB_INFO(LOG, "current system keyboard layout(variant): '", sys.layout,
            sys.variant.empty() ? "" : "(" + sys.variant + ")", "'");

    Loader loader(options, sys, filename.parent_path());
    auto root = loader.load(filename, nullptr);
    if (!root)
        throw LayoutFileError("failed to load layout '" + filename.string() + "'");

    purge_loading_data(*root);
    apply_word_suggestion_visibility(*root, options.word_suggestions);
    drop_unsupported_palettes(*root);

    auto layout = std::make_unique<LayoutRoot>(std::move(root));
    fill_in_target_layer_ids(*layout);
    return layout;
}

std::optional<LayoutInfo> read_layout_info(const fs::path& filename)
{
    pugi::xml_document doc;
    if (!doc.load_file(filename.c_str()))
        return std::nullopt;
    const pugi::xml_node dom = doc.document_element();
    if (std::string_view(dom.name()) != "keyboard")
        return std::nullopt;
    LayoutInfo info;
    info.filename = filename;
    info.id = dom.attribute("id").as_string(filename.stem().c_str());
    info.summary = dom.attribute("summary").value();
    info.section = dom.attribute("section").value();
    return info;
}

}  // namespace onboard
