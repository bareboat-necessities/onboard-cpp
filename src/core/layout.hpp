// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The layout tree: boxes, panels and keys.
// Port of Onboard/Layout.py, Onboard/KeyCommon.py and the non-drawing parts
// of Onboard/KeyGtk.py.

#pragma once

#include "color.hpp"
#include "color_scheme.hpp"
#include "geometry.hpp"
#include "theme.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace onboard {

class Key;
class LayoutRoot;

using AttrMap = std::map<std::string, std::string, std::less<>>;
using LayerId = std::optional<std::string>;

/// Modifier bits, identical to X11 core and GDK modifier masks.
namespace Mod {
inline constexpr uint32_t SHIFT = 1;
inline constexpr uint32_t CAPS = 2;
inline constexpr uint32_t CTRL = 4;
inline constexpr uint32_t ALT = 8;
inline constexpr uint32_t NUMLK = 16;
inline constexpr uint32_t MOD3 = 32;
inline constexpr uint32_t SUPER = 64;
inline constexpr uint32_t ALTGR = 128;
/// Modifiers that affect key labels.
inline constexpr uint32_t LABEL_MODIFIERS = SHIFT | CAPS | NUMLK | ALTGR;
}  // namespace Mod

/// All bit permutations of mask, ascending; port of utils.permute_mask().
std::vector<uint32_t> permute_mask(uint32_t mask);
/// Modifier name from layout files ("shift", "mod1", ...) to bit.
std::optional<uint32_t> modifier_from_name(std::string_view name);

enum class KeyType {
    Char = 1,
    Keysym,
    Keycode,
    Macro,
    Script,
    KeypressName,
    Button,
    LegacyModifier,
    Word,
    Correction,
};

enum class KeyAction {
    SingleStroke,   // press on button down, release on up
    DelayedStroke,  // press+release on button up (allows long press)
    DoubleStroke,   // press+release on down and up (CAPS, NMLK)
};
std::optional<KeyAction> key_action_from_string(std::string_view s);

enum class StickyBehavior {
    Cycle,
    DoubleClick,
    LatchOnly,
    LockOnly,
    LatchLockNoCycle,
    DoubleClickNoCycle,
    LatchNoCycle,
    LockNoCycle,
    PushButton,
};
std::optional<StickyBehavior> sticky_behavior_from_string(std::string_view s);
bool can_latch(StickyBehavior b);
bool can_lock_on_single_click(StickyBehavior b);
bool can_lock_on_double_click(StickyBehavior b);
inline bool can_lock(StickyBehavior b) { return can_lock_on_single_click(b) || can_lock_on_double_click(b); }
bool can_cycle(StickyBehavior b);

enum class LOD { Minimal = 0, Reduced = 1, Full = 2 };
enum class ImageSlot { Normal = 0, Active = 1 };
enum class ImageStyle { SingleColor, MultiColor, Desaturated };

/// Rendering variants of the key classes Onboard instantiates via 'class='.
enum class KeyVariant { Normal, Wordlist, Bar };
/// Special panel classes Onboard instantiates via 'class='.
enum class PanelClass { Normal, WordList, EmojiPalette, SymbolPalette };

// Layout constants from Onboard/Config.py
inline constexpr Point LABEL_MARGIN{1, 1};
inline constexpr double DEFAULT_LABEL_X_ALIGN = 0.5;
inline constexpr double DEFAULT_LABEL_Y_ALIGN = 0.5;
inline constexpr double UNDECORATED_FRAME_WIDTH = 6.0;
inline constexpr double POPUP_FRAME_WIDTH = 5.0;
inline constexpr double CORNER_RADIUS = 10.0;
inline constexpr double DISH_KEY_Y_OFFSET = 0.8;
inline constexpr Point DISH_KEY_BORDER{2.5, 2.5};
inline constexpr double UNPRESS_DELAY = 0.06;

// ---------------------------------------------------------------------------

class LayoutItem {
public:
    enum class Kind { Box, Panel, Key };

    explicit LayoutItem(Kind kind) : kind_(kind) {}
    virtual ~LayoutItem() = default;
    LayoutItem(const LayoutItem&) = delete;
    LayoutItem& operator=(const LayoutItem&) = delete;

    Kind kind() const { return kind_; }
    bool is_key() const { return kind_ == Kind::Key; }
    Key* as_key();
    const Key* as_key() const;

