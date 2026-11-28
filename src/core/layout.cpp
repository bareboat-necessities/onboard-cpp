// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "layout.hpp"

#include "util.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>
#include <set>

namespace onboard {

// ---------------------------------------------------------------------------
// enums and helpers
// ---------------------------------------------------------------------------

std::vector<uint32_t> permute_mask(uint32_t mask)
{
    std::vector<uint32_t> bits;
    for (int bit = 0; bit < 8; ++bit)
        if (mask & (1u << bit))
            bits.push_back(1u << bit);
    std::vector<uint32_t> perms;
    const uint32_t n = static_cast<uint32_t>(bits.size());
    for (uint32_t i = 0; i < (1u << n); ++i) {
        uint32_t m = 0;
        for (uint32_t b = 0; b < n; ++b)
            if (i & (1u << b))
                m |= bits[b];
        perms.push_back(m);
    }
    return perms;
}

std::optional<uint32_t> modifier_from_name(std::string_view name)
{
    static const std::map<std::string_view, uint32_t> mods{
        {"shift", 1}, {"caps", 2}, {"control", 4}, {"mod1", 8},
        {"mod2", 16}, {"mod3", 32}, {"mod4", 64}, {"mod5", 128},
    };
    const auto it = mods.find(name);
    if (it == mods.end())
        return std::nullopt;
    return it->second;
}

std::optional<KeyAction> key_action_from_string(std::string_view s)
{
    if (s == "single-stroke")
        return KeyAction::SingleStroke;
    if (s == "delayed-stroke")
        return KeyAction::DelayedStroke;
    if (s == "double-stroke")
        return KeyAction::DoubleStroke;
    return std::nullopt;
}

std::optional<StickyBehavior> sticky_behavior_from_string(std::string_view s)
{
    static const std::map<std::string_view, StickyBehavior> values{
        {"cycle", StickyBehavior::Cycle},
        {"dblclick", StickyBehavior::DoubleClick},
        {"latch", StickyBehavior::LatchOnly},
        {"lock", StickyBehavior::LockOnly},
        {"latch-lock-nocycle", StickyBehavior::LatchLockNoCycle},
        {"dblclick-nocycle", StickyBehavior::DoubleClickNoCycle},
        {"latch-nocycle", StickyBehavior::LatchNoCycle},
        {"lock-nocycle", StickyBehavior::LockNoCycle},
        {"push", StickyBehavior::PushButton},
    };
    const auto it = values.find(s);
    if (it == values.end())
        return std::nullopt;
    return it->second;
}

bool can_latch(StickyBehavior b)
{
    using S = StickyBehavior;
    return b == S::Cycle || b == S::DoubleClick || b == S::LatchOnly || b == S::LatchLockNoCycle ||
           b == S::DoubleClickNoCycle || b == S::LatchNoCycle;
}

bool can_lock_on_single_click(StickyBehavior b)
{
    using S = StickyBehavior;
    return b == S::Cycle || b == S::LockOnly || b == S::LatchLockNoCycle || b == S::LockNoCycle;
}

bool can_lock_on_double_click(StickyBehavior b)
{
    return b == StickyBehavior::DoubleClick || b == StickyBehavior::DoubleClickNoCycle;
}

bool can_cycle(StickyBehavior b)
{
    using S = StickyBehavior;
    return b == S::Cycle || b == S::DoubleClick || b == S::LatchOnly || b == S::LockOnly;
}

// ---------------------------------------------------------------------------
// LayoutItem
// ---------------------------------------------------------------------------

Key* LayoutItem::as_key() { return is_key() ? static_cast<Key*>(this) : nullptr; }
const Key* LayoutItem::as_key() const { return is_key() ? static_cast<const Key*>(this) : nullptr; }

LayoutItem& LayoutItem::append_item(std::unique_ptr<LayoutItem> item)
{
    item->parent_ = this;
    items_.push_back(std::move(item));
    return *items_.back();
}

void LayoutItem::append_items(std::vector<std::unique_ptr<LayoutItem>> items)
{
    for (auto& item : items)
        append_item(std::move(item));
}

std::vector<std::unique_ptr<LayoutItem>> LayoutItem::take_items()
{
    for (auto& item : items_)
        item->parent_ = nullptr;
    return std::move(items_);
}

void LayoutItem::append_sublayout(std::unique_ptr<LayoutItem> item)
{
    if (item)
        sublayouts_.push_back(std::move(item));
}

LayoutItem* LayoutItem::find_sublayout(std::string_view sid) const
{
    for (const LayoutItem* item = this; item; item = item->parent_)
        for (const auto& s : item->sublayouts_)
            if (s->id == sid)
                return s.get();
    return nullptr;
}

void LayoutItem::for_each(const std::function<void(LayoutItem&)>& f)
{
    f(*this);
    for (auto& item : items_)
        item->for_each(f);
}

void LayoutItem::for_each_global(const std::function<void(LayoutItem&)>& f)
{
    f(*this);
    for (auto& item : items_)
        item->for_each_global(f);
    for (auto& item : sublayouts_)
        item->for_each_global(f);
}

void LayoutItem::for_each_visible(const std::function<void(LayoutItem&)>& f)
{
    if (!visible)
        return;
    f(*this);
    for (auto& item : items_)
        item->for_each_visible(f);
}

std::vector<Key*> LayoutItem::keys(std::string_view group_name)
{
    std::vector<Key*> result;
    for_each([&](LayoutItem& item) {
        if (Key* k = item.as_key(); k && (group_name.empty() || k->group == group_name))
            result.push_back(k);
    });
    return result;
}

std::vector<Key*> LayoutItem::global_keys()
{
    std::vector<Key*> result;
    for_each_global([&](LayoutItem& item) {
        if (Key* k = item.as_key())
            result.push_back(k);
    });
    return result;
}

void LayoutItem::collect_layer_items(LayoutItem& item, const LayerId& layer_id, bool only_visible,
                                     const LayerId& found, std::vector<LayoutItem*>& out)
{
    if (only_visible && !item.visible)
        return;

    LayerId found_layer_id = found;
    if (item.layer_id == layer_id)
        found_layer_id = layer_id;

    if (item.layer_id && !item.layer_id->empty() && item.layer_id != found_layer_id) {
        const std::string& own = *item.layer_id;
        const bool related = layer_id && (own.starts_with(*layer_id + ".") || layer_id->starts_with(own + "."));
        if (!related)
            return;
    }

    if (found_layer_id == layer_id)
        out.push_back(&item);

    for (auto& child : item.items_)
        collect_layer_items(*child, layer_id, only_visible, found_layer_id, out);
}

std::vector<LayoutItem*> LayoutItem::layer_items(const LayerId& layer_id, bool only_visible)
{
    std::vector<LayoutItem*> out;
    collect_layer_items(*this, layer_id, only_visible, std::nullopt, out);
    return out;
}

std::vector<Key*> LayoutItem::layer_keys(const LayerId& layer_id)
{
    std::vector<Key*> out;
    for (LayoutItem* item : layer_items(layer_id))
        if (Key* k = item->as_key())
            out.push_back(k);
    return out;
}

std::vector<std::string> LayoutItem::layer_ids()
{
    std::vector<std::string> ids;
    for_each([&](LayoutItem& item) {
        if (item.layer_id && std::find(ids.begin(), ids.end(), *item.layer_id) == ids.end())
            ids.push_back(*item.layer_id);
    });
    return ids;
}

std::map<std::string, std::vector<Key*>> LayoutItem::key_groups()
{
    std::map<std::string, std::vector<Key*>> groups;
    for (Key* k : keys())
        groups[k->group].push_back(k);
    return groups;
}

LayoutItem* LayoutItem::find_id(std::string_view fid)
{
    LayoutItem* result = nullptr;
    for_each([&](LayoutItem& item) {
        if (!result && item.id == fid)
            result = &item;
    });
    return result;
}

std::vector<LayoutItem*> LayoutItem::find_ids(const std::vector<std::string>& ids)
{
    std::vector<LayoutItem*> result;
    for_each([&](LayoutItem& item) {
        if (std::find(ids.begin(), ids.end(), item.id) != ids.end())
            result.push_back(&item);
    });
    return result;
}

Point LayoutItem::log_extents() const { return border_rect().size(); }

double LayoutItem::log_aspect_ratio() const
{
    const Point s = log_extents();
    return s.y != 0.0 ? s.x / s.y : 1.0;
}

Point LayoutItem::extra_render_size() const
{
    return layout_root().context.scale_log_to_canvas({2.0, 2.0});
}

void LayoutItem::fit_inside_canvas(const Rect& r)
{
    update_log_rects();
    do_fit_inside_canvas(r);
}

void LayoutItem::do_fit_inside_canvas(const Rect& r) { context.canvas_rect = r; }

void LayoutItem::update_log_rects()
{
    for (auto& item : items_)
        item->update_log_rects();
    update_log_rect();
}

std::optional<Rect> LayoutItem::hit_rect() const
{
    Rect rect = canvas_border_rect().inflate(1);
    if (parent_ && parent_->clip_rect) {
        rect = parent_->clip_rect->intersection(rect);
        if (rect.is_empty())
            return std::nullopt;
    }
    return rect;
}

bool LayoutItem::is_point_within(Point p) const
{
    const auto r = hit_rect();
    return r && r->contains(p);
}

bool LayoutItem::is_path_visible() const
{
    for (const LayoutItem* item = this; item; item = item->parent_)
        if (!item->visible)
            return false;
    return true;
}

bool LayoutItem::has_visible_key()
{
    if (!visible)
        return false;
    if (is_key())
        return true;
    for (auto& item : items_)
        if (item->has_visible_key())
            return true;
    return false;
}

LayoutItem& LayoutItem::layout_root()
{
    LayoutItem* item = this;
    while (item->parent_)
        item = item->parent_;
    return *item;
}

const LayoutItem& LayoutItem::layout_root() const
{
    const LayoutItem* item = this;
    while (item->parent_)
        item = item->parent_;
    return *item;
}

LayerId LayoutItem::get_layer() const
{
    LayerId result;
    for (const LayoutItem* item = this; item; item = item->parent_)
        if (item->layer_id)
            result = item->layer_id;
    return result;
}

LayerId LayoutItem::layer_to_parent_id(const LayerId& lid)
{
    if (!lid)
        return std::nullopt;
    const size_t pos = lid->rfind('.');
    if (pos == std::string::npos)
        return std::nullopt;
    return lid->substr(0, pos);
}

void LayoutItem::set_visible_layers(const std::vector<LayerId>& ids)
{
    if (layer_id && !is_key())
        set_visible(std::find(ids.begin(), ids.end(), layer_id) != ids.end());
    for (auto& item : items_)
        item->set_visible_layers(ids);
}

std::string LayoutItem::get_filename() const
{
    for (const LayoutItem* item = this; item; item = item->parent_)
        if (!item->filename.empty())
            return item->filename;
    return {};
}

std::optional<bool> LayoutItem::can_unlatch_layer() const
{
    for (const LayoutItem* item = this; item; item = item->parent_)
        if (item->unlatch_layer)
            return item->unlatch_layer;
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// LayoutBox
// ---------------------------------------------------------------------------

namespace {
Rect calc_bounds(const LayoutItem& self, bool compact)
{
    std::optional<Rect> bounds;
    for (const auto& item : self.items()) {
        if (compact && !item->visible)
            continue;
        const Rect& r = item->border_rect();
        if (r.is_empty())
            continue;
        bounds = bounds ? bounds->united(r) : r;
    }
    return bounds.value_or(Rect{});
}
}  // namespace

void LayoutBox::update_log_rect() { context.log_rect = calc_bounds(*this, compact); }

void LayoutBox::do_fit_inside_canvas(const Rect& canvas_border_rect)
{
    LayoutItem::do_fit_inside_canvas(canvas_border_rect);

    const int axis = horizontal ? 0 : 1;
    const Rect cr = canvas_rect();  // without border

    // Combined length of all items, including invisible ones. Like Onboard,
    // spacing is added before every non-empty item except the first index.
    double length = 0.0;
    for (size_t i = 0; i < items().size(); ++i) {
        const Rect& r = items()[i]->border_rect();
        if (!r.is_empty()) {
            if (i)
                length += spacing;
            length += r.extent(axis);
        }
    }

    // Stretch factor that fills the canvas with all items visible.
    const double fully_visible_scale = length != 0.0 ? cr.extent(axis) / length : 1.0;
    const double canvas_spacing = fully_visible_scale * spacing;

    // Lengths of expandable and fixed items in preliminary canvas space.
    double length_expandables = 0.0;
    int num_expandables = 0;
    double length_nonexpandables = 0.0;
    int num_nonexpandables = 0;
    for (const auto& item : items()) {
        double l = item->border_rect().extent(axis);
        if (l != 0.0 && item->has_visible_key()) {
            l *= fully_visible_scale;
            if (item->expand) {
                length_expandables += l;
                ++num_expandables;
            }
            else {
                length_nonexpandables += l;
                ++num_nonexpandables;
            }
        }
    }

    // Second stretch factor for expandable, actually visible items.
    const double length_target = cr.extent(axis) - length_nonexpandables -
                                 canvas_spacing * (num_nonexpandables + num_expandables - 1);
    const double expandable_scale = length_expandables != 0.0 ? length_target / length_expandables : 1.0;

    double position = 0.0;
    for (const auto& item : items()) {
        const Rect& r = item->border_rect();
        double l = 0.0, s = 0.0;
        if (item->has_visible_key()) {
            l = r.extent(axis);
            s = canvas_spacing;
        }
        double scale = fully_visible_scale;
        if (item->expand)
            scale *= expandable_scale;
        const double canvas_length = l * scale;

        Rect ir = cr;
        ir.set_pos(axis, cr.pos(axis) + position);
        ir.set_extent(axis, canvas_length);
        item->do_fit_inside_canvas(ir);

        position += canvas_length + s;
    }
}

// ---------------------------------------------------------------------------
// LayoutPanel
// ---------------------------------------------------------------------------

void LayoutPanel::update_log_rect()
{
    if (fixed_log_rect)
        return;
    const bool any_visible =
        std::any_of(items().begin(), items().end(), [](const auto& item) { return item->visible; });
    context.log_rect = any_visible ? calc_bounds(*this, compact) : Rect{};
}

void LayoutPanel::do_fit_inside_canvas(const Rect& canvas_border_rect)
{
    LayoutItem::do_fit_inside_canvas(canvas_border_rect);

    if (border_rect().is_empty()) {
        for (const auto& item : items())
            item->context.canvas_rect = Rect{};
        return;
    }
    KeyContext ctx;
    ctx.log_rect = border_rect();
    ctx.canvas_rect = canvas_rect();  // exclude border
    for (const auto& item : items())
        item->do_fit_inside_canvas(ctx.log_to_canvas_rect(item->context.log_rect));
}

// ---------------------------------------------------------------------------
// Key
// ---------------------------------------------------------------------------

void Key::set_id(std::string_view full_id, std::string_view theme_id_override, std::string_view svg_id_override)
{
    theme_id = std::string(full_id);
    id = std::string(full_id.substr(0, full_id.find('.')));
    if (!theme_id_override.empty())
        theme_id = std::string(theme_id_override);
    svg_id = svg_id_override.empty() ? id : std::string(svg_id_override);
}

std::string Key::similar_theme_id(std::string_view prefix) const
{
    std::string result(prefix.empty() ? std::string_view(id) : prefix);
    const auto comps = split(theme_id, '.');
    if (comps.size() > 1)
        result += "." + comps[1];
    return result;
}

void Key::configure_label(uint32_t mask)
{
    using namespace Mod;
    if (labels.empty()) {
        label.clear();
        secondary_label.clear();
        mod_mask = mask;
        ignore_group = false;
        return;
    }

    auto get = [&](uint32_t m) -> const std::string* {
        const auto it = labels.find(m);
        return it != labels.end() ? &it->second : nullptr;
    };

    // primary label
    const std::string* lab = get(mask);
    if (!lab)
        lab = get(mask & LABEL_MODIFIERS);

    // secondary label, usually the label of the shift state
    const std::string* sec = nullptr;
    if (lab) {
        const uint32_t m = (mask & SHIFT) ? (mask & ~SHIFT) : (mask | SHIFT);
        sec = get(m);
        if (!sec)
            sec = get(m & LABEL_MODIFIERS);
        // Only keep secondary labels that show different characters.
        if (sec && utf8_upper(*sec) == utf8_upper(*lab))
            sec = nullptr;
    }

    if (!lab) {
        // legacy fallback for 0.98 behavior
        if (mask & SHIFT) {
            if ((mask & ALTGR) && get(129))
                lab = get(129);
            else if (get(1))
                lab = get(1);
            else if (get(2))
                lab = get(2);
        }
        else if ((mask & ALTGR) && get(128)) {
            lab = get(128);
        }
        else if (mask & CAPS) {
            if (get(2))
                lab = get(2);
            else if (get(1))
                lab = get(1);
        }
    }
    if (!lab)
        lab = get(0);

    mod_mask = mask;
    label = lab ? *lab : std::string();
    secondary_label = sec ? *sec : std::string();

    // Don't let erroneous labels shrink their whole size group.
    ignore_group = label.starts_with("0x");
}

void Key::set_labels(std::map<uint32_t, std::string> l)
{
    labels = std::move(l);
    configure_label(0);
}

bool Key::is_layer_button() const
{
    return (target_layer_id && !target_layer_id->empty()) || id.starts_with("layer");
}

std::optional<int> Key::layer_index() const
{
    if (!id.starts_with("layer"))
        return std::nullopt;
    const auto v = parse_int(std::string_view(id).substr(5));
    if (!v)
        return std::nullopt;
    return static_cast<int>(*v);
}

bool Key::is_click_type_key() const
{
    return id == "singleclick" || id == "secondaryclick" || id == "middleclick" || id == "doubleclick" ||
           id == "dragclick";
}

bool Key::is_text_changing() const
{
    if (is_modifier() || !type)
        return false;
    switch (*type) {
    case KeyType::Keycode:
    case KeyType::Keysym:
    case KeyType::Char:
    case KeyType::KeypressName:
    case KeyType::Macro:
    case KeyType::Word:
    case KeyType::Correction:
        break;
    default:
        return false;
    }
    if (id.size() > 1 && id[0] == 'F' &&
        std::all_of(id.begin() + 1, id.end(), [](unsigned char c) { return std::isdigit(c); }))
        return false;
    static const std::set<std::string_view> navigation{"LEFT", "RGHT", "UP",  "DOWN", "HOME", "END",   "PGUP",
                                                       "PGDN", "INS",  "ESC", "MENU", "Prnt", "Pause", "Scroll"};
    return !navigation.contains(id);
}

std::optional<std::string> Key::target_layer_parent_id() const
{
    if (!target_layer_id)
        return std::nullopt;
    const size_t pos = target_layer_id->rfind('.');
    if (pos == std::string::npos)
        return std::nullopt;
    return target_layer_id->substr(0, pos);
}

LayoutItem* Key::popup_layout() const
{
    if (popup_id)
        return find_sublayout(*popup_id);
    return nullptr;
}

bool Key::can_show_label_popup() const
{
    return !is_modifier() && !is_layer_button() && type.has_value() && label_popup;
}

const Theme& Key::get_theme() const
{
    static const Theme default_theme;
    return theme ? *theme : default_theme;
}

KeyStyle Key::get_style() const
{
    KeyStyle s = style.value_or(get_theme().key_style);
    if (variant != KeyVariant::Normal && s == KeyStyle::Dish)
        s = KeyStyle::Gradient;
    return s;
}

double Key::stroke_width() const
{
    const double v = get_theme().key_stroke_width / 100.0;
    switch (variant) {
    case KeyVariant::Wordlist:
        return std::min(v, 0.6);
    case KeyVariant::Bar:
        return 0.0;
    case KeyVariant::Normal:
        break;
    }
    return v;
}

double Key::stroke_gradient() const
{
    const double v = get_theme().key_stroke_gradient / 100.0;
    return variant == KeyVariant::Normal ? v : std::min(v, 0.3);
}

double Key::light_direction() const
{
    if (variant != KeyVariant::Normal)
        return -0.3 * std::numbers::pi / 180.0;
    return get_theme().key_gradient_direction * std::numbers::pi / 180.0;
}

double Key::gradient_angle() const { return -std::numbers::pi / 2.0 + light_direction(); }

KeyState Key::get_state() const
{
    KeyState s{{"prelight", prelight}, {"pressed", pressed}, {"active", active}, {"locked", locked},
               {"scanned", scanned}};
    if (!(prelight || pressed || active || locked || scanned))
        s["hover"] = hover;
    // Onboard intends to pass "insensitive" here (see Appearance.py).
    s["insensitive"] = !sensitive;
    return s;
}

ColorQuery Key::color_query() const
{
    ColorQuery q;
    q.theme_id = theme_id;
    q.id = id;
    q.is_key = true;
    q.is_prediction_key = is_prediction_key();
    q.is_correction_key = is_correction_key();
    q.is_layer_button = is_layer_button();
    if (q.is_layer_button)
        q.similar_layer_theme_id = similar_theme_id("layer");
    q.layer_index = layer_index();
    q.state = get_state();
    return q;
}

Rgba Key::get_color(std::string_view element) const
{
    std::string cache_key(element);
    cache_key += '|';
    for (bool b : {prelight, pressed, active, locked, sensitive, scanned, hover})
        cache_key += b ? '1' : '0';
    if (const auto it = color_cache_.find(cache_key); it != color_cache_.end())
        return it->second;

    Rgba rgba;
    if (color_scheme)
        rgba = color_scheme->key_rgba(color_query(), element);
    else if (element == "label")
        rgba = {0.0, 0.0, 0.0, 1.0};
    else
        rgba = {1.0, 1.0, 1.0, 1.0};
    color_cache_.emplace(std::move(cache_key), rgba);
    return rgba;
}

std::optional<Rgba> Key::image_color() const
{
    if (image_style == ImageStyle::SingleColor)
        return label_color();
    return std::nullopt;
}

void Key::invalidate_key() const
{
    render_cache.key_surfaces.clear();
    color_cache_.clear();
}

void Key::set_border_rect(const Rect& r)
{
    if (r != border_rect()) {
        LayoutItem::set_border_rect(r);
        invalidate_key();
        invalidate_shadow();
    }
}

Rect Key::unpressed_rect() const { return apply_key_size(fullsize_rect()); }

Rect Key::get_rect() const
{
    if (variant == KeyVariant::Bar)
        return fullsize_rect();  // wordlist creation has full size control
    return sized_rect();
}

Rect Key::sized_rect(std::optional<bool> horizontal) const
{
    Rect rect = fullsize_rect();
    if (pressed) {  // fake physical key action
        const auto d = pressed_deltas();
        rect.x += d[0];
        rect.y += d[1];
        rect.w += d[2];
        rect.h += d[3];
    }
    return apply_key_size(rect, horizontal);
}

Rect Key::apply_key_size(const Rect& rect, std::optional<bool> horizontal) const
{
    const double scale = (1.0 - get_theme().key_size / 100.0) * 0.5;
    double bx = rect.w * scale;
    double by = rect.h * scale;
    const bool horiz = horizontal.value_or(rect.h < rect.w);
    if (horiz)
        bx = by;  // keys with aspect > 1, e.g. space, shift
    else
        by = bx;  // keys with aspect < 1, e.g. click, move, keypad +
    return rect.deflate(bx, by);
}

std::array<double, 4> Key::pressed_deltas() const
{
    double k = 0.0;
    switch (get_style()) {
    case KeyStyle::Gradient:
        k = 0.2;
        break;
    case KeyStyle::Dish:
        k = 0.45;
        break;
    case KeyStyle::Flat:
        break;
    }
    return {k, 2 * k, 0.0, 0.0};
}

Rect Key::label_rect(std::optional<Rect> rect) const
{
    Rect r = rect.value_or(get_rect());
    if (get_style() == KeyStyle::Dish) {
        const double sw = stroke_width();
        r = r.deflate(DISH_KEY_BORDER.x * sw, DISH_KEY_BORDER.y * sw);
        r.y -= DISH_KEY_Y_OFFSET * sw;
        return r;
    }
    return r.deflate(label_margin);
}

KeyPath Key::border_path() const
{
    if (geometry)
        return geometry->full_size_path();
    return KeyPath::from_rect(fullsize_rect());
}

KeyPath Key::path() const
{
    if (!geometry)
        return KeyPath::from_rect(get_rect());
    const auto [ox, oy, sx, sy] = key_offset_size();
    return geometry->transformed_path(ox, oy, sx, sy);
}

double Key::get_chamfer_size() const
{
    if (chamfer_size)
        return *chamfer_size;
    const Rect r = geometry ? border_path().bounds() : get_rect();
    return std::min(r.w, r.h) * 0.5;
}

std::array<double, 4> Key::key_offset_size(const KeyGeometry* /*geom*/) const
{
    const double size = get_theme().key_size / 100.0;
    double ox = 0.0, oy = 0.0;
    if (pressed) {
        const auto d = pressed_deltas();
        ox = d[0];
        oy = d[1];
        // d[2], d[3] (size deltas) are always 0 in Onboard
    }
    return {ox, oy, size, size};
}

Point Key::align_label(Point label_size, Point key_size, bool ltr) const
{
    const double xa = ltr ? label_x_align : 1.0 - label_x_align;
    return {xa * (key_size.x - label_size.x), label_y_align * (key_size.y - label_size.y)};
}

Point Key::align_secondary_label(Point label_size, Point key_size, bool ltr) const
{
    const double xa = ltr ? 0.97 : 1.0 - 0.97;
    return {xa * (key_size.x - label_size.x), 0.0};
}

Point Key::align_popup_indicator(Point label_size, Point key_size, bool ltr) const
{
    const double xa = ltr ? 1.0 : 0.0;
    return {xa * (key_size.x - label_size.x), label_y_align * (key_size.y - label_size.y)};
}

// ---------------------------------------------------------------------------
// LayoutRoot
// ---------------------------------------------------------------------------

LayoutRoot::LayoutRoot(std::unique_ptr<LayoutItem> root) : root_(std::move(root)) { init_chamfer_sizes(); }

void LayoutRoot::invalidate_caches()
{
    hit_rects_.clear();
}

void LayoutRoot::fit_inside_canvas(const Rect& r)
{
    root_->fit_inside_canvas(r);
    invalidate_geometry_caches();
}

void LayoutRoot::do_fit_inside_canvas(const Rect& r)
{
    root_->do_fit_inside_canvas(r);
    invalidate_geometry_caches();
}

void LayoutRoot::set_visible_layers(const std::vector<LayerId>& ids)
{
    invalidate_caches();
    root_->set_visible_layers(ids);
}

void LayoutRoot::set_item_visible(LayoutItem& item, bool v)
{
    if (item.visible != v) {
        item.set_visible(v);
        invalidate_caches();
    }
}

const std::vector<std::string>& LayoutRoot::layer_ids()
{
    if (!layer_ids_)
        layer_ids_ = root_->layer_ids();
    return *layer_ids_;
}

std::vector<std::string> LayoutRoot::layer_ids(const std::string& parent_layer_id)
{
    std::vector<std::string> out;
    const std::string prefix = parent_layer_id + ".";
    for (const auto& id : layer_ids())
        if (id.starts_with(prefix))
            out.push_back(id);
    return out;
}

Key* LayoutRoot::key_at(Point p, const std::vector<LayerId>& active_layer_ids)
{
    auto it = hit_rects_.find(active_layer_ids);
    if (it == hit_rects_.end()) {
        // All visible keys sorted by z-order. Keys of the active layer have
        // priority over non-layer keys (layer switcher, hide, etc.).
        std::vector<Key*> keys;
        for (auto lit = active_layer_ids.rbegin(); lit != active_layer_ids.rend(); ++lit) {
            auto lk = root_->layer_keys(*lit);
            keys.insert(keys.end(), lk.rbegin(), lk.rend());
        }
        auto nk = root_->layer_keys(std::nullopt);
        keys.insert(keys.end(), nk.rbegin(), nk.rend());

        std::vector<HitRect> rects;
        for (Key* k : keys) {
            if (const auto r = k->hit_rect())
                rects.push_back({r->x, r->y, r->right(), r->bottom(), k});
        }
        it = hit_rects_.emplace(active_layer_ids, std::move(rects)).first;
    }

    for (const HitRect& hr : it->second) {
        if (p.x >= hr.x0 && p.x < hr.x1 && p.y >= hr.y0 && p.y < hr.y1) {
            if (!hr.key->geometry || hr.key->canvas_border_path().contains(p))
                return hr.key;
        }
    }
    return nullptr;
}

void LayoutRoot::init_chamfer_sizes()
{
    std::map<LayerId, double> chamfer_sizes;
    std::vector<LayerId> layers{std::nullopt};
    for (const auto& id : layer_ids())
        layers.emplace_back(id);

    for (const LayerId& lid : layers) {
        // most frequent key width or height of the layer
        std::map<double, int> hist;
        for (Key* key : root_->layer_keys(lid)) {
            const Rect& r = key->border_rect();
            hist[std::min(r.w, r.h)]++;
        }
        if (hist.empty())
            continue;
        std::pair<int, double> best{0, 0.0};
        for (const auto& [size, count] : hist)
            best = std::max(best, std::pair<int, double>{count, size});
        chamfer_sizes[lid] = best.second * 0.5;
    }

    for (Key* key : root_->global_keys()) {
        if (key->chamfer_size)
            continue;
        if (const auto it = chamfer_sizes.find(key->get_layer()); it != chamfer_sizes.end())
            key->chamfer_size = it->second;
    }
}

}  // namespace onboard
