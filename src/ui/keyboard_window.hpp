// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The keyboard window: drawing, touch and pointer input, moving, resizing
// and docking. Port of Onboard/KbdWindow.py, Onboard/KeyboardWidget.py and
// the relevant parts of Onboard/TouchInput.py and Onboard/WindowUtils.py.

#pragma once

#include "core/keyboard.hpp"
#include "core/timer.hpp"
#include "render/renderer.hpp"

#include <gtk/gtk.h>

#include <map>
#include <memory>
#include <optional>

namespace onboard {

class Application;
class KeyPopup;
class CharacterPalette;
class TouchFeedbackPopup;

/// Window frame handles for resizing (and moving).
enum class Handle { Nothing, North, South, West, East, NorthWest, NorthEast, SouthWest, SouthEast, Move };

class KeyboardWindow final : public KeyboardView {
public:
    explicit KeyboardWindow(Application& app);
    ~KeyboardWindow() override;

    GtkWidget* widget() const { return window_; }

    // --- KeyboardView ---------------------------------------------------------
    void redraw(const std::vector<Key*>& keys, bool invalidate = true) override;
    void redraw_all() override;
    void redraw_item(LayoutItem& item) override;
    void forget_keys(const std::vector<Key*>& keys) override;
    void redraw_labels(bool invalidate) override;
    std::optional<bool> is_visible() const override;
    void set_visible(bool visible) override;
    void update_layout() override;
    void apply_ui_updates(unsigned mask) override;
    void on_layout_loaded() override;
    bool has_input_sequences() const override { return !sequences_.empty(); }
    void start_move_window() override;
    void stop_move_window() override;
    void show_popup_layout(Key& key, LayoutItem& layout) override;
    void show_popup_alternative_chars(Key& key, const std::vector<std::string>& chars) override;
    void show_touch_feedback(Key& key) override;
    void hide_touch_feedback(Key* key) override;
    void show_settings() override;
    void show_language_menu(Key& key, const std::vector<std::string>& languages,
                            const std::vector<std::string>& recent, const std::string& active,
                            std::function<void(const std::string&)> on_select,
                            std::function<void()> on_closed) override;
    void show_touch_handles(bool show) override;
    void edit_snippet(int snippet_id) override;
    void quit() override;

    /// Re-apply window type, decoration, docking and transparency settings.
    void apply_window_settings();
    void invalidate_for_resize();
    void move_docked(int y);
    std::vector<Handle> touch_handle_ids() const;
    Rect touch_handle_rect(Handle h) const;
    std::optional<Handle> touch_handle_at(Point p) const;
    void draw_touch_handles(cairo_t* cr) const;
    void end_docked_move();
    void close_key_popup();
    /// Close the popup from within its own event handlers.
    void close_key_popup_later(double delay);
    /// Canvas rect of a key in root window coordinates.
    GdkPoint window_origin() const;
    /// The window's rectangle in root coordinates while it's shown.
    std::optional<GdkRectangle> visible_root_rect() const;
    Point to_root(double x, double y, double x_root, double y_root) const;
    GdkRectangle key_root_rect(const Key& key) const;
    bool supports_alpha() const { return supports_alpha_; }
    ViewStyle view_style() const;

private:
    struct Sequence {
        GdkEventSequence* id = nullptr;  // nullptr for the pointer
        bool is_touch = false;
        int button = 1;
        Point point;
        Point root;
        guint32 time = 0;
        Key* active_key = nullptr;
        Key* initial_active_key = nullptr;
        bool cancel_key_action = false;
        EventType event_type = EventType::Click;
        Timer long_press_timer;
        CharacterPalette* palette = nullptr;  // scrolling a palette (maybe)
        Timer palette_timer;                  // deferred key press in a palette
        bool scanner_switch = false;          // a switch press for the scanner
    };
    static constexpr double PALETTE_PRESS_DELAY = 0.35;  // s, like Onboard
    static constexpr double DWELL_ACTIVATION_DELAY = 4.0;  // s, Onboard's DwellProgress

    void begin_key_press(Sequence& seq, Key* key);

