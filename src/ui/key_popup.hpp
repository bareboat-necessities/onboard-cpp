// Copyright © 2013-2016 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Long press popups (alternative characters, popup sublayouts) and the
// touch feedback label popup. Port of Onboard/KeyboardPopups.py.

#pragma once

#include "core/keyboard.hpp"
#include "core/timer.hpp"

#include <gtk/gtk.h>

#include <memory>
#include <string>
#include <vector>

namespace onboard {

class Application;
class KeyboardWindow;

class KeyPopup final : public KeyboardView {
public:
    static std::unique_ptr<KeyPopup> create_for_sublayout(Application& app, KeyboardWindow& parent, Key& source,
                                                          LayoutItem& sublayout);
    static std::unique_ptr<KeyPopup> create_for_alternatives(Application& app, KeyboardWindow& parent, Key& source,
                                                             const std::vector<std::string>& alternatives);
    ~KeyPopup() override;

    void show_at(const GdkRectangle& key_root_rect);
    /// Has the pointer been dragged into the popup?
    bool got_motion() const { return drag_selected_; }
    void redirect_sequence_update(Point root);
    void redirect_sequence_end(Point root);

    // KeyboardView
    void redraw(const std::vector<Key*>& keys, bool invalidate = true) override;
    void redraw_all() override;
    void redraw_labels(bool invalidate) override;
    bool has_input_sequences() const override { return pressed_; }
    void show_settings() override;
    void quit() override;

private:
    KeyPopup(Application& app, KeyboardWindow& parent);
    void create_window(int width, int height);
    Key* key_at(Point canvas) const;
    void press(Point canvas, bool touch);
    void drag(Point canvas);
    void release(Point canvas);
    void close_later(double delay);

    static gboolean on_draw(GtkWidget*, cairo_t* cr, gpointer self);
    static gboolean on_button(GtkWidget*, GdkEventButton* ev, gpointer self);
    static gboolean on_motion(GtkWidget*, GdkEventMotion* ev, gpointer self);
    static gboolean on_touch(GtkWidget*, GdkEventTouch* ev, gpointer self);

    Application& app_;
    KeyboardWindow& parent_;
    Keyboard& keyboard_;
    std::unique_ptr<LayoutItem> owned_root_;
    LayoutItem* root_ = nullptr;
    double frame_width_ = 0.0;
    GtkWidget* window_ = nullptr;
    int x_ = 0, y_ = 0, width_ = 0, height_ = 0;
    Key* active_key_ = nullptr;
    bool pressed_ = false;
    bool touch_ = false;
    bool drag_selected_ = false;
    bool supports_alpha_ = false;
};

/// Enlarged label of the pressed key, shown above the finger.
class TouchFeedbackPopup {
public:
    explicit TouchFeedbackPopup(Application& app);
    ~TouchFeedbackPopup();

    void show(Key& key, const GdkRectangle& key_root_rect);
    void hide(Key* key);

private:
    static gboolean on_draw(GtkWidget*, cairo_t* cr, gpointer self);

    Application& app_;
    GtkWidget* window_ = nullptr;
    Key* key_ = nullptr;
    std::string label_;
    Rgba fill_, label_color_, border_;
    bool supports_alpha_ = false;
};

}  // namespace onboard