    // --- attributes -------------------------------------------------------
    std::string id;
    std::string group;           // label size group for keys
    LayerId layer_id;            // layer to show the item on, nullopt = all
    std::string filename;        // svg file with the key geometry
    bool visible = true;
    bool sensitive = true;
    double border = 0.0;         // invisible, but clickable border
    bool expand = true;          // expand into space of invisible siblings
    std::optional<bool> unlatch_layer;
    bool scannable = true;
    std::optional<int> scan_priority;
    std::optional<Rect> clip_rect;  // canvas coordinates
    KeyContext context;

    // loading helpers, cleared after loading
    std::map<std::string, AttrMap, std::less<>> templates;
    std::map<uint32_t, AttrMap> keysym_rules;
    LayoutItem* sublayout_parent = nullptr;

    // --- tree -------------------------------------------------------------
    LayoutItem* parent() const { return parent_; }
    const std::vector<std::unique_ptr<LayoutItem>>& items() const { return items_; }
    LayoutItem& append_item(std::unique_ptr<LayoutItem> item);
    void append_items(std::vector<std::unique_ptr<LayoutItem>> items);
    std::vector<std::unique_ptr<LayoutItem>> take_items();
    const std::vector<std::unique_ptr<LayoutItem>>& sublayouts() const { return sublayouts_; }
    void append_sublayout(std::unique_ptr<LayoutItem> item);
    LayoutItem* find_sublayout(std::string_view id) const;

    /// Pre-order traversal of this subtree.
    void for_each(const std::function<void(LayoutItem&)>& f);
    /// Pre-order traversal including sublayouts.
    void for_each_global(const std::function<void(LayoutItem&)>& f);
    /// Visible items only; invisible paths are cut short.
    void for_each_visible(const std::function<void(LayoutItem&)>& f);
    std::vector<Key*> keys(std::string_view group_name = {});
    std::vector<Key*> global_keys();
    /// Items of the given layer, the first layer definition on each path wins.
    std::vector<LayoutItem*> layer_items(const LayerId& layer_id, bool only_visible = true);
    std::vector<Key*> layer_keys(const LayerId& layer_id);
    std::vector<std::string> layer_ids();
    std::map<std::string, std::vector<Key*>> key_groups();
    LayoutItem* find_id(std::string_view id);
    std::vector<LayoutItem*> find_ids(const std::vector<std::string>& ids);

    // --- geometry ---------------------------------------------------------
    virtual Rect get_rect() const { return border_rect().deflate(border); }
    const Rect& border_rect() const { return context.log_rect; }
    virtual void set_border_rect(const Rect& r) { context.log_rect = r; }
    Rect canvas_rect() const { return context.log_to_canvas_rect(get_rect()); }
    const Rect& canvas_border_rect() const { return context.canvas_rect; }
    Point log_extents() const;
    double log_aspect_ratio() const;
    /// Account for stroke width and antialiasing of keys and bars.
    Point extra_render_size() const;

    void fit_inside_canvas(const Rect& canvas_border_rect);
    virtual void do_fit_inside_canvas(const Rect& canvas_border_rect);
    void update_log_rects();
    virtual void update_log_rect() {}

    std::optional<Rect> hit_rect() const;
    bool is_point_within(Point canvas_point) const;

    // --- state ------------------------------------------------------------
    void set_visible(bool v) { visible = v; }
    bool is_path_visible() const;
    bool has_visible_key();
    LayoutItem& layout_root();
    const LayoutItem& layout_root() const;
    LayerId get_layer() const;
    static LayerId layer_to_parent_id(const LayerId& layer_id);
    void set_visible_layers(const std::vector<LayerId>& layer_ids);
    std::string get_filename() const;
    std::optional<bool> can_unlatch_layer() const;

protected:
    static void collect_layer_items(LayoutItem& item, const LayerId& layer_id, bool only_visible,
                                    const LayerId& found_layer_id, std::vector<LayoutItem*>& out);

private:
    Kind kind_;
    LayoutItem* parent_ = nullptr;
    std::vector<std::unique_ptr<LayoutItem>> items_;
    std::vector<std::unique_ptr<LayoutItem>> sublayouts_;
};

/// Distributes items along a single horizontal or vertical axis.
class LayoutBox final : public LayoutItem {
public:
    LayoutBox() : LayoutItem(Kind::Box) {}

    bool horizontal = true;
    double spacing = 1.0;
    bool compact = false;  // don't extend bounding box into invisibles

    void update_log_rect() override;
    void do_fit_inside_canvas(const Rect& canvas_border_rect) override;
};

/// Group of items laid out at fixed positions relative to each other.
class LayoutPanel final : public LayoutItem {
public:
    LayoutPanel() : LayoutItem(Kind::Panel) {}

