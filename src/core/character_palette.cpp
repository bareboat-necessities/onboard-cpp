// Copyright © 2016-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "character_palette.hpp"

#include "keyboard.hpp"
#include "log.hpp"

#include <glib.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace onboard {

namespace {

constexpr std::string_view LOG = "CharacterPalette";
const Point EMOJI_IMAGE_MARGIN{1.5, 2.5};
const Point EMOJI_HEADER_MARGIN{2.5, 3.5};

double now_s() { return static_cast<double>(g_get_monotonic_time()) / 1e6; }

/// Port of Rect.flow_layout(), growing horizontally, row by row.
std::vector<Rect> flow_layout(const Rect& area, const Rect& item, std::size_t n, Rect& bounds)
{
    std::vector<Rect> rects;
    bounds = Rect{area.x, area.y, 0.0, area.h};
    if (n == 0 || item.h <= 0.0)
        return rects;
    const std::size_t nrows = std::max<std::size_t>(1, static_cast<std::size_t>(area.h / item.h));
    const std::size_t ncols = (n + nrows - 1) / nrows;
    for (std::size_t row = 0; row < nrows && rects.size() < n; ++row) {
        for (std::size_t col = 0; col < ncols && rects.size() < n; ++col) {
            const Rect r{area.x + item.w * static_cast<double>(col), area.y + item.h * static_cast<double>(row),
                         item.w, item.h};
            bounds = bounds.united(r);
            rects.push_back(r);
        }
    }
    return rects;
}

/// Rect.grow(): scale size around the center.
Rect grow(const Rect& r, double kx, double ky)
{
    const double w = r.w * kx, h = r.h * ky;
    return {r.x + (r.w - w) / 2.0, r.y + (r.h - h) / 2.0, w, h};
}

}  // namespace

CharacterPalette::CharacterPalette(Keyboard& keyboard, LayoutPanel& panel, std::filesystem::path emoji_image_dir)
    : keyboard_(keyboard),
      panel_(panel),
      emoji_dir_(std::move(emoji_image_dir)),
      content_type_(panel.panel_class == PanelClass::EmojiPalette ? "emoji" : "symbols"),
      data_(content_type_),
      has_emoji_(panel.panel_class == PanelClass::EmojiPalette)
{
}

CharacterPalette::~CharacterPalette()
{
    step_timer_.stop();
    std::vector<Key*> keys;
    for (auto& [i, key] : visible_)
        keys.push_back(key);
    keys.insert(keys.end(), header_keys_.begin(), header_keys_.end());
    keyboard_.forget_keys(keys);
}

