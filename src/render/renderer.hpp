// Copyright © 2007-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Cairo/Pango renderer for layouts and keys.
// Port of the drawing parts of Onboard/KeyGtk.py and Onboard/LayoutView.py.

#pragma once

#include "core/layout.hpp"
#include "drawing.hpp"

#include <cairo.h>
#include <pango/pango.h>

#include <filesystem>
#include <string>
#include <vector>

namespace onboard {

/// Window and view properties that influence drawing.
struct ViewStyle {
    bool supports_alpha = false;
    bool has_window_decoration = false;
    bool transparent_background = false;
    double background_opacity = 0.9;  // 1 - background_transparency / 100
    bool can_draw_frame = true;       // false when docked and expanded
    double frame_width = UNDECORATED_FRAME_WIDTH;
    bool show_secondary_labels = false;
    double scaling_factor = 1.0;  // window scaling factor (HiDPI)
};

class Renderer {
public:
    /// The renderer keeps a reference to the Pango context.
    explicit Renderer(PangoContext* context);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void set_image_dirs(std::vector<std::filesystem::path> dirs) { image_dirs_ = std::move(dirs); }
    void set_theme(const Theme* theme);
    void set_color_scheme(const ColorScheme* scheme) { color_scheme_ = scheme; }
    void set_scaling_factor(double f) { scaling_factor_ = f; }
    void set_show_secondary_labels(bool v) { show_secondary_labels_ = v; }
    PangoContext* pango_context() const { return context_; }

    // --- labels -------------------------------------------------------------
    /// Configure labels for mod_mask and compute the font size of each size
    /// group. Returns keys whose appearance changed.
    std::vector<Key*> update_labels(LayoutRoot& layout, uint32_t mod_mask, LOD lod = LOD::Full);
    std::vector<Key*> update_labels(LayoutItem& root, uint32_t mod_mask, LOD lod = LOD::Full);
    int best_font_size(const Key& key, uint32_t mod_mask);
    /// Size of text in canvas units per font size unit.
    Point text_base_extents(const std::string& text);

    // --- whole layout ---------------------------------------------------------
    /// Draw background, layer backgrounds, shadows and all visible keys.
    /// Returns true if a transparent (decorated) background was drawn.
    bool draw_layout(cairo_t* cr, LayoutRoot& layout, const ViewStyle& style, const Rect& allocation, LOD lod,
                     bool draw_cached);
    Rgba layer_fill_rgba(int layer_index) const;
    Rgba background_rgba(const ViewStyle& style) const;
    Rect keyboard_frame_rect(LayoutRoot* layout, const ViewStyle& style, const Rect& allocation) const;
    void select_shadow_quality(cairo_t* cr, LayoutRoot& layout);
    void invalidate_shadow_quality() { shadow_quality_valid_ = false; }

    // --- single keys ----------------------------------------------------------
    void draw_key(cairo_t* cr, const Key& key, LOD lod = LOD::Full);
    void draw_key_cached(cairo_t* cr, const Key& key);
    void draw_shadow_cached(cairo_t* cr, const Key& key);
    /// Draw all visible keys of a (sub-)tree, e.g. for popups.
    void draw_keys(cairo_t* cr, LayoutItem& root, LOD lod = LOD::Full);
    /// Pango layout for free-form text, e.g. the touch feedback popup.
    PangoLayout* text_layout(const std::string& text, int font_size) { return prepared_layout(text, font_size, 2); }

private:
    PangoLayout* prepared_layout(const std::string& text, int font_size, int slot);
    Point label_base_extents(const Key& key, uint32_t mod_mask);
    Point calc_label_base_extents(const std::string& label);
    const std::string& popup_indicator();

    void draw_layer_key_background(cairo_t* cr, LayoutRoot& layout, double alpha, LayoutItem* item,
                                   const LayerId& layer_id, LOD lod, const Rect& damage);
    void draw_dish_key_background(cairo_t* cr, LayoutRoot& layout, double alpha, LayoutItem* item,
                                  const LayerId& layer_id);
    void draw_shadows(cairo_t* cr, LayoutRoot& layout, const LayerId& layer_id, LOD lod, const Rect& damage);
    void draw_separators(cairo_t* cr, const std::vector<Rect>& rects, const Rect& damage);
    void draw_tree(cairo_t* cr, LayoutRoot& layout, LayoutItem& item, const Rect& damage, LOD lod, bool cached);
    bool draw_background(cairo_t* cr, LayoutRoot& layout, const ViewStyle& style, const Rect& allocation,
                         LOD lod);

    void draw_geometry(cairo_t* cr, const Key& key, LOD lod);
    void draw_flat_key(cairo_t* cr, const Key& key, const Rgba& fill, double line_width);
    void draw_gradient_key(cairo_t* cr, const Key& key, const Rgba& fill, double line_width, LOD lod);
    void draw_dish_key(cairo_t* cr, const Key& key, const Rgba& fill, double line_width, LOD lod);
    void draw_dish_key_border(cairo_t* cr, const RoundedPath& path, const RoundedPath& path_top,
                              const std::vector<double>& polygon, const std::vector<double>& polygon_top,
                              const Rgba& base_rgba, double stroke_gradient, double lightx, double lighty);
    void draw_label(cairo_t* cr, const Key& key, LOD lod);
    void draw_image(cairo_t* cr, const Key& key, LOD lod);
    const KeyRenderCache::Image* get_image(const Key& key, double width, double height);
    void build_canvas_path(cairo_t* cr, const Key& key, std::optional<Rect> rect = std::nullopt);
    std::optional<KeyRenderCache::Surface> create_key_surface(cairo_t* base, const Key& key);
    std::optional<KeyRenderCache::Surface> create_shadow_surface(cairo_t* base, const Key& key, int steps,
                                                                 double alpha);

    struct LabelIteration {
        int dx, dy;
        double lum;
        bool last;
    };
    std::vector<LabelIteration> label_iterations(const Key& key, LOD lod) const;

    PangoContext* context_;
    PangoLayout* layouts_[3] = {nullptr, nullptr, nullptr};
    PangoFontDescription* font_desc_ = nullptr;
    std::string font_name_;
    std::string popup_indicator_;
    const Theme* theme_ = nullptr;
    const ColorScheme* color_scheme_ = nullptr;
    std::vector<std::filesystem::path> image_dirs_;
    double scaling_factor_ = 1.0;
    bool show_secondary_labels_ = false;
    bool transparent_background_ = false;

    // shadow quality presets (steps, alpha)
    static constexpr std::pair<int, double> shadow_presets_[2] = {{1, 0.015}, {4, 0.005}};
    int shadow_steps_ = 4;
    double shadow_alpha_ = 0.005;
    bool shadow_quality_valid_ = false;
};

}  // namespace onboard
