// Copyright © 2016-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Emoji and symbol palettes, port of Onboard's CharacterPalette.py and
// ScrolledLayoutPanel: a row of category header keys and a horizontally
// scrolled grid of character keys. Grid keys exist only for the visible
// part and are recycled while scrolling, which keeps memory flat even for
// the ~1400 emoji.

#pragma once

#include "geometry.hpp"
#include "layout.hpp"
#include "timer.hpp"
#include "unicode_data.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace onboard {

class Keyboard;

class CharacterPalette {
public:
    /// panel: an EmojiPalettePanel/SymbolPalettePanel of the current layout.
    CharacterPalette(Keyboard& keyboard, LayoutPanel& panel, std::filesystem::path emoji_image_dir);
    ~CharacterPalette();
    CharacterPalette(const CharacterPalette&) = delete;
    CharacterPalette& operator=(const CharacterPalette&) = delete;

    /// Create header keys and the grid from the panel's template keys.
    bool build();

    LayoutPanel& panel() { return panel_; }
    bool owns_header_key(const Key* key) const;

    /// Canvas point inside the scrolled grid (and the grid is shown)?
    bool grid_contains(Point canvas) const;
    bool is_background_at(Point canvas) const;

    void scroll_to_category(int index);

    /// The layout was fit into a new canvas: reposition the grid keys.
    void on_layout_fitted();

    // --- drag scrolling (canvas coordinates) ----------------------------------
    void drag_begin(Point canvas);
    void drag_update(Point canvas);
    void drag_end();
    void drag_cancel();
    bool is_drag_active() const { return drag_active_; }
    /// A drag began and might still turn into scrolling.
    bool is_drag_pending() const { return drag_begin_point_.has_value() && !drag_active_; }

private:
    void set_active_category(int index);
    void set_offset(double offset);
    void update_contents();
    Key* make_key(std::size_t index);
    void start_animation();
    bool step_animation();
    double scale_canvas_to_log(double d) const;

    Keyboard& keyboard_;
    LayoutPanel& panel_;
    std::filesystem::path emoji_dir_;
    std::string content_type_;
    SymbolData data_;
    bool has_emoji_ = false;

    LayoutPanel* grid_ = nullptr;  // child of panel_
    std::vector<Key*> header_keys_;
    const Key* key_template_ = nullptr;
    std::string grid_group_;

    // flow layout of all characters, logical coordinates
    std::vector<std::string_view> labels_;
    std::vector<Rect> rects_;
    std::vector<Rect> category_rects_;
    std::vector<Rect> separators_;
    Rect scroll_rect_;
    std::map<std::size_t, Key*> visible_;  // index -> key in grid_

    int active_category_ = -1;
    double offset_ = 0.0;  // logical, <= 0 (content scrolled left)

    // kinetic scrolling (port of ScrolledLayoutPanel, x axis only)
    std::optional<Point> drag_begin_point_;
    double drag_begin_offset_ = 0.0;
    double drag_begin_time_ = 0.0;
    bool drag_active_ = false;
    std::optional<double> target_offset_;  // canvas units
    double velocity_ = 0.0;
    double dampening_ = 0.0;
    double last_step_time_ = -1.0;
    Timer step_timer_;
};

}  // namespace onboard