bool CharacterPalette::build()
{
    auto* background = dynamic_cast<Key*>(panel_.find_id("character-palette"));
    auto* header_template = dynamic_cast<Key*>(panel_.find_id("palette-header-template"));
    auto* key_template = dynamic_cast<Key*>(panel_.find_id("palette-key-template"));
    if (!background || !header_template || !key_template) {
        OB_WARN(LOG, "palette panel '", panel_.id, "' lacks its template keys");
        return false;
    }
    key_template_ = key_template;
    grid_group_ = "_" + content_type_;

    // header row of category keys along the bottom, at 100% key size
    Rect remaining = background->border_rect().deflate(background->border);
    const Rect header_border = header_template->border_rect();
    Rect header_rect = remaining;
    header_rect.y = remaining.y + remaining.h - header_border.h;
    header_rect.h = header_border.h;

    const auto labels = data_.category_labels();
    const double hw = labels.empty() ? 0.0 : header_rect.w / static_cast<double>(labels.size());
    for (std::size_t i = 0; i < labels.size(); ++i) {
        auto key = std::make_unique<Key>();
        key->set_id("_palette_header" + std::to_string(i));
        key->type = KeyType::Button;
        key->code = static_cast<long long>(i);
        key->set_border_rect({header_rect.x + hw * static_cast<double>(i), header_rect.y, hw, header_rect.h});
        key->group = "_" + content_type_ + "_header";
        key->theme = key_template->theme;
        key->color_scheme = key_template->color_scheme;
        key->unlatch_layer = false;
        key->variant = KeyVariant::Bar;  // transparent until active
        key->label_margin = {1.0, 1.0};
        const std::string label(labels[i]);
        const std::string fn = has_emoji_ ? emoji_filename_from_sequence(label) : std::string();
        if (!fn.empty() && std::filesystem::exists(emoji_dir_ / fn)) {
            key->image_filenames[ImageSlot::Normal] = fn;
            key->image_style = ImageStyle::Desaturated;
            key->label_margin = EMOJI_HEADER_MARGIN;
        }
        else {
            key->set_labels({{0u, label}});
        }
        header_keys_.push_back(key.get());
        panel_.append_item(std::move(key));
    }
    remaining.h -= header_rect.h;

    // the scrolled grid, with a fixed logical size
    auto grid = std::make_unique<LayoutPanel>();
    grid->id = "_character_grid";
    grid->fixed_log_rect = true;
    grid->set_border_rect(remaining);
    grid_ = static_cast<LayoutPanel*>(&panel_.append_item(std::move(grid)));

    // flow all characters, subcategory after subcategory, to the right
    const Rect key_rect = key_template->border_rect();
    const double subcategory_spacing = key_rect.w * 0.25;
    Rect flow = remaining;
    flow.w = 0.0;
    std::optional<Rect> bounding_box, category_rect;
    const auto& subcategories = data_.subcategories();
    for (std::size_t i = 0; i < subcategories.size(); ++i) {
        const auto& sc = subcategories[i];
        Rect bounds;
        const auto rects = flow_layout(flow, key_rect, sc.sequences.size(), bounds);
        labels_.insert(labels_.end(), sc.sequences.begin(), sc.sequences.end());
        rects_.insert(rects_.end(), rects.begin(), rects.end());
        bounding_box = bounding_box ? bounding_box->united(bounds) : bounds;
        if (sc.level == 0) {  // a new category starts
            if (category_rect)
                category_rects_.push_back(*category_rect);
            category_rect = bounds;
        }
        category_rect = category_rect ? category_rect->united(bounds) : bounds;
        flow.x += bounds.w;
        if (i + 1 < subcategories.size()) {
            Rect r = flow;
            r.w = subcategory_spacing;
            separators_.push_back(grow(r, 0.125, 0.75));
        }
        flow.x += subcategory_spacing;
    }
    if (category_rect)
        category_rects_.push_back(*category_rect);
    scroll_rect_ = bounding_box.value_or(remaining);
    set_active_category(0);
    OB_DEBUG(LOG, content_type_, ": ", labels_.size(), " characters in ", category_rects_.size(), " categories");
    return true;
}

bool CharacterPalette::owns_header_key(const Key* key) const
{
    return std::find(header_keys_.begin(), header_keys_.end(), key) != header_keys_.end();
}

bool CharacterPalette::grid_contains(Point canvas) const
{
    if (!grid_ || !grid_->is_path_visible())
        return false;
    return grid_->canvas_border_rect().contains(canvas);
}

bool CharacterPalette::is_background_at(Point canvas) const
{
    for (const auto& [i, key] : visible_)
        if (key->canvas_border_rect().contains(canvas))
            return false;
    return true;
}

double CharacterPalette::scale_canvas_to_log(double d) const
{
    const KeyContext& ctx = grid_->context;
    return ctx.canvas_rect.w > 0.0 ? d * ctx.log_rect.w / ctx.canvas_rect.w : d;
}

void CharacterPalette::scroll_to_category(int index)
{
    set_active_category(index);
    double x = 0.0;
    if (index >= 0 && static_cast<std::size_t>(index) < category_rects_.size())
        x = category_rects_[static_cast<std::size_t>(index)].x - scroll_rect_.x;
    set_offset(-x);
}