    // GTK signal handlers
    static gboolean on_draw(GtkWidget*, cairo_t* cr, gpointer self);
    static void on_size_allocate(GtkWidget*, GdkRectangle*, gpointer self);
    static gboolean on_configure(GtkWidget*, GdkEventConfigure* ev, gpointer self);
    static gboolean on_window_state(GtkWidget*, GdkEventWindowState* ev, gpointer self);
    static gboolean on_button_press(GtkWidget*, GdkEventButton* ev, gpointer self);
    static gboolean on_button_release(GtkWidget*, GdkEventButton* ev, gpointer self);
    static gboolean on_motion(GtkWidget*, GdkEventMotion* ev, gpointer self);
    static gboolean on_touch(GtkWidget*, GdkEventTouch* ev, gpointer self);
    static gboolean on_leave(GtkWidget*, GdkEventCrossing* ev, gpointer self);
    static gboolean on_enter(GtkWidget*, GdkEventCrossing* ev, gpointer self);
    double current_opacity() const;
    void set_inactive(bool inactive);
    void start_inactive_timer();
    static void on_realize(GtkWidget*, gpointer self);
    static void on_screen_changed(GtkWidget*, GdkScreen*, gpointer self);
    static gboolean on_delete(GtkWidget*, GdkEvent*, gpointer self);
    static void on_monitors_changed(GdkScreen*, gpointer self);

    void sequence_begin(GdkEventSequence* id, bool touch, int button, Point p, Point root, guint32 time);
    void sequence_update(GdkEventSequence* id, Point p, Point root, bool buttons_down);
    void sequence_end(GdkEventSequence* id, Point p, Point root, guint32 time, bool cancel = false);
    bool overcome_initial_key_resistance(const Sequence& s) const;
    void update_hover(Key* key);

    Key* key_at(Point p) const;
    Handle hit_test_frame(Point p) const;
    void begin_drag(Handle handle, Point root);
    void update_drag(Point root);
    void end_drag();
    void set_cursor_for(Handle handle);

    // geometry
    GdkRectangle monitor_geometry(bool workarea = false) const;
    bool is_portrait() const;
    WindowGeometry& current_geometry();
    GdkRectangle home_rect(bool compact_default = false) const;
    GdkRectangle dock_rect() const;
    void move_resize(const GdkRectangle& r);
    void apply_position();
    void restore_normal_window_state(GdkWindowState state);
    void update_struts();
    void save_geometry();
    void update_layout_rect();
    bool can_move() const;
    double frame_width() const;

    Application& app_;
    Keyboard& keyboard_;
    Renderer& renderer_;
    GtkWidget* window_ = nullptr;
    bool supports_alpha_ = false;
    bool visible_ = false;
    bool layer_shell_ = false;
    bool starting_up_ = true;
    bool dump_keys_pending_ = true;  // ONBOARD_CPP_DUMP_KEYS test hook
    Rect canvas_rect_;
    std::map<GdkEventSequence*, std::unique_ptr<Sequence>> sequences_;
    Sequence* current_sequence_ = nullptr;
    bool touch_active_ = false;  // touch events seen: ignore emulated pointer events
    Key* last_click_key_ = nullptr;
    guint32 last_click_time_ = 0;
    Key* hover_key_ = nullptr;
    // dwelling: resting the pointer on a key activates it
    Key* dwell_key_ = nullptr;
    Key* last_dwelled_key_ = nullptr;
    double dwell_start_ = 0.0;
    double dwell_delay_ = 0.0;
    Timer dwell_timer_;
    void update_dwell(Key* key);
    void stop_dwell();
    void draw_dwell_progress(cairo_t* cr);
    bool inactive_ = false;  // inactive transparency applies
    gint64 last_move_resize_time_ = 0;
    bool touch_handles_active_ = false;
    std::optional<Handle> touch_handle_pressed_;
    std::optional<Handle> touch_handle_prelight_;
    Timer touch_handles_timer_;
    int docked_drag_y_ = 0;  // dragging a docked keyboard (move key)
    Timer inactive_timer_;

    // move/resize
    Handle drag_handle_ = Handle::Nothing;
    Point drag_start_root_;
    GdkRectangle drag_start_rect_{};
    GdkRectangle current_rect_{};
    bool restoring_screen_filling_geometry_ = false;
    Timer save_geometry_timer_;
    std::optional<std::array<long, 12>> current_struts_;

    std::unique_ptr<KeyPopup> key_popup_;
    Timer popup_close_timer_;
    std::unique_ptr<TouchFeedbackPopup> touch_feedback_;
};

}  // namespace onboard
