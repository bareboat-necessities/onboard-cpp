// Copyright © 2007 Martin Böhme <martin.bohm@kubuntu.org>
// Copyright © 2009 Chris Jones <tortoise@tortuga>
// Copyright © 2010 Francesco Fumanti <francesco.fumanti@gmx.net>
// Copyright © 2011 Alan Bell <alanbell@ubuntu.com>
// Copyright © 2012 Gerd Kohlberger <lowfi@chello.at>
// Copyright © 2009-2016 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "renderer.hpp"

#include "core/log.hpp"
#include "core/util.hpp"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <set>

namespace fs = std::filesystem;

namespace onboard {

using std::numbers::pi;

namespace {

constexpr std::string_view LOG = "Renderer";
constexpr int BASE_FONTDESCRIPTION_SIZE = 10000000;

// Python's int(round(x)) rounds half to even, like nearbyint.
int py_round(double v) { return static_cast<int>(std::nearbyint(v)); }

/// Convert a GdkPixbuf to a premultiplied ARGB32 cairo image surface.
cairo_surface_t* surface_from_pixbuf(GdkPixbuf* pixbuf)
{
    const int w = gdk_pixbuf_get_width(pixbuf);
    const int h = gdk_pixbuf_get_height(pixbuf);
    const int n_channels = gdk_pixbuf_get_n_channels(pixbuf);
    const int src_stride = gdk_pixbuf_get_rowstride(pixbuf);
    const guchar* src = gdk_pixbuf_read_pixels(pixbuf);
    const bool has_alpha = gdk_pixbuf_get_has_alpha(pixbuf);

    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
        return surface;
    cairo_surface_flush(surface);
    unsigned char* dst = cairo_image_surface_get_data(surface);
    const int dst_stride = cairo_image_surface_get_stride(surface);
    for (int y = 0; y < h; ++y) {
        const guchar* s = src + y * src_stride;
        auto* d = reinterpret_cast<uint32_t*>(dst + y * dst_stride);
        for (int x = 0; x < w; ++x, s += n_channels) {
            const uint32_t a = has_alpha ? s[3] : 255;
            const uint32_t r = (s[0] * a + 127) / 255;
            const uint32_t g = (s[1] * a + 127) / 255;
            const uint32_t b = (s[2] * a + 127) / 255;
            d[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    cairo_surface_mark_dirty(surface);
    return surface;
}

/// Render an SVG file with librsvg into an image surface that fits into
/// width x height while keeping the aspect ratio (like
/// gdk_pixbuf_new_from_file_at_size, without needing the pixbuf loader).
cairo_surface_t* render_svg(const fs::path& filename, double width, double height)
{
    GError* error = nullptr;
    RsvgHandle* handle = rsvg_handle_new_from_file(filename.c_str(), &error);
    if (!handle) {
        OB_ERROR(LOG, "loading image '", filename.string(), "' failed: ", error ? error->message : "?");
        if (error)
            g_error_free(error);
        return nullptr;
    }
    double iw = 0, ih = 0;
    if (!rsvg_handle_get_intrinsic_size_in_pixels(handle, &iw, &ih) || iw <= 0 || ih <= 0) {
        iw = width;
        ih = height;
    }
    const double scale = std::min(width / iw, height / ih);
    const int w = std::max(1, static_cast<int>(iw * scale + 0.5));
    const int h = std::max(1, static_cast<int>(ih * scale + 0.5));

    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    {
        CairoPtr cr(cairo_create(surface));
        const RsvgRectangle viewport{0, 0, static_cast<double>(w), static_cast<double>(h)};
        if (!rsvg_handle_render_document(handle, cr.get(), &viewport, &error)) {
            OB_ERROR(LOG, "rendering image '", filename.string(), "' failed: ", error ? error->message : "?");
            if (error)
                g_error_free(error);
        }
    }
    g_object_unref(handle);
    return surface;
}

}  // namespace

Renderer::Renderer(PangoContext* context) : context_(PANGO_CONTEXT(g_object_ref(context)))
{
    for (auto& l : layouts_)
        l = pango_layout_new(context_);
    font_desc_ = pango_font_description_from_string("Sans");
}

Renderer::~Renderer()
{
    for (auto& l : layouts_)
        if (l)
            g_object_unref(l);
    if (font_desc_)
        pango_font_description_free(font_desc_);
    g_object_unref(context_);
}

void Renderer::set_theme(const Theme* theme)
{
    theme_ = theme;
    const std::string font = theme ? theme->key_label_font : std::string();
    if (font != font_name_ || !font_desc_) {
        font_name_ = font;
        if (font_desc_)
            pango_font_description_free(font_desc_);
        font_desc_ = pango_font_description_from_string(font.c_str());
        // Without a family fontconfig may fall back to a serif font.
        if (!pango_font_description_get_family(font_desc_))
            pango_font_description_set_family(font_desc_, "Sans");
        popup_indicator_.clear();
    }
}

PangoLayout* Renderer::prepared_layout(const std::string& text, int font_size, int slot)
{
    PangoLayout* layout = layouts_[slot];
    pango_layout_set_text(layout, text.c_str(), -1);
    pango_layout_set_width(layout, -1);  // no wrapping, ellipsization
    pango_font_description_set_size(font_desc_, std::max(1, font_size));
    pango_layout_set_font_description(layout, font_desc_);
    return layout;
}

// ---------------------------------------------------------------------------
// labels and font sizes
// ---------------------------------------------------------------------------

Point Renderer::text_base_extents(const std::string& text) { return calc_label_base_extents(text); }

Point Renderer::calc_label_base_extents(const std::string& label)
{
    PangoLayout* layout = pango_layout_new(context_);
    pango_layout_set_text(layout, label.c_str(), -1);
    pango_layout_set_width(layout, -1);
    pango_font_description_set_size(font_desc_, BASE_FONTDESCRIPTION_SIZE);
    pango_layout_set_font_description(layout, font_desc_);
    int w = 0, h = 0;
    pango_layout_get_size(layout, &w, &h);  // Pango units
    g_object_unref(layout);
    const double scale = static_cast<double>(PANGO_SCALE) * BASE_FONTDESCRIPTION_SIZE;
    return {(w ? w : 1.0) / scale, (h ? h : 1.0) / scale};
}

Point Renderer::label_base_extents(const Key& key, uint32_t mod_mask)
{
    auto& cache = key.render_cache.label_extents;
    if (const auto it = cache.find(mod_mask); it != cache.end())
        return it->second;
    const Point e = calc_label_base_extents(key.label);
    cache[mod_mask] = e;
    return e;
}

int Renderer::best_font_size(const Key& key, uint32_t mod_mask)
{
    // Base this on the unpressed rect, so the fake physical key action
    // doesn't change the font size and invalidate cached surfaces.
    const Rect rect = key.label_rect(key.unpressed_rect());
    const Point e = label_base_extents(key, mod_mask);
    const double size_w = key.context.scale_log_to_canvas_x(rect.w - key.label_margin.x * 2) / e.x;
    const double size_h = key.context.scale_log_to_canvas_y(rect.h - key.label_margin.y * 2) / e.y;
    const double size = std::min(size_w, size_h);
    return size > 0 ? static_cast<int>(size) : 0;
}

std::vector<Key*> Renderer::update_labels(LayoutRoot& layout, uint32_t mod_mask, LOD lod)
{
    auto changed = update_labels(layout.item(), mod_mask, lod);
    layout.set_font_sizes_valid(true);
    return changed;
}

std::vector<Key*> Renderer::update_labels(LayoutItem& root, uint32_t mod_mask, LOD lod)
{
    std::set<Key*> changed;
    if (lod == LOD::Full) {  // no label changes necessary while dragging
        for (Key* key : root.keys()) {
            const std::string old = key->label;
            key->configure_label(mod_mask);
            if (key->label != old) {
                key->invalidate_label_extents();
                changed.insert(key);
            }
        }
    }

    for (auto& [group, keys] : root.key_groups()) {
        int max_size = 0;
        for (Key* key : keys) {
            if (key->fixed_font)
                continue;
            const int best = best_font_size(*key, mod_mask);
            if (best) {
                if (key->ignore_group) {
                    if (key->font_size != best) {
                        key->font_size = best;
                        changed.insert(key);
                    }
                }
                else if (!max_size || best < max_size) {
                    max_size = best;
                }
            }
        }
        for (Key* key : keys) {
            if (key->font_size != max_size && !key->ignore_group && !key->fixed_font) {
                key->font_size = max_size;
                changed.insert(key);
            }
        }
    }
    return {changed.begin(), changed.end()};
}

const std::string& Renderer::popup_indicator()
{
    if (popup_indicator_.empty()) {
        // the shortest ellipsis possible with the current font
        int wmin = -1;
        for (const char* candidate : {"…", "..."}) {
            PangoLayout* l = prepared_layout(candidate, BASE_FONTDESCRIPTION_SIZE, 2);
            int w = 0, h = 0;
            pango_layout_get_size(l, &w, &h);
            if (wmin < 0 || w < wmin) {
                wmin = w;
                popup_indicator_ = candidate;
            }
        }
    }
    return popup_indicator_;
}

// ---------------------------------------------------------------------------
// layout level drawing
// ---------------------------------------------------------------------------

Rgba Renderer::layer_fill_rgba(int layer_index) const
{
    if (color_scheme_)
        return color_scheme_->layer_fill_rgba(layer_index);
    return {0.5, 0.5, 0.5, 1.0};
}

Rgba Renderer::background_rgba(const ViewStyle& style) const
{
    Rgba c = layer_fill_rgba(0);
    c.a *= style.background_opacity;
    return c;
}

Rect Renderer::keyboard_frame_rect(LayoutRoot* layout, const ViewStyle& style, const Rect& allocation) const
{
    if (layout)
        return layout->item().canvas_border_rect().inflate(style.frame_width).to_int();
    return allocation.to_int();
}

bool Renderer::draw_layout(cairo_t* cr, LayoutRoot& layout, const ViewStyle& style, const Rect& allocation,
                           LOD lod, bool draw_cached)
{
    transparent_background_ = style.transparent_background;
    show_secondary_labels_ = style.show_secondary_labels;
    scaling_factor_ = style.scaling_factor;

    if (!layout.font_sizes_valid())
        update_labels(layout, 0, lod);  // caller updates with the real mask first

    double x1, y1, x2, y2;
    cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
    const Point extra = layout.item().context.scale_log_to_canvas({2.0, 2.0});
    const Rect damage = Rect::from_extents(x1, y1, x2, y2).inflate(extra);

    const bool decorated = draw_background(cr, layout, style, allocation, lod);

    const auto& layer_ids = layout.layer_ids();
    double alpha = 1.0;
    if (style.transparent_background)
        alpha = 0.0;
    else if (decorated)
        alpha = background_rgba(style).a;

    draw_layer_key_background(cr, layout, alpha, nullptr, std::nullopt, lod, damage);
    if (!layer_ids.empty())
        draw_layer_key_background(cr, layout, alpha, nullptr, layer_ids[0], lod, damage);

    draw_tree(cr, layout, layout.item(), damage, lod, draw_cached && lod == LOD::Full);
    return decorated;
}

bool Renderer::draw_background(cairo_t* cr, LayoutRoot& layout, const ViewStyle& style, const Rect& allocation,
                               LOD lod)
{
    bool transparent_bg = false;
    bool plain_bg = false;

    auto clear = [cr] {
        cairo_save(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_restore(cr);
    };

    if (style.has_window_decoration) {
        if (style.supports_alpha && style.transparent_background)
            clear();
        else
            plain_bg = true;
    }
    else {
        if (style.supports_alpha) {
            clear();
            if (!style.transparent_background)
                transparent_bg = true;
        }
        else {
            plain_bg = true;
        }
    }

    if (plain_bg) {
        set_source(cr, layer_fill_rgba(0));
        cairo_paint(cr);
    }

    if (transparent_bg) {
        const Rect rect = keyboard_frame_rect(&layout, style, allocation);
        const Rgba fill = background_rgba(style);
        double fill_gradient = theme_ ? theme_->background_gradient : 0.0;
        PatternPtr pat;
        if (lod == LOD::Minimal || fill_gradient == 0.0) {
            set_source(cr, fill);
        }
        else {
            fill_gradient /= 100.0;
            const double direction = theme_ ? theme_->key_gradient_direction : 0.0;
            const double alpha = -pi / 2.0 + pi * direction / 180.0;
            const auto gl = gradient_line(rect, alpha);
            pat.reset(cairo_pattern_create_linear(gl[0], gl[1], gl[2], gl[3]));
            const Rgba c0 = brighten(+fill_gradient * .5, fill);
            const Rgba c1 = brighten(-fill_gradient * .5, fill);
            cairo_pattern_add_color_stop_rgba(pat.get(), 0, c0.r, c0.g, c0.b, c0.a);
            cairo_pattern_add_color_stop_rgba(pat.get(), 1, c1.r, c1.g, c1.b, c1.a);
            cairo_set_source(cr, pat.get());
        }

        if (style.can_draw_frame)
            roundrect_arc(cr, rect, CORNER_RADIUS);
        else
            rectangle(cr, rect);
        cairo_fill(cr);

        if (style.can_draw_frame) {
            // inner decoration line, drawn with the background source
            roundrect_arc(cr, rect.deflate(1), CORNER_RADIUS);
            cairo_stroke(cr);
        }
    }
    return transparent_bg;
}

void Renderer::draw_layer_key_background(cairo_t* cr, LayoutRoot& layout, double alpha, LayoutItem* item,
                                         const LayerId& layer_id, LOD lod, const Rect& damage)
{
    draw_dish_key_background(cr, layout, alpha, item, layer_id);
    draw_shadows(cr, layout, layer_id, lod, damage);
}

void Renderer::draw_dish_key_background(cairo_t* cr, LayoutRoot& layout, double alpha, LayoutItem* item,
                                        const LayerId& layer_id)
{
    // Black background following the contours of key clusters to simulate
    // the opening in the keyboard plane.
    if (!theme_ || theme_->key_style != KeyStyle::Dish)
        return;
    const KeyContext& ctx = layout.item().context;
    cairo_push_group(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 1);
    const Point enlargement = ctx.scale_log_to_canvas({0.8, 0.8});
    const double corner_radius = ctx.scale_log_to_canvas_x(2.4);
    LayoutItem& scope = item ? *item : layout.item();
    for (Key* key : scope.layer_keys(layer_id)) {
        roundrect_curve(cr, key->canvas_fullsize_rect().inflate(enlargement), corner_radius);
        cairo_fill(cr);
    }
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, alpha);
}

void Renderer::draw_shadows(cairo_t* cr, LayoutRoot& layout, const LayerId& layer_id, LOD lod, const Rect& damage)
{
    if (lod != LOD::Full || !theme_ || theme_->key_shadow_strength == 0.0)
        return;
    select_shadow_quality(cr, layout);
    cairo_save(cr);
    for (Key* key : layout.item().layer_keys(layer_id))
        if (damage.intersects(key->canvas_border_rect()))
            draw_shadow_cached(cr, *key);
    cairo_restore(cr);
}

void Renderer::select_shadow_quality(cairo_t* cr, LayoutRoot& layout)
{
    if (shadow_quality_valid_)
        return;
    shadow_quality_valid_ = true;

    // Pick the best quality whose estimated full refresh stays below 30ms.
    const auto& layer_ids = layout.layer_ids();
    std::vector<Key*> keys = layout.item().layer_keys(layer_ids.empty() ? LayerId{} : LayerId{layer_ids[0]});
    const size_t total = keys.size();
    if (keys.size() > 10)
        keys.resize(10);
    int quality = 1;
    if (!keys.empty()) {
        for (int q = 0; q < 2; ++q) {
            quality = q;
            const auto begin = std::chrono::steady_clock::now();
            for (Key* key : keys)
                create_shadow_surface(cr, *key, shadow_presets_[q].first, 0.1);
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
            const double estimate = elapsed / static_cast<double>(keys.size()) * static_cast<double>(total);
            OB_DEBUG(LOG, "shadow quality ", q, ": estimated refresh ", estimate * 1000, "ms");
            if (estimate > 0.03)
                break;
        }
    }
    shadow_steps_ = shadow_presets_[quality].first;
    shadow_alpha_ = shadow_presets_[quality].second;
    for (Key* key : layout.item().keys())
        key->invalidate_shadow();
}

void Renderer::draw_tree(cairo_t* cr, LayoutRoot& layout, LayoutItem& item, const Rect& damage, LOD lod,
                         bool cached)
{
    if (!item.visible || !damage.intersects(item.canvas_border_rect()))
        return;

    if (item.clip_rect) {
        cairo_save(cr);
        rectangle(cr, item.clip_rect->to_int());
        cairo_clip(cr);
    }

    if (const Key* key = item.as_key()) {
        if (cached && key->can_draw_cached())
            draw_key_cached(cr, *key);
        else
            draw_key(cr, *key, lod);
    }
    else if (item.layer_id) {
        // layer background
        const auto& layer_ids = layout.layer_ids();
        const auto it = std::find(layer_ids.begin(), layer_ids.end(), *item.layer_id);
        const int layer_index = it == layer_ids.end() ? 0 : static_cast<int>(it - layer_ids.begin());
        if (item.parent() && layer_index != 0) {
            rectangle(cr, item.parent()->canvas_rect().inflate(1));
            set_source(cr, color_scheme_ ? color_scheme_->layer_fill_rgba(layer_index) : Rgba{0.5, 0.5, 0.5, 0.9});
            cairo_fill(cr);
            draw_layer_key_background(cr, layout, 1.0, &item, item.layer_id, lod, damage);
        }
    }

    for (const auto& child : item.items())
        draw_tree(cr, layout, *child, damage, lod, cached);

    if (item.kind() == LayoutItem::Kind::Panel)
        draw_separators(cr, static_cast<const LayoutPanel&>(item).separators, damage);

    if (item.clip_rect)
        cairo_restore(cr);
}

void Renderer::draw_separators(cairo_t* cr, const std::vector<Rect>& rects, const Rect& damage)
{
    // port of CharacterPalette.draw_separators()
    if (rects.empty())
        return;
    const Rect& r0 = rects.front();
    PatternPtr pat(cairo_pattern_create_linear(r0.x, r0.y, r0.x, r0.y + r0.h));
    cairo_pattern_add_color_stop_rgba(pat.get(), 0.0, 0, 0, 0, 1);
    cairo_pattern_add_color_stop_rgba(pat.get(), 0.5, 0.3, 0.3, 0.3, 1);
    cairo_pattern_add_color_stop_rgba(pat.get(), 1.0, 0, 0, 0, 1);
    cairo_set_source(cr, pat.get());
    cairo_set_line_width(cr, 2);
    for (const Rect& r : rects) {
        if (!damage.intersects(r))
            continue;
        const double xc = r.x + r.w / 2.0;
        cairo_move_to(cr, xc, r.y);
        cairo_line_to(cr, xc, r.y + r.h);
        cairo_stroke(cr);
    }
}

// ---------------------------------------------------------------------------
// keys
// ---------------------------------------------------------------------------

std::optional<KeyRenderCache::Surface> Renderer::create_key_surface(cairo_t* base, const Key& key)
{
    const Rect rect = key.canvas_rect();
    const Rect clip = rect.inflate(key.extra_render_size()).to_int();
    if (clip.w <= 0 || clip.h <= 0)
        return std::nullopt;
    cairo_surface_t* surface = cairo_surface_create_similar(cairo_get_target(base), CAIRO_CONTENT_COLOR_ALPHA,
                                                            static_cast<int>(clip.w), static_cast<int>(clip.h));
    {
        CairoPtr cr(cairo_create(surface));
        cairo_translate(cr.get(), -clip.x, -clip.y);
        draw_key(cr.get(), key, LOD::Full);
    }
    const Rect border = key.canvas_border_rect();
    return KeyRenderCache::Surface{share_surface(surface), clip, {border.x, border.y}};
}

void Renderer::draw_key_cached(cairo_t* cr, const Key& key)
{
    auto& surfaces = key.render_cache.key_surfaces;
    const auto cache_key = std::make_pair(key.label, key.font_size >> 8);
    auto it = surfaces.find(cache_key);
    if (it == surfaces.end()) {
        if (!key.font_size)
            return;
        auto entry = create_key_surface(cr, key);
        if (!entry)
            return;
        it = surfaces.emplace(cache_key, std::move(*entry)).first;
    }
    // Scrolled keys move: draw the cached image at the key's current spot.
    const Rect border = key.canvas_border_rect();
    const double dx = std::round(border.x - it->second.origin.x);
    const double dy = std::round(border.y - it->second.origin.y);
    cairo_set_source_surface(cr, surface_of(it->second.surface), it->second.rect.x + dx, it->second.rect.y + dy);
    cairo_paint(cr);
}

void Renderer::draw_key(cairo_t* cr, const Key& key, LOD lod)
{
    if (key.variant == KeyVariant::Bar && !(key.pressed || key.active || key.scanned)) {
        // bar keys blend in with the word list bar, draw only when pressed
    }
    else {
        draw_geometry(cr, key, lod);
    }
    draw_image(cr, key, lod);
    draw_label(cr, key, lod);
}

void Renderer::build_canvas_path(cairo_t* cr, const Key& key, std::optional<Rect> rect)
{
    const double roundness = key.get_theme().roundrect_radius;
    if (key.geometry) {
        const double chamfer = key.context.scale_log_to_canvas_y(key.get_chamfer_size());
        rounded_path(cr, key.canvas_path(), roundness, chamfer);
    }
    else {
        const Rect r = rect.value_or(key.canvas_rect());
        if (roundness != 0.0)
            roundrect_curve(cr, r, roundness);
        else
            rectangle(cr, r);
    }
}

void Renderer::draw_geometry(cairo_t* cr, const Key& key, LOD lod)
{
    if (!key.show_face && !key.show_border)
        return;

    double line_width = 0.0;
    if (lod == LOD::Full && key.show_border) {
        const double scale = key.stroke_width();
        if (scale != 0.0) {
            const Point t = key.layout_root().context.scale_log_to_canvas({1.0, 1.0});
            line_width = (t.x + t.y) / 2.4;
            line_width = std::min(line_width, 3.0) * scale;
            line_width = std::max(line_width, 1.0);
        }
    }

    const Rgba fill = key.fill_color();
    switch (key.get_style()) {
    case KeyStyle::Flat:
        draw_flat_key(cr, key, fill, line_width);
        break;
    case KeyStyle::Gradient:
        draw_gradient_key(cr, key, fill, line_width, lod);
        break;
    case KeyStyle::Dish:
        draw_dish_key(cr, key, fill, line_width, lod);
        break;
    }
}

void Renderer::draw_flat_key(cairo_t* cr, const Key& key, const Rgba& fill, double line_width)
{
    build_canvas_path(cr, key);
    if (key.show_face) {
        set_source(cr, fill);
        if (line_width != 0.0)
            cairo_fill_preserve(cr);
        else
            cairo_fill(cr);
    }
    if (line_width != 0.0) {
        set_source(cr, key.stroke_color());
        cairo_set_line_width(cr, line_width);
        cairo_stroke(cr);
    }
    cairo_new_path(cr);
}

void Renderer::draw_gradient_key(cairo_t* cr, const Key& key, const Rgba& fill, double line_width, LOD lod)
{
    const double fill_gradient = key.get_theme().key_fill_gradient / 100.0;
    const double stroke_gradient = key.stroke_gradient();
    const double alpha = key.gradient_angle();

    const Rect rect = key.canvas_rect();
    build_canvas_path(cr, key, rect);
    const auto gl = gradient_line(rect, alpha);

    if (key.show_face) {
        PatternPtr pat;
        if (fill_gradient != 0.0 && lod != LOD::Minimal) {
            pat.reset(cairo_pattern_create_linear(gl[0], gl[1], gl[2], gl[3]));
            const Rgba c0 = brighten(+fill_gradient * .5, fill);
            const Rgba c1 = brighten(-fill_gradient * .5, fill);
            cairo_pattern_add_color_stop_rgba(pat.get(), 0, c0.r, c0.g, c0.b, c0.a);
            cairo_pattern_add_color_stop_rgba(pat.get(), 1, c1.r, c1.g, c1.b, c1.a);
            cairo_set_source(cr, pat.get());
        }
        else {
            set_source(cr, fill);
        }
        if (key.show_border)
            cairo_fill_preserve(cr);
        else
            cairo_fill(cr);
    }

    if (key.show_border) {
        PatternPtr pat;
        if (stroke_gradient != 0.0) {
            if (lod != LOD::Minimal) {
                pat.reset(cairo_pattern_create_linear(gl[0], gl[1], gl[2], gl[3]));
                const double s0 = key.pressed ? -stroke_gradient * 0.5 : +stroke_gradient * 0.5;
                const double s1 = -s0;
                const Rgba c0 = brighten(s0, fill);
                const Rgba c1 = brighten(s1, fill);
                cairo_pattern_add_color_stop_rgba(pat.get(), 0, c0.r, c0.g, c0.b, c0.a);
                cairo_pattern_add_color_stop_rgba(pat.get(), 1, c1.r, c1.g, c1.b, c1.a);
                cairo_set_source(cr, pat.get());
            }
            else {
                set_source(cr, fill);
            }
        }
        else {
            set_source(cr, key.stroke_color());
        }
        cairo_set_line_width(cr, line_width);
    }
    // Onboard strokes unconditionally; with a zero line width this only
    // clears the path.
    if (line_width > 0.0)
        cairo_stroke(cr);
    else
        cairo_new_path(cr);
}

void Renderer::draw_dish_key(cairo_t* cr, const Key& key, const Rgba& fill, double /*line_width*/, LOD lod)
{
    Rect canvas_rect = key.canvas_rect();
    const KeyGeometry geometry = key.geometry ? *key.geometry : KeyGeometry::from_rect(key.border_rect());
    const Point size_scale = geometry.scale_log_to_size({1.0, 1.0});

    // compensate for smaller size due to missing stroke
    canvas_rect = canvas_rect.inflate(1.0);

    // parameters for the base path
    const Rgba base_rgba = brighten(-0.200, fill);
    const double stroke_gradient = key.stroke_gradient();
    const double light_dir = key.light_direction() - pi * 0.5;  // 0 = light from top
    const double lightx = std::cos(light_dir);
    const double lighty = std::sin(light_dir);

    const auto [key_offset_x, key_offset_y, key_size_x, key_size_y] = key.key_offset_size(&geometry);
    const double radius_pct = std::max(key.get_theme().roundrect_radius, 2.0);
    double chamfer_size = key.get_chamfer_size();
    chamfer_size =
        (key.context.scale_log_to_canvas_x(chamfer_size) + key.context.scale_log_to_canvas_y(chamfer_size)) * 0.5;

    // parameters for the top path, the key face
    const double stroke_width = key.stroke_width();
    const double key_offset_top_y = key_offset_y - DISH_KEY_Y_OFFSET * stroke_width;
    const double scale_top_x = 1.0 - (DISH_KEY_BORDER.x * stroke_width * size_scale.x * 2.0);
    const double scale_top_y = 1.0 - (DISH_KEY_BORDER.y * stroke_width * size_scale.y * 2.0);
    const double key_size_top_x = key_size_x * scale_top_x;
    const double key_size_top_y = key_size_y * scale_top_y;
    const double chamfer_size_top = chamfer_size * (scale_top_x + scale_top_y) * 0.5;

    auto canvas_polygons = [&](double ox, double oy, double sx, double sy, double chamfer) {
        const KeyPath p = key.context.log_to_canvas_path(geometry.transformed_path(ox, oy, sx, sy));
        auto polygons = p.polygons();
        std::vector<RoundedPath> paths;
        paths.reserve(polygons.size());
        for (const auto& poly : polygons)
            paths.push_back(polygon_to_rounded_path(poly, radius_pct, chamfer));
        return std::make_pair(std::move(polygons), std::move(paths));
    };

    const auto [polygons, polygon_paths] =
        canvas_polygons(key_offset_x, key_offset_y, key_size_x, key_size_y, chamfer_size);
    const auto [polygons_top, polygon_paths_top] = canvas_polygons(
        key_offset_x, key_offset_top_y, key_size_top_x - size_scale.x, key_size_top_y - size_scale.y, chamfer_size_top);
    const auto [polygons_top1, polygon_paths_top1] =
        canvas_polygons(key_offset_x, key_offset_top_y, key_size_top_x, key_size_top_y, chamfer_size_top);

    // key border
    if (key.show_border) {
        if (lod == LOD::Minimal) {
            set_source(cr, base_rgba);
            for (const auto& path : polygon_paths) {
                rounded_polygon_path_to_cairo_path(cr, path);
                cairo_fill(cr);
            }
        }
        else {
            for (size_t i = 0; i < polygons.size() && i < polygons_top.size(); ++i)
                draw_dish_key_border(cr, polygon_paths[i], polygon_paths_top[i], polygons[i], polygons_top[i],
                                     base_rgba, stroke_gradient, lightx, lighty);
        }
    }

    // key face, the smaller top rectangle
    if (key.show_face) {
        PatternPtr pat;
        if (lod == LOD::Minimal) {
            set_source(cr, fill);
        }
        else {
            // Simulate the concave key dish with a gradient that has a
            // slightly brighter middle section.
            const double angle = key.id == "SPCE" ? pi / 2.0 : 0.0;  // space is convex
            const double fill_gradient = key.get_theme().key_fill_gradient / 100.0;
            const Rgba dark = brighten(-fill_gradient * .5, fill);
            const Rgba bright = brighten(+fill_gradient * .5, fill);
            const auto gl = gradient_line(canvas_rect, angle);
            pat.reset(cairo_pattern_create_linear(gl[0], gl[1], gl[2], gl[3]));
            cairo_pattern_add_color_stop_rgba(pat.get(), 0.0, dark.r, dark.g, dark.b, dark.a);
            cairo_pattern_add_color_stop_rgba(pat.get(), 0.5, bright.r, bright.g, bright.b, bright.a);
            cairo_pattern_add_color_stop_rgba(pat.get(), 1.0, dark.r, dark.g, dark.b, dark.a);
            cairo_set_source(cr, pat.get());
        }
        for (const auto& path : polygon_paths_top1) {
            rounded_polygon_path_to_cairo_path(cr, path);
            cairo_fill(cr);
        }
    }
}

void Renderer::draw_dish_key_border(cairo_t* cr, const RoundedPath& path, const RoundedPath& path_top,
                                    const std::vector<double>& polygon, const std::vector<double>& polygon_top,
                                    const Rgba& base_rgba, double stroke_gradient, double lightx, double lighty)
{
    const size_t n = polygon.size();
    const size_t m = path.size();
    if (n < 4 || m < 3 || path_top.size() < m || polygon_top.size() < n)
        return;

    // Lambert lighting
    std::vector<Rgba> edge_colors;
    for (size_t i = 0; i + 1 < n; i += 2) {
        const double x0 = polygon[i], y0 = polygon[i + 1];
        const double x1 = i < n - 2 ? polygon[i + 2] : polygon[0];
        const double y1 = i < n - 2 ? polygon[i + 3] : polygon[1];
        const double nx = y1 - y0;
        const double ny = -(x1 - x0);
        const double ln = std::sqrt(nx * nx + ny * ny);
        const double I = ln != 0.0 ? (nx * lightx + ny * lighty) / ln * stroke_gradient * 0.8 : 0.0;
        edge_colors.push_back(brighten(I, base_rgba));
    }

    size_t edge = 0;
    for (size_t i = 0; i + 2 < m; i += 2) {
        const size_t i1 = i + 1;
        size_t i2 = i + 2;
        if (i2 >= m)
            i2 -= m;
        size_t i3 = i + 3;
        if (i3 >= m)
            i3 = 1;

        const auto& p0 = path[i];
        const auto& p1 = path[i1];
        const auto& p2 = path[i2];
        const auto& p3 = path[i3];
        const auto& pt0 = path_top[i];
        const auto& pt1 = path_top[i1];
        const auto& pt2 = path_top[i2];

        // polygon points, only to fill gaps at concave corners
        const size_t j0 = (edge * 2) % n;
        size_t j1 = j0 + 2;
        if (j1 >= n)
            j1 -= n;
        size_t j2 = j0 + 4;
        if (j2 >= n)
            j2 -= n;
        const double ptopax = polygon_top[j0], ptopay = polygon_top[j0 + 1];
        const double ptopbx = polygon_top[j1], ptopby = polygon_top[j1 + 1];
        const double ptopcx = polygon_top[j2], ptopcy = polygon_top[j2 + 1];
        const double vax = ptopbx - ptopax, vay = ptopby - ptopay;
        const double nbx = ptopcy - ptopby, nby = -(ptopcx - ptopbx);
        const bool concave = vax * nbx + vay * nby < 0.0;

        // Fake Gouraud shading: gradient between mid points of the lines
        // connecting the base with the top path.
        PatternPtr pat(cairo_pattern_create_linear((p1.x + pt1.x) * 0.5, (p1.y + pt1.y) * 0.5,
                                                   (p2.x + pt2.x) * 0.5, (p2.y + pt2.y) * 0.5));
        const Rgba& c0 = edge_colors[edge % edge_colors.size()];
        const Rgba& c1 = edge_colors[(edge + 1) % edge_colors.size()];
        cairo_pattern_add_color_stop_rgba(pat.get(), 0.0, c0.r, c0.g, c0.b, c0.a);
        cairo_pattern_add_color_stop_rgba(pat.get(), 1.0, c1.r, c1.g, c1.b, c1.a);
        cairo_set_source(cr, pat.get());

        // corners and edges with enough overlap to avoid artefacts
        cairo_move_to(cr, p0.x, p0.y);
        cairo_line_to(cr, p1.x, p1.y);
        cairo_curve_to(cr, p2.c0x, p2.c0y, p2.c1x, p2.c1y, p2.x, p2.y);
        cairo_line_to(cr, p3.x, p3.y);
        cairo_line_to(cr, pt2.x, pt2.y);
        if (concave)
            cairo_line_to(cr, ptopbx, ptopby);
        cairo_line_to(cr, pt1.x, pt1.y);
        cairo_line_to(cr, pt0.x, pt0.y);
        cairo_close_path(cr);
        cairo_fill(cr);

        ++edge;
    }
}

std::vector<Renderer::LabelIteration> Renderer::label_iterations(const Key& key, LOD lod) const
{
    std::vector<LabelIteration> it;
    const double stroke_gradient = key.stroke_gradient();
    if (lod == LOD::Full && key.get_style() != KeyStyle::Flat && stroke_gradient != 0.0) {
        const KeyContext& rc = key.layout_root().context;
        const double d = 0.4;  // fake-emboss distance
        const int max_offset = 2;
        const double alpha = key.gradient_angle();
        const int xo = std::min(py_round(rc.scale_log_to_canvas_x(d * std::cos(alpha))), max_offset);
        const int yo = std::min(py_round(rc.scale_log_to_canvas_y(d * std::sin(alpha))), max_offset);
        const double lum = stroke_gradient * 0.25;
        it.push_back({xo, yo, -lum, false});   // shadow
        it.push_back({-xo, -yo, lum, false});  // highlight
    }
    it.push_back({0, 0, 0.0, true});
    return it;
}

void Renderer::draw_label(cairo_t* cr, const Key& key, LOD lod)
{
    // Font size 0 happens for hidden keys and keys with bad size groups.
    if (key.font_size == 0 || !key.show_label)
        return;

    struct Run {
        int slot;
        std::string text;
        int font_size;
        int x, y;
        Rgba rgba;
    };
    std::vector<Run> runs;
    const Rect canvas_rect = key.canvas_label_rect();
    const Point key_size{canvas_rect.w, canvas_rect.h};

    auto measure = [&](const std::string& text, int font_size, int slot) {
        PangoLayout* l = prepared_layout(text, font_size, slot);
        int w = 0, h = 0;
        pango_layout_get_size(l, &w, &h);
        return Point{w / static_cast<double>(PANGO_SCALE), h / static_cast<double>(PANGO_SCALE)};
    };

    // secondary label
    if (show_secondary_labels_ && !key.secondary_label.empty() && utf8_length(key.secondary_label) == 1) {
        const int fs = static_cast<int>(key.font_size * 0.5);
        const Point a = key.align_secondary_label(measure(key.secondary_label, fs, 1), key_size);
        runs.push_back({1, key.secondary_label, fs, static_cast<int>(canvas_rect.x + a.x),
                        static_cast<int>(canvas_rect.y + a.y), key.secondary_label_color()});
    }

    // popup indicator
    if (key.popup_id) {
        const std::string indicator = popup_indicator();
        const Point a = key.align_popup_indicator(measure(indicator, key.font_size, 2), key_size);
        runs.push_back({2, indicator, key.font_size, static_cast<int>(canvas_rect.x + a.x),
                        static_cast<int>(canvas_rect.y + a.y), key.secondary_label_color()});
    }

    // main label
    if (!key.label.empty()) {
        const Point a = key.align_label(measure(key.label, key.font_size, 0), key_size);
        runs.push_back({0, key.label, key.font_size, static_cast<int>(canvas_rect.x + a.x),
                        static_cast<int>(canvas_rect.y + a.y), key.label_color()});
    }

    if (runs.empty())
        return;

    const Rgba fill = key.fill_color();
    for (const LabelIteration& li : label_iterations(key, lod)) {
        for (const Run& run : runs) {
            const Rgba rgba = li.lum != 0.0 ? brighten(li.lum, fill) : run.rgba;
            PangoLayout* l = prepared_layout(run.text, run.font_size, run.slot);
            cairo_move_to(cr, run.x + li.dx, run.y + li.dy);
            set_source(cr, rgba);
            pango_cairo_show_layout(cr, l);
        }
    }
    cairo_new_path(cr);
}

const KeyRenderCache::Image* Renderer::get_image(const Key& key, double width, double height)
{
    if (key.image_filenames.empty())
        return nullptr;
    ImageSlot slot = ImageSlot::Normal;
    if (key.active && key.image_filenames.contains(ImageSlot::Active))
        slot = ImageSlot::Active;
    const auto fit = key.image_filenames.find(slot);
    if (fit == key.image_filenames.end() || fit->second.empty())
        return nullptr;

    auto& images = key.render_cache.images;
    auto it = images.find(slot);
    if (it != images.end() && it->second.requested_w == static_cast<int>(width) &&
        it->second.requested_h == static_cast<int>(height))
        return it->second.surface ? &it->second : nullptr;

    KeyRenderCache::Image image;
    image.requested_w = static_cast<int>(width);
    image.requested_h = static_cast<int>(height);

    fs::path filename;
    for (const auto& dir : image_dirs_) {
        if (fs::exists(dir / fit->second)) {
            filename = dir / fit->second;
            break;
        }
    }
    if (filename.empty()) {
        OB_WARN(LOG, "image '", fit->second, "' not found");
    }
    else if (filename.extension() == ".svg") {
        const double scale = scaling_factor_ > 0 ? scaling_factor_ : 1.0;
        if (cairo_surface_t* s = render_svg(filename, width * scale, height * scale)) {
            image.w = cairo_image_surface_get_width(s) / scale;
            image.h = cairo_image_surface_get_height(s) / scale;
            image.surface = share_surface(s);
        }
    }
    else {
        GError* error = nullptr;
        const double scale = scaling_factor_ > 0 ? scaling_factor_ : 1.0;
        GdkPixbuf* pixbuf = gdk_pixbuf_new_from_file_at_size(
            filename.c_str(), std::max(1, static_cast<int>(width * scale)), std::max(1, static_cast<int>(height * scale)),
            &error);
        if (!pixbuf) {
            OB_ERROR(LOG, "loading image '", filename.string(), "' failed: ", error ? error->message : "?");
            if (error)
                g_error_free(error);
        }
        else {
            image.surface = share_surface(surface_from_pixbuf(pixbuf));
            image.w = gdk_pixbuf_get_width(pixbuf) / scale;
            image.h = gdk_pixbuf_get_height(pixbuf) / scale;
            g_object_unref(pixbuf);
        }
    }
    images[slot] = std::move(image);
    return images[slot].surface ? &images[slot] : nullptr;
}

void Renderer::draw_image(cairo_t* cr, const Key& key, LOD lod)
{
    if (key.image_filenames.empty() || !key.show_image)
        return;
    const Rect rect = key.canvas_label_rect();
    if (rect.w < 1 || rect.h < 1)
        return;
    const KeyRenderCache::Image* image = get_image(key, rect.w, rect.h);
    if (!image)
        return;

    const Point a = key.align_label({image->w, image->h}, {rect.w, rect.h});
    const std::optional<Rgba> image_rgba = key.image_color();
    const Rgba fill = key.fill_color();
    const double scale = scaling_factor_ > 0 ? scaling_factor_ : 1.0;

    for (const LabelIteration& li : label_iterations(key, lod)) {
        const Rect r = rect.offset(a.x + li.dx, a.y + li.dy);
        cairo_save(cr);
        cairo_translate(cr, r.x, r.y);
        if (scale != 1.0)
            cairo_scale(cr, 1.0 / scale, 1.0 / scale);
        if (key.image_style == ImageStyle::Desaturated) {
            // colors at 30% saturation, like Onboard's palette headers
            cairo_surface_t* src = surface_of(image->surface);
            cairo_push_group_with_content(cr, CAIRO_CONTENT_COLOR_ALPHA);
            cairo_set_source_surface(cr, src, 0, 0);
            cairo_paint(cr);
            const auto sat = hls_to_rgb(0.0, 0.5, 0.3);
            cairo_set_source_rgb(cr, sat[0], sat[1], sat[2]);
            cairo_set_operator(cr, CAIRO_OPERATOR_HSL_SATURATION);
            cairo_paint(cr);
            cairo_pop_group_to_source(cr);
            cairo_mask_surface(cr, src, 0, 0);
        }
        else if (!image_rgba || key.image_style == ImageStyle::MultiColor) {
            cairo_set_source_surface(cr, surface_of(image->surface), 0, 0);
            cairo_paint(cr);
        }
        else {
            set_source(cr, li.lum != 0.0 ? brighten(li.lum, fill) : *image_rgba);
            cairo_mask_surface(cr, surface_of(image->surface), 0, 0);
        }
        cairo_restore(cr);
    }
}

std::optional<KeyRenderCache::Surface> Renderer::create_shadow_surface(cairo_t* base, const Key& key, int steps,
                                                                       double shadow_alpha)
{
    const Rect rect = key.canvas_rect();
    if (rect.is_empty() || !theme_)
        return std::nullopt;

    const Point s = key.layout_root().context.scale_log_to_canvas({1.0, 1.0});
    const double extent = std::min(s.x, s.y);
    const double alpha = pi / 2 + key.light_direction();

    const double shadow_opacity = theme_->key_shadow_strength * shadow_alpha;
    const double shadow_scale = theme_->key_shadow_size / 20.0;
    const double shadow_radius = std::max(extent * shadow_scale, 1.0);
    const double shadow_displacement = std::max(extent * shadow_scale * 0.26, 1.0);
    const Point shadow_offset{shadow_displacement * std::cos(alpha), shadow_displacement * std::sin(alpha)};

    const bool has_halo = steps > 1 && !transparent_background_;
    const double halo_opacity = shadow_opacity * 0.11;
    const double halo_radius = std::max(extent * 8.0, 1.0);

    Rect clip = rect.offset(shadow_offset.x + 1, shadow_offset.y + 1);
    clip = has_halo ? clip.inflate(halo_radius * 1.5) : clip.inflate(shadow_radius * 1.3);
    clip = clip.to_int();
    if (clip.w <= 0 || clip.h <= 0)
        return std::nullopt;

    cairo_surface_t* surface = cairo_surface_create_similar(cairo_get_target(base), CAIRO_CONTENT_ALPHA,
                                                            static_cast<int>(clip.w), static_cast<int>(clip.h));
    {
        CairoPtr ctx(cairo_create(surface));
        cairo_t* c = ctx.get();
        cairo_translate(c, -clip.x, -clip.y);
        rectangle(c, clip);
        cairo_clip(c);

        cairo_push_group_with_content(c, CAIRO_CONTENT_ALPHA);
        build_canvas_path(c, key, rect);
        cairo_set_source_rgba(c, 0.0, 0.0, 0.0, 1.0);
        cairo_fill(c);
        PatternPtr shape(cairo_pop_group(c));

        drop_shadow(c, shape.get(), rect, shadow_radius, shadow_offset, shadow_opacity, steps);
        if (has_halo)
            drop_shadow(c, shape.get(), rect, halo_radius, shadow_offset, halo_opacity, steps);

        // cut out the key area, the key may be transparent
        cairo_set_operator(c, CAIRO_OPERATOR_CLEAR);
        cairo_set_source_rgba(c, 0.0, 0.0, 0.0, 1.0);
        build_canvas_path(c, key, rect);
        cairo_fill(c);
    }
    return KeyRenderCache::Surface{share_surface(surface), clip};
}

void Renderer::draw_keys(cairo_t* cr, LayoutItem& root, LOD lod)
{
    root.for_each_visible([&](LayoutItem& item) {
        if (const Key* key = item.as_key())
            draw_key(cr, *key, lod);
    });
}

void Renderer::draw_shadow_cached(cairo_t* cr, const Key& key)
{
    if (key.variant != KeyVariant::Normal)
        return;  // no shadows for word list keys
    auto& entry = key.render_cache.shadow;
    if (!entry) {
        if (!theme_ || theme_->key_shadow_strength == 0.0)
            return;
        entry = create_shadow_surface(cr, key, shadow_steps_, shadow_alpha_);
        if (!entry)
            return;
    }
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 1.0);
    cairo_mask_surface(cr, surface_of(entry->surface), entry->rect.x, entry->rect.y);
}

}  // namespace onboard