void CharacterPalette::set_active_category(int index)
{
    if (index == active_category_)
        return;
    active_category_ = index;
    std::vector<Key*> changed;
    for (Key* key : header_keys_) {
        const bool active = std::get<long long>(key->code) == index;
        if (key->active != active) {
            key->active = active;
            changed.push_back(key);
        }
    }
    keyboard_.redraw(changed);
}

void CharacterPalette::set_offset(double offset)
{
    step_timer_.stop();
    last_step_time_ = -1.0;
    velocity_ = 0.0;
    target_offset_.reset();
    const double visible_w = grid_ ? grid_->border_rect().w : 0.0;
    offset_ = std::clamp(offset, std::min(0.0, visible_w - scroll_rect_.w), 0.0);
    update_contents();
}

void CharacterPalette::on_layout_fitted() { update_contents(); }

Key* CharacterPalette::make_key(std::size_t index)
{
    const std::string label(labels_[index]);
    auto key = std::make_unique<Key>();
    key->set_id("_palette_character" + std::to_string(index));
    key->type = KeyType::Char;
    key->code = label;
    key->action = KeyAction::DelayedStroke;
    key->group = g_utf8_strlen(label.c_str(), -1) <= 2 ? grid_group_ : key->id;
    key->theme = key_template_->theme;
    key->color_scheme = key_template_->color_scheme;
    key->variant = KeyVariant::Bar;  // flat: no key cap until pressed
    key->unlatch_layer = false;
    const std::string fn = has_emoji_ ? emoji_filename_from_sequence(label) : std::string();
    if (!fn.empty() && std::filesystem::exists(emoji_dir_ / fn)) {
        key->image_filenames[ImageSlot::Normal] = fn;
        key->image_style = ImageStyle::MultiColor;
        key->label_margin = EMOJI_IMAGE_MARGIN;
    }
    else {
        key->set_labels({{0u, label}});
    }
    key->configure_label(0);
    Key* raw = key.get();
    grid_->append_item(std::move(key));
    return raw;
}

void CharacterPalette::update_contents()
{
    if (!grid_)
        return;
    const Rect visible = grid_->border_rect();  // logical
    if (visible.is_empty())
        return;

    // which characters are (partly) visible at this offset?
    std::set<std::size_t> wanted;
    for (std::size_t i = 0; i < rects_.size(); ++i) {
        const Rect r = rects_[i].offset(offset_, 0.0);
        if (r.x < visible.x + visible.w && r.x + r.w > visible.x)
            wanted.insert(i);
    }

    // recycle keys that scrolled out of view
    auto items = grid_->take_items();
    std::vector<Key*> dead;
    for (auto it = visible_.begin(); it != visible_.end();) {
        if (!wanted.contains(it->first)) {
            dead.push_back(it->second);
            it = visible_.erase(it);
        }
        else {
            ++it;
        }
    }
    keyboard_.forget_keys(dead);
    for (auto& item : items) {
        Key* key = static_cast<Key*>(item.get());
        if (std::find(dead.begin(), dead.end(), key) == dead.end())
            grid_->append_item(std::move(item));
    }
    items.clear();  // destroys the recycled keys

    bool created = false;
    for (std::size_t i : wanted) {
        if (!visible_.contains(i)) {
            visible_[i] = make_key(i);
            created = true;
        }
        visible_[i]->set_border_rect(rects_[i].offset(offset_, 0.0));
    }

    // position the keys, clip to the grid and draw the separators
    const Rect canvas = grid_->canvas_border_rect();
    if (!canvas.is_empty()) {
        grid_->do_fit_inside_canvas(canvas);
        grid_->clip_rect = canvas;
        grid_->separators.clear();
        for (const Rect& s : separators_)
            grid_->separators.push_back(grid_->context.log_to_canvas_rect(s.offset(offset_, 0.0)));
    }
    if (LayoutRoot* layout = keyboard_.layout())
        layout->invalidate_caches();

    // header follows the scroll position
    const double x = scroll_rect_.x - offset_;
    int category = 0;
    for (std::size_t i = 0; i < category_rects_.size(); ++i) {
        if (x < category_rects_[i].x - 0.5)
            break;
        category = static_cast<int>(i);
    }
    set_active_category(category);

    if (created)
        keyboard_.redraw_labels(false);  // font sizes for the new keys
    keyboard_.redraw_item(*grid_);
}