    bool compact = false;
    PanelClass panel_class = PanelClass::Normal;
    /// Keep the logical rect instead of deriving it from the children
    /// (scrolled panels, whose content extends beyond them).
    bool fixed_log_rect = false;
    /// Separator lines drawn over the panel, canvas coordinates.
    std::vector<Rect> separators;

    // DrawingItem
    std::string theme_id;
    std::string svg_id;

    void update_log_rect() override;
    void do_fit_inside_canvas(const Rect& canvas_border_rect) override;
};

/// Cached render products of a key. Surfaces are type-erased so the core
/// doesn't depend on cairo; the renderer stores cairo_surface_t* here.
struct KeyRenderCache {
    struct Surface {
        std::shared_ptr<void> surface;
        Rect rect;     // canvas rect when rendered
        Point origin;  // the key's canvas border rect position then
    };
    struct Image {
        std::shared_ptr<void> surface;  // A8/ARGB32 cairo image surface
        int requested_w = 0;
        int requested_h = 0;
        double w = 0.0;  // size in canvas units
        double h = 0.0;
    };
    std::map<std::pair<std::string, int>, Surface> key_surfaces;
    std::optional<Surface> shadow;
    std::map<ImageSlot, Image> images;
    std::map<uint32_t, Point> label_extents;  // resolution independent
};

/// A key; port of KeyCommon, RectKeyCommon and the state parts of RectKey.
class Key final : public LayoutItem {
public:
    Key() : LayoutItem(Kind::Key) {}

    using Code = std::variant<std::monostate, long long, std::string>;

    // identity
    std::string theme_id;   // e.g. "DELE.next-to-backspace"
    std::string svg_id;     // id of the geometry in the svg file
    void set_id(std::string_view full_id, std::string_view theme_id_override = {},
                std::string_view svg_id_override = {});
    std::string similar_theme_id(std::string_view prefix) const;

    // behavior
    std::optional<std::string> popup_id;
    std::optional<KeyAction> action;
    std::optional<KeyType> type;
    Code code;
    bool sticky = false;
    std::optional<StickyBehavior> sticky_behavior;
    uint32_t modifier = 0;
    std::optional<std::string> target_layer_id;
    std::optional<std::string> tooltip;
    bool label_popup = true;

    // state
    bool prelight = false;
    bool pressed = false;
    bool hover = false;
    bool active = false;
    bool locked = false;
    bool scanned = false;
    bool activated = false;  // key strokes already sent
    bool synth_pressed = false;  // press sent to the backend, release pending

    // labels
    std::map<uint32_t, std::string> labels;  // modifier mask -> label
    std::string label;
    std::string secondary_label;
    uint32_t mod_mask = 0;
    int font_size = 1;          // Pango units
    bool ignore_group = false;  // take out of the size group
    bool fixed_font = false;    // font_size set by its creator (word suggestions)
    std::map<ImageSlot, std::string> image_filenames;
    ImageStyle image_style = ImageStyle::SingleColor;
    double label_x_align = DEFAULT_LABEL_X_ALIGN;
    double label_y_align = DEFAULT_LABEL_Y_ALIGN;
    Point label_margin = LABEL_MARGIN;

    // appearance
    KeyVariant variant = KeyVariant::Normal;
    std::optional<KeyGeometry> geometry;
    std::optional<double> chamfer_size;
    std::optional<KeyStyle> style;
    bool show_face = true;
    bool show_border = true;
    bool show_label = true;
    bool show_image = true;
    bool show_active = true;

    const Theme* theme = nullptr;               // not owned
    const ColorScheme* color_scheme = nullptr;  // not owned

    // --- labels -----------------------------------------------------------
    void configure_label(uint32_t mod_mask);
    void set_labels(std::map<uint32_t, std::string> l);

    // --- classification ---------------------------------------------------
    bool is_layer_button() const;
    std::optional<int> layer_index() const;
    bool is_prediction_key() const { return id.starts_with("prediction"); }
    bool is_correction_key() const { return id.starts_with("correction") || id == "expand-corrections"; }
    bool is_word_suggestion() const { return is_prediction_key() || is_correction_key(); }
    bool is_modifier() const { return modifier != 0; }
    bool is_click_type_key() const;
    bool is_button() const { return type == KeyType::Button; }
    bool is_pressed_only() const { return pressed && !(active || locked || scanned); }
    bool is_active_only() const { return active && !(pressed || locked || scanned); }
    bool is_text_changing() const;
    /// Types sent as key press/release pairs through the synthesis backend.
    bool is_keystroke() const
    {
        return type && (*type == KeyType::Keycode || *type == KeyType::Keysym || *type == KeyType::KeypressName ||
                        *type == KeyType::Char);
    }
    bool is_return() const { return id == "RTRN" || id == "KPEN"; }
    bool is_separator() const { return id == "SPCE" || id == "TAB"; }
    std::optional<std::string> target_layer_parent_id() const;
    LayoutItem* popup_layout() const;
    bool can_show_label_popup() const;
    bool can_draw_cached() const { return true; }

