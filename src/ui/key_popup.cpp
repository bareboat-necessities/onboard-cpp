// Copyright © 2013-2016 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "key_popup.hpp"

#include "application.hpp"
#include "keyboard_window.hpp"
#include "render/drawing.hpp"
#include "window_utils.hpp"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>

namespace onboard {

namespace {

constexpr int MAX_KEY_COLUMNS = 8;

double calc_frame_width(const KeyContext& ctx)
{
    const Point b = ctx.scale_log_to_canvas({1, 1});
    return POPUP_FRAME_WIDTH + std::min(b.x, b.y);
}

/// Split n items into rows with the best packing, port of _layout_sequence().
int best_column_count(int n)
{
    const int max_columns = MAX_KEY_COLUMNS;
    const int min_columns = max_columns / 2;
    int max_mod = 0;
    int ncolumns = max_columns;
    for (int i = max_columns; i > min_columns; --i) {
        const int m = n % i;
        if (m == 0) {
            ncolumns = i;
            break;
        }
        if (max_mod < m) {
            max_mod = m;
            ncolumns = i;
        }
    }
    return std::max(1, std::min(n, ncolumns));
}

}  // namespace

// ===========================================================================
// KeyPopup
// ===========================================================================

KeyPopup::KeyPopup(Application& app, KeyboardWindow& parent)
    : app_(app), parent_(parent), keyboard_(app.keyboard())
{
}

KeyPopup::~KeyPopup()
{
    keyboard_.deregister_view(this);
    // Keys of the alternatives popup die with it; the keyboard may still
    // refer to them (unpress timers, pressed key lists).
    if (owned_root_) {
        keyboard_.forget_keys(owned_root_->keys());
        if (active_key_ && active_key_->pressed)
            active_key_ = nullptr;
    }
    if (active_key_ && active_key_->pressed) {
        active_key_->pressed = false;
        active_key_->invalidate_key();
    }
    if (window_) {
        g_signal_handlers_disconnect_by_data(window_, this);
        gtk_widget_destroy(window_);
    }
}

std::unique_ptr<KeyPopup> KeyPopup::create_for_sublayout(Application& app, KeyboardWindow& parent, Key& source,
                                                         LayoutItem& sublayout)
{
    std::unique_ptr<KeyPopup> popup(new KeyPopup(app, parent));
    const KeyContext& ctx = source.context;
    popup->frame_width_ = calc_frame_width(ctx);
    popup->root_ = &sublayout;

    sublayout.update_log_rects();
    const Rect log = sublayout.border_rect();
    if (log.is_empty())
        return nullptr;
    const double fw = popup->frame_width_;
    const Rect canvas{fw, fw, log.w * ctx.scale_log_to_canvas_x(1.0), log.h * ctx.scale_log_to_canvas_y(1.0)};
    sublayout.fit_inside_canvas(canvas);

    popup->create_window(static_cast<int>(std::ceil(canvas.w + 2 * fw)), static_cast<int>(std::ceil(canvas.h + 2 * fw)));
    return popup;
}

std::unique_ptr<KeyPopup> KeyPopup::create_for_alternatives(Application& app, KeyboardWindow& parent, Key& source,
                                                            const std::vector<std::string>& alternatives)
{
    if (alternatives.empty())
        return nullptr;
    std::unique_ptr<KeyPopup> popup(new KeyPopup(app, parent));
    const KeyContext& ctx = source.context;
    const double fw = calc_frame_width(ctx);
    popup->frame_width_ = fw;

    const int n = static_cast<int>(alternatives.size());
    const int ncolumns = best_column_count(n);
    const int nrows = (n + ncolumns - 1) / ncolumns;
    const Point spacing{1, 1};

    const Rect src = source.canvas_border_rect();
    const Rect layout_canvas_rect{fw, fw, src.w * ncolumns + spacing.x * (ncolumns - 1),
                                  src.h * nrows + spacing.y * (nrows - 1)};

    // subdivide into logical rectangles for the keys
    const Rect lr = ctx.canvas_to_log_rect(layout_canvas_rect);
    const double ws = (lr.w - (ncolumns - 1) * spacing.x) / ncolumns;
    const double hs = (lr.h - (nrows - 1) * spacing.y) / nrows;

    auto panel = std::make_unique<LayoutPanel>();
    panel->border = 0;
    for (int slot = 0; slot < nrows * ncolumns; ++slot) {
        const int row = slot / ncolumns, col = slot % ncolumns;
        auto key = std::make_unique<Key>();
        const Rect kr{lr.x + col * (ws + spacing.x), lr.y + row * (hs + spacing.y), ws, hs};
        key->context.log_rect = kr;
        key->context.initial_log_rect = kr;
        key->group = "alternatives";
        key->theme = source.theme;
        key->color_scheme = source.color_scheme;
        if (slot < n) {
            const std::string& label = alternatives[static_cast<size_t>(slot)];
            key->set_id("_alternative" + std::to_string(slot));
            key->type = KeyType::Char;
            key->code = label;
            key->action = KeyAction::DelayedStroke;
            key->label_popup = false;
            key->set_labels({{0u, label}});
        }
        else {  // fill empty slots with dummy buttons
            key->set_id("_dummy_");
            key->sensitive = false;
        }
        panel->append_item(std::move(key));
    }
    panel->fit_inside_canvas(layout_canvas_rect);
    popup->owned_root_ = std::move(panel);
    popup->root_ = popup->owned_root_.get();

    popup->create_window(static_cast<int>(std::ceil(layout_canvas_rect.w + 2 * fw)),
                         static_cast<int>(std::ceil(layout_canvas_rect.h + 2 * fw)));
    return popup;
}

void KeyPopup::create_window(int width, int height)
{
    width_ = width;
    height_ = height;
    window_ = gtk_window_new(app_.use_layer_shell() ? GTK_WINDOW_TOPLEVEL : GTK_WINDOW_POPUP);
    gtk_window_set_transient_for(GTK_WINDOW(window_), GTK_WINDOW(parent_.widget()));
    gtk_widget_set_app_paintable(window_, TRUE);
    supports_alpha_ = set_rgba_visual(window_);
    init_popup_window(window_, app_.use_layer_shell());
    gtk_widget_add_events(window_, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                       GDK_TOUCH_MASK);
    g_signal_connect(window_, "draw", G_CALLBACK(on_draw), this);
    g_signal_connect(window_, "button-press-event", G_CALLBACK(on_button), this);
    g_signal_connect(window_, "button-release-event", G_CALLBACK(on_button), this);
    g_signal_connect(window_, "motion-notify-event", G_CALLBACK(on_motion), this);
    g_signal_connect(window_, "touch-event", G_CALLBACK(on_touch), this);

    keyboard_.register_view(this);
    app_.renderer().update_labels(*root_, keyboard_.mod_mask());
}

void KeyPopup::show_at(const GdkRectangle& key_root_rect)
{
    // centered above the key, kept inside the monitor
    GdkRectangle r{key_root_rect.x + key_root_rect.width / 2 - width_ / 2, key_root_rect.y - height_, width_,
                   height_};
    r = limit_to_monitor(parent_.widget(), r);
    x_ = r.x;
    y_ = r.y;
    place_popup_window(window_, r.x, r.y, r.width, r.height, app_.use_layer_shell());
    gtk_widget_show(window_);
}

Key* KeyPopup::key_at(Point p) const
{
    Key* hit = nullptr;
    root_->for_each_visible([&](LayoutItem& item) {
        Key* k = item.as_key();
        if (!k || !k->sensitive)
            return;
        const Rect r = k->canvas_border_rect();
        if (r.contains(p))
            hit = k;
    });
    return hit;
}

void KeyPopup::redraw(const std::vector<Key*>& keys, bool invalidate)
{
    (void)keys;
    (void)invalidate;
    if (window_)
        gtk_widget_queue_draw(window_);
}

void KeyPopup::redraw_all()
{
    if (window_)
        gtk_widget_queue_draw(window_);
}

void KeyPopup::redraw_labels(bool)
{
    app_.renderer().update_labels(*root_, keyboard_.mod_mask());
    redraw_all();
}

void KeyPopup::show_settings() { parent_.show_settings(); }

void KeyPopup::quit() { parent_.quit(); }

void KeyPopup::close_later(double delay) { parent_.close_key_popup_later(delay); }

void KeyPopup::press(Point p, bool touch)
{
    touch_ = touch;
    pressed_ = true;
    active_key_ = key_at(p);
    if (active_key_)
        keyboard_.key_down(active_key_, this, KeyEvent{1, EventType::Click, touch});
}

void KeyPopup::drag(Point p)
{
    Key* key = key_at(p);
    if (key == active_key_ || (active_key_ && active_key_->activated))
        return;
    const KeyEvent ev{1, EventType::Click, touch_};
    keyboard_.key_up(active_key_, this, ev, false);
    active_key_ = key;
    keyboard_.key_down(key, this, ev, false);
    drag_selected_ = true;
}

void KeyPopup::release(Point p)
{
    (void)p;
    pressed_ = false;
    Key* key = active_key_;
    if (key)
        keyboard_.key_up(key, this, KeyEvent{1, EventType::Click, touch_});
    active_key_ = nullptr;
    close_later(key && !drag_selected_ ? UNPRESS_DELAY : 0.0);
}

void KeyPopup::redirect_sequence_update(Point root)
{
    const Point p{root.x - x_, root.y - y_};
    if (!pressed_) {
        // the drag from the parent window reaches the popup
        if (key_at(p)) {
            pressed_ = true;
            touch_ = false;
            drag_selected_ = true;
            active_key_ = key_at(p);
            keyboard_.key_down(active_key_, this, KeyEvent{}, false);
        }
        return;
    }
    drag(p);
}

void KeyPopup::redirect_sequence_end(Point root) { release({root.x - x_, root.y - y_}); }

gboolean KeyPopup::on_draw(GtkWidget* widget, cairo_t* cr, gpointer data)
{
    auto* self = static_cast<KeyPopup*>(data);
    const Rect rect{0, 0, static_cast<double>(gtk_widget_get_allocated_width(widget)),
                    static_cast<double>(gtk_widget_get_allocated_height(widget))};
    Renderer& renderer = self->app_.renderer();
    const Settings& s = self->app_.settings();
    const ColorScheme* scheme = self->app_.color_scheme();

    Rgba bg = renderer.layer_fill_rgba(0);
    Rgba border = scheme ? scheme->window_rgba("key-popup", "border") : Rgba{0.8, 0.8, 0.8, 1.0};
    if (self->supports_alpha_) {
        cairo_save(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_restore(cr);
        bg.a *= s.background_opacity();
        roundrect_arc(cr, rect, CORNER_RADIUS);
    }
    else {
        bg.a = 1.0;
        rectangle(cr, rect);
    }
    set_source(cr, bg);
    cairo_fill(cr);

    // frame
    struct Line {
        Rgba c;
        double width;
    };
    for (const Line& l : {Line{{0.5, 0.5, 0.5, border.a}, 1.0}, Line{border, 2.0}}) {
        if (self->supports_alpha_)
            roundrect_arc(cr, rect.deflate(l.width), CORNER_RADIUS);
        else
            rectangle(cr, rect.deflate(l.width));
        cairo_set_line_width(cr, l.width);
        set_source(cr, l.c);
        cairo_stroke(cr);
    }

    renderer.draw_keys(cr, *self->root_);
    return TRUE;
}

gboolean KeyPopup::on_button(GtkWidget*, GdkEventButton* ev, gpointer data)
{
    auto* self = static_cast<KeyPopup*>(data);
    if (gdk_event_get_pointer_emulated(reinterpret_cast<GdkEvent*>(ev)))
        return TRUE;
    if (ev->type == GDK_BUTTON_PRESS)
        self->press({ev->x, ev->y}, false);
    else if (ev->type == GDK_BUTTON_RELEASE && self->pressed_)
        self->release({ev->x, ev->y});
    return TRUE;
}

gboolean KeyPopup::on_motion(GtkWidget*, GdkEventMotion* ev, gpointer data)
{
    auto* self = static_cast<KeyPopup*>(data);
    if (self->pressed_ && !gdk_event_get_pointer_emulated(reinterpret_cast<GdkEvent*>(ev)))
        self->drag({ev->x, ev->y});
    return TRUE;
}

gboolean KeyPopup::on_touch(GtkWidget*, GdkEventTouch* ev, gpointer data)
{
    auto* self = static_cast<KeyPopup*>(data);
    switch (ev->type) {
    case GDK_TOUCH_BEGIN:
        self->press({ev->x, ev->y}, true);
        break;
    case GDK_TOUCH_UPDATE:
        if (self->pressed_)
            self->drag({ev->x, ev->y});
        break;
    case GDK_TOUCH_END:
    case GDK_TOUCH_CANCEL:
        if (self->pressed_)
            self->release({ev->x, ev->y});
        break;
    default:
        break;
    }
    return TRUE;
}

// ===========================================================================
// TouchFeedbackPopup
// ===========================================================================

TouchFeedbackPopup::TouchFeedbackPopup(Application& app) : app_(app)
{
    window_ = gtk_window_new(app.use_layer_shell() ? GTK_WINDOW_TOPLEVEL : GTK_WINDOW_POPUP);
    gtk_widget_set_app_paintable(window_, TRUE);
    supports_alpha_ = set_rgba_visual(window_);
    init_popup_window(window_, app.use_layer_shell());
    g_signal_connect(window_, "draw", G_CALLBACK(on_draw), this);
    // click-through: the popup must never catch the finger
    gtk_widget_set_sensitive(window_, FALSE);
}

TouchFeedbackPopup::~TouchFeedbackPopup()
{
    g_signal_handlers_disconnect_by_data(window_, this);
    gtk_widget_destroy(window_);
}

void TouchFeedbackPopup::show(Key& key, const GdkRectangle& kr)
{
    key_ = &key;
    label_ = key.label;
    if (label_.empty())
        return;
    {
        // colors of the unpressed key
        const bool pressed = key.pressed;
        key.pressed = false;
        key.invalidate_colors();
        fill_ = key.fill_color();
        label_color_ = key.label_color();
        border_ = key.stroke_color();
        key.pressed = pressed;
        key.invalidate_colors();
    }
    const int configured = app_.settings().touch_feedback_size;
    const int size = configured > 0 ? configured : static_cast<int>(std::max(kr.width, kr.height) * 1.5);
    const int w = std::max(size, kr.width), h = size;
    GdkRectangle r{kr.x + kr.width / 2 - w / 2, kr.y - h - 4, w, h};
    r = limit_to_monitor(window_, r);
    place_popup_window(window_, r.x, r.y, w, h, app_.use_layer_shell());
    gtk_widget_show(window_);
    if (GdkWindow* gw = gtk_widget_get_window(window_)) {
        cairo_region_t* empty = cairo_region_create();
        gdk_window_input_shape_combine_region(gw, empty, 0, 0);  // click-through
        cairo_region_destroy(empty);
    }
    gtk_widget_queue_draw(window_);
}

void TouchFeedbackPopup::hide(Key* key)
{
    if (!key || key == key_) {
        gtk_widget_hide(window_);
        key_ = nullptr;
    }
}

gboolean TouchFeedbackPopup::on_draw(GtkWidget* widget, cairo_t* cr, gpointer data)
{
    auto* self = static_cast<TouchFeedbackPopup*>(data);
    const Rect rect{0, 0, static_cast<double>(gtk_widget_get_allocated_width(widget)),
                    static_cast<double>(gtk_widget_get_allocated_height(widget))};
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_restore(cr);

    if (self->supports_alpha_)
        roundrect_arc(cr, rect.deflate(1), std::min(CORNER_RADIUS, rect.h / 4));
    else
        rectangle(cr, rect);
    set_source(cr, self->fill_);
    cairo_fill_preserve(cr);
    set_source(cr, self->border_);
    cairo_set_line_width(cr, 2.0);
    cairo_stroke(cr);

    // label as large as fits
    Renderer& renderer = self->app_.renderer();
    const int base = 100 * PANGO_SCALE;
    PangoLayout* layout = renderer.text_layout(self->label_, base);
    int lw = 0, lh = 0;
    pango_layout_get_size(layout, &lw, &lh);
    if (lw <= 0 || lh <= 0)
        return TRUE;
    const double avail_w = rect.w * 0.8, avail_h = rect.h * 0.8;
    const double scale = std::min(avail_w / (lw / double(PANGO_SCALE)), avail_h / (lh / double(PANGO_SCALE)));
    layout = renderer.text_layout(self->label_, std::max(1, static_cast<int>(base * scale)));
    pango_layout_get_size(layout, &lw, &lh);
    cairo_move_to(cr, (rect.w - lw / double(PANGO_SCALE)) / 2, (rect.h - lh / double(PANGO_SCALE)) / 2);
    set_source(cr, self->label_color_);
    pango_cairo_show_layout(cr, layout);
    return TRUE;
}

}  // namespace onboard