// --- kinetic scrolling -----------------------------------------------------------

void CharacterPalette::drag_begin(Point canvas)
{
    drag_active_ = false;
    drag_begin_point_ = canvas;
    drag_begin_offset_ = offset_;
    drag_begin_time_ = now_s();
    dampening_ = 20.0;
    if (is_background_at(canvas)) {  // background starts scrolling right away
        drag_active_ = true;
        start_animation();
    }
}

void CharacterPalette::drag_update(Point canvas)
{
    if (!drag_begin_point_)
        return;
    const double dx = canvas.x - drag_begin_point_->x;
    const double dy = canvas.y - drag_begin_point_->y;
    if (!drag_active_) {
        const double dt = std::max(1e-3, now_s() - drag_begin_time_);
        constexpr double d_thresh = 12.0, v_thresh = 100.0;
        if (std::abs(dx) > d_thresh && std::abs(dx) / dt > v_thresh) {
            drag_active_ = true;
            start_animation();
        }
        else if (std::abs(dy) > d_thresh && std::abs(dy) / dt > v_thresh) {
            drag_cancel();  // vertical: the y axis is locked
            return;
        }
    }
    if (drag_active_)
        target_offset_ = drag_begin_offset_ + scale_canvas_to_log(dx);
}

void CharacterPalette::drag_end()
{
    drag_active_ = false;
    drag_begin_point_.reset();
    target_offset_.reset();
    dampening_ = 3.0;  // coast
}

void CharacterPalette::drag_cancel() { drag_end(); }

void CharacterPalette::start_animation()
{
    last_step_time_ = -1.0;
    step_timer_.start(1.0 / 60.0, [this] { return step_animation(); });
}

bool CharacterPalette::step_animation()
{
    if (!grid_)
        return false;
    const KeyContext& ctx = grid_->context;
    const double scale = ctx.log_rect.w > 0.0 ? ctx.canvas_rect.w / ctx.log_rect.w : 1.0;
    double force = 0.0;
    const double t = now_s();
    if (last_step_time_ >= 0.0) {
        const double dt = std::min(t - last_step_time_, 0.1);  // stay in the stable range
        constexpr double mass = 0.002, limit_dampening = 15.0, limit_force_scale = 0.25;
        const double offset_c = offset_ * scale;
        std::optional<double> target_c;
        if (target_offset_)
            target_c = *target_offset_ * scale;
        const double tleft = 0.0;
        const double tright = std::min(0.0, (grid_->border_rect().w - scroll_rect_.w) * scale);
        const double dleft = offset_c - tleft;
        const double dright = offset_c - tright;
        if (dleft > 0.0) {  // past the start
            force -= dleft * limit_force_scale;
            dampening_ = limit_dampening;
            if (!drag_active_ && !target_c)
                target_c = tleft;  // snap to the edge
        }
        else if (dright < 0.0) {  // past the end
            force -= dright * limit_force_scale;
            dampening_ = limit_dampening;
            if (!drag_active_ && !target_c)
                target_c = tright;
        }
        if (target_c)
            force += *target_c - offset_c;
        velocity_ += force / mass * dt;
        velocity_ *= std::exp(dt * -dampening_);
        offset_ = (offset_c + velocity_ * dt) / scale;
        if (target_c)
            target_offset_ = *target_c / scale;
        update_contents();
    }
    last_step_time_ = t;

    // stop when the movement has died down
    constexpr double eps = 0.5;
    if (!drag_begin_point_ && std::abs(force) < eps && velocity_ * velocity_ < eps * eps) {
        last_step_time_ = -1.0;
        target_offset_.reset();
        return false;
    }
    return true;
}

}  // namespace onboard