    // --- appearance helpers -----------------------------------------------
    const Theme& get_theme() const;
    KeyStyle get_style() const;
    double stroke_width() const;     // 0..1+
    double stroke_gradient() const;  // 0..1
    double light_direction() const;  // radians
    double gradient_angle() const;

    // --- colors -----------------------------------------------------------
    KeyState get_state() const;
    ColorQuery color_query() const;
    Rgba get_color(std::string_view element) const;
    Rgba fill_color() const { return get_color("fill"); }
    Rgba stroke_color() const { return get_color("stroke"); }
    Rgba label_color() const { return get_color("label"); }
    Rgba secondary_label_color() const { return get_color("secondary-label"); }
    std::optional<Rgba> image_color() const;
    void invalidate_colors() const { color_cache_.clear(); }

    // --- geometry ---------------------------------------------------------
    Rect fullsize_rect() const { return LayoutItem::get_rect(); }
    Rect canvas_fullsize_rect() const { return context.log_to_canvas_rect(fullsize_rect()); }
    Rect unpressed_rect() const;
    Rect get_rect() const override;
    Rect sized_rect(std::optional<bool> horizontal = std::nullopt) const;
    Rect apply_key_size(const Rect& rect, std::optional<bool> horizontal = std::nullopt) const;
    std::array<double, 4> pressed_deltas() const;
    Rect label_rect(std::optional<Rect> rect = std::nullopt) const;
    Rect canvas_label_rect() const { return context.log_to_canvas_rect(label_rect()); }
    KeyPath border_path() const;
    KeyPath path() const;
    KeyPath canvas_border_path() const { return context.log_to_canvas_path(border_path()); }
    KeyPath canvas_path() const { return context.log_to_canvas_path(path()); }
    double get_chamfer_size() const;
    std::array<double, 4> key_offset_size(const KeyGeometry* geom = nullptr) const;
    Point align_label(Point label_size, Point key_size, bool ltr = true) const;
    Point align_secondary_label(Point label_size, Point key_size, bool ltr = true) const;
    Point align_popup_indicator(Point label_size, Point key_size, bool ltr = true) const;
    void set_border_rect(const Rect& r) override;

    // render caches, filled by the renderer
    mutable KeyRenderCache render_cache;
    void invalidate_key() const;    // key surfaces + colors
    void invalidate_shadow() const { render_cache.shadow.reset(); }
    void invalidate_image() const { render_cache.images.clear(); }
    void invalidate_label_extents() const { render_cache.label_extents.clear(); }

private:
    mutable std::map<std::string, Rgba, std::less<>> color_cache_;
};

/// Owns the layout tree and caches expensive queries (hit testing).
class LayoutRoot {
public:
    explicit LayoutRoot(std::unique_ptr<LayoutItem> root);

    LayoutItem& item() { return *root_; }
    const LayoutItem& item() const { return *root_; }
    LayoutItem* operator->() { return root_.get(); }

    void invalidate_caches();
    void invalidate_geometry_caches() { hit_rects_.clear(); }
    void fit_inside_canvas(const Rect& r);
    void do_fit_inside_canvas(const Rect& r);
    void set_visible_layers(const std::vector<LayerId>& layer_ids);
    void set_item_visible(LayoutItem& item, bool visible);

    const std::vector<std::string>& layer_ids();
    std::vector<std::string> layer_ids(const std::string& parent_layer_id);

    Key* key_at(Point canvas_point, const std::vector<LayerId>& active_layer_ids);

    bool font_sizes_valid() const { return font_sizes_valid_; }
    void set_font_sizes_valid(bool v) { font_sizes_valid_ = v; }
    void invalidate_font_sizes() { font_sizes_valid_ = false; }

private:
    void init_chamfer_sizes();

    struct HitRect {
        double x0, y0, x1, y1;
        Key* key;
    };
    std::unique_ptr<LayoutItem> root_;
    std::optional<std::vector<std::string>> layer_ids_;
    std::map<std::vector<LayerId>, std::vector<HitRect>> hit_rects_;
    bool font_sizes_valid_ = false;
};

}  // namespace onboard
