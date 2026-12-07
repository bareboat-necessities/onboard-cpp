// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "keyboard_window.hpp"

#include "core/character_palette.hpp"

#include "application.hpp"
#include "core/log.hpp"
#include "key_popup.hpp"
#include "window_utils.hpp"

#ifdef GDK_WINDOWING_X11
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <gdk/gdkx.h>
#endif
#ifdef ONBOARD_HAVE_LAYER_SHELL
#include <gtk-layer-shell/gtk-layer-shell.h>
#endif

#include <algorithm>
#include <numbers>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace onboard {

namespace {

constexpr std::string_view LOG = "KeyboardWindow";
constexpr int HIT_FRAME_WIDTH = 10;
constexpr int MIN_WIDTH = 120;
constexpr int MIN_HEIGHT = 50;
constexpr int DEFAULT_HEIGHT_DIVISOR = 4;  // 25% of the available height
constexpr int FULLSCREEN_STATES = GDK_WINDOW_STATE_FULLSCREEN | GDK_WINDOW_STATE_MAXIMIZED;
constexpr double DRAG_SELECT_INITIAL_KEY_ENLARGEMENT = 0.4;

bool is_screen_filling(const GdkRectangle& rect, const GdkRectangle& workarea)
{
    // Allow the normal full-width keyboard. A near-full-width window that also
    // occupies most of the height can be stale geometry from a window manager.
    return rect.width >= workarea.width * 0.98 && rect.height >= workarea.height * 0.6;
}

#ifdef ONBOARD_HAVE_LAYER_SHELL
GtkWindow* gtkwin(GtkWidget* w) { return GTK_WINDOW(w); }
#endif

}  // namespace

KeyboardWindow::KeyboardWindow(Application& app)
    : app_(app), keyboard_(app.keyboard()), renderer_(app.renderer()), layer_shell_(app.use_layer_shell())
{
    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    g_object_ref_sink(window_);
    GtkWindow* w = GTK_WINDOW(window_);
    gtk_window_set_title(w, "Onboard");
    gtk_window_set_icon_name(w, "onboard-cpp");
    gtk_widget_set_app_paintable(window_, TRUE);
    supports_alpha_ = set_rgba_visual(window_);

    gtk_window_set_accept_focus(w, FALSE);
    gtk_window_set_focus_on_map(w, FALSE);
    gtk_window_set_keep_above(w, TRUE);
    gtk_window_set_skip_taskbar_hint(w, TRUE);
    gtk_window_set_skip_pager_hint(w, TRUE);
    if (app_.settings().window_state_sticky)
        gtk_window_stick(w);

    gtk_widget_add_events(window_, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                       GDK_TOUCH_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_ENTER_NOTIFY_MASK |
                                       GDK_STRUCTURE_MASK);

#ifdef ONBOARD_HAVE_LAYER_SHELL
    if (layer_shell_) {
        gtk_layer_init_for_window(w);
        gtk_layer_set_layer(w, GTK_LAYER_SHELL_LAYER_TOP);
        gtk_layer_set_namespace(w, "onboard");
        gtk_layer_set_keyboard_mode(w, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    }
#endif

    g_signal_connect(window_, "draw", G_CALLBACK(on_draw), this);
    g_signal_connect(window_, "size-allocate", G_CALLBACK(on_size_allocate), this);
    g_signal_connect(window_, "configure-event", G_CALLBACK(on_configure), this);
    g_signal_connect(window_, "window-state-event", G_CALLBACK(on_window_state), this);
    g_signal_connect(window_, "button-press-event", G_CALLBACK(on_button_press), this);
    g_signal_connect(window_, "button-release-event", G_CALLBACK(on_button_release), this);
    g_signal_connect(window_, "motion-notify-event", G_CALLBACK(on_motion), this);
    g_signal_connect(window_, "touch-event", G_CALLBACK(on_touch), this);
    g_signal_connect(window_, "leave-notify-event", G_CALLBACK(on_leave), this);
    g_signal_connect(window_, "enter-notify-event", G_CALLBACK(on_enter), this);
    g_signal_connect(window_, "realize", G_CALLBACK(on_realize), this);
    g_signal_connect(window_, "screen-changed", G_CALLBACK(on_screen_changed), this);
    g_signal_connect(window_, "delete-event", G_CALLBACK(on_delete), this);
    g_signal_connect(gtk_widget_get_screen(window_), "monitors-changed", G_CALLBACK(on_monitors_changed), this);

    keyboard_.register_view(this);
    apply_window_settings();
}

KeyboardWindow::~KeyboardWindow()
{
    key_popup_.reset();
    touch_feedback_.reset();
    keyboard_.deregister_view(this);
    g_signal_handlers_disconnect_by_data(gtk_widget_get_screen(window_), this);
    g_signal_handlers_disconnect_by_data(window_, this);
    gtk_widget_destroy(window_);
    g_object_unref(window_);
}

ViewStyle KeyboardWindow::view_style() const
{
    const Settings& s = app_.settings();
    ViewStyle style;
    style.supports_alpha = supports_alpha_;
    style.has_window_decoration = s.window_decoration && !layer_shell_;
    style.transparent_background = s.transparent_background;
    style.background_opacity = s.background_opacity();
    style.can_draw_frame = !(s.docking_enabled && s.dock_expand);
    style.frame_width = frame_width();
    style.show_secondary_labels = s.show_secondary_labels;
    style.scaling_factor = gtk_widget_get_scale_factor(window_);
    return style;
}

double KeyboardWindow::frame_width() const
{
    const Settings& s = app_.settings();
    if (s.window_decoration && !layer_shell_)
        return 0.0;
    if (s.docking_enabled && s.dock_expand)
        return 2.0;
    if (s.transparent_background)
        return 3.0;
    return UNDECORATED_FRAME_WIDTH;
}

bool KeyboardWindow::can_move() const
{
    const Settings& s = app_.settings();
    // docked: the move key drags the keyboard to the other screen edge
    return s.docking_enabled || !(s.window_decoration && !layer_shell_);
}

void KeyboardWindow::move_docked(int y)
{
    const Settings& s = app_.settings();
    const GdkRectangle mon = monitor_geometry(false);
    GdkRectangle r = dock_rect();
    r.y = std::clamp(y, mon.y, std::max(mon.y, mon.y + mon.height - r.height));
    docked_drag_y_ = r.y;
    current_rect_ = r;
#ifdef ONBOARD_HAVE_LAYER_SHELL
    if (layer_shell_) {
        // follow along through the margin of the anchored edge
        GtkWindow* w = gtkwin(window_);
        if (s.docking_edge == DockingEdge::Top)
            gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_TOP, r.y - mon.y);
        else
            gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_BOTTOM, mon.y + mon.height - (r.y + r.height));
        return;
    }
#endif
    (void)s;
    gtk_window_move(GTK_WINDOW(window_), r.x, r.y);
}

void KeyboardWindow::end_docked_move()
{
    Settings& s = app_.settings();
    const GdkRectangle mon = monitor_geometry(false);
    const int center = docked_drag_y_ + dock_rect().height / 2;
    const DockingEdge edge = center < mon.y + mon.height / 2 ? DockingEdge::Top : DockingEdge::Bottom;
    if (edge != s.docking_edge) {
        s.docking_edge = edge;
        OB_INFO(LOG, "docked to the ", edge == DockingEdge::Top ? "top" : "bottom", " edge");
    }
#ifdef ONBOARD_HAVE_LAYER_SHELL
    if (layer_shell_) {
        GtkWindow* w = gtkwin(window_);
        gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_TOP, 0);
        gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_BOTTOM, 0);
    }
#endif
    apply_position();
    update_struts();
    app_.save_config_delayed();
}

// ---------------------------------------------------------------------------
// window setup and geometry
// ---------------------------------------------------------------------------

double KeyboardWindow::current_opacity() const
{
    const Settings& s = app_.settings();
    double t = s.transparency;
    if (inactive_ && s.enable_inactive_transparency)
        t = s.inactive_transparency;
    return std::clamp(1.0 - t / 100.0, 0.05, 1.0);
}

void KeyboardWindow::set_inactive(bool inactive)
{
    inactive_timer_.stop();
    if (inactive_ != inactive) {
        inactive_ = inactive;
        if (app_.settings().enable_inactive_transparency)
            gtk_widget_queue_draw(window_);
    }
}

void KeyboardWindow::start_inactive_timer()
{
    const Settings& s = app_.settings();
    if (!s.enable_inactive_transparency || !sequences_.empty())
        return;
    inactive_timer_.start_once(std::max(0.0, s.inactive_transparency_delay), [this] { set_inactive(true); });
}

void KeyboardWindow::apply_window_settings()
{
    const Settings& s = app_.settings();
    GtkWindow* w = GTK_WINDOW(window_);

    if (!layer_shell_) {
        if (s.window_state_sticky)
            gtk_window_stick(w);
        else
            gtk_window_unstick(w);
    }
    set_inactive(false);
    start_inactive_timer();
    gtk_widget_queue_draw(window_);

    if (!layer_shell_) {
        gtk_window_set_decorated(w, s.window_decoration);
        const GdkWindowTypeHint hint = s.docking_enabled ? GDK_WINDOW_TYPE_HINT_DOCK : GDK_WINDOW_TYPE_HINT_NORMAL;
        if (gtk_window_get_type_hint(w) != hint) {
            const bool was_visible = gtk_widget_get_visible(window_);
            if (gtk_widget_get_realized(window_)) {
                gtk_widget_hide(window_);
                gtk_widget_unrealize(window_);
            }
            gtk_window_set_type_hint(w, hint);
            if (was_visible)
                gtk_widget_show(window_);
        }
    }
    apply_position();
    update_struts();
    gtk_widget_queue_draw(window_);
}

GdkRectangle KeyboardWindow::monitor_geometry(bool workarea) const
{
    GdkRectangle r{0, 0, 1024, 768};
    if (GdkMonitor* m = monitor_for_window(window_)) {
        if (workarea) {
            gdk_monitor_get_workarea(m, &r);
            if (r.width > 0 && r.height > 0)
                return r;
        }
        gdk_monitor_get_geometry(m, &r);
    }
    return r;
}

bool KeyboardWindow::is_portrait() const
{
    const GdkRectangle m = monitor_geometry();
    return m.width < m.height;
}

WindowGeometry& KeyboardWindow::current_geometry()
{
    return is_portrait() ? app_.settings().portrait : app_.settings().landscape;
}

GdkRectangle KeyboardWindow::home_rect(bool compact_default) const
{
    const GdkRectangle area = monitor_geometry(true);
    const Settings& s = app_.settings();
    const bool portrait = is_portrait();
    const WindowGeometry& g = portrait ? s.portrait : s.landscape;
    const auto& o = app_.options();

    const int default_width = compact_default ? std::min(area.width, portrait ? 600 : 700) : area.width;
    const int default_height = std::clamp(
        area.height / DEFAULT_HEIGHT_DIVISOR, std::min(MIN_HEIGHT, area.height), area.height);
    const bool has_saved_geometry = g.x != -1 && g.y != -1 && g.width > 0 && g.height > 0;
    GdkRectangle r{
        0, 0,
        std::clamp(o.width.value_or(has_saved_geometry ? g.width : default_width),
                   std::min(MIN_WIDTH, area.width), area.width),
        std::clamp(o.height.value_or(has_saved_geometry ? g.height : default_height),
                   std::min(MIN_HEIGHT, area.height), area.height),
    };
    if (s.prevent_fullscreen && is_screen_filling(r, area)) {
        OB_INFO(LOG, "ignoring screen-filling window size ", r.width, "x", r.height, " on a ",
                area.width, "x", area.height, " work area");
        return {area.x + (area.width - default_width) / 2, area.y + area.height - default_height,
                default_width, default_height};
    }
    r.x = o.x.value_or(has_saved_geometry ? g.x : area.x + (area.width - r.width) / 2);
    r.y = o.y.value_or(has_saved_geometry ? g.y : area.y + area.height - r.height);
    return limit_to_monitor(window_, r);
}

GdkRectangle KeyboardWindow::dock_rect() const
{
    const Settings& s = app_.settings();
    const GdkRectangle mon = monitor_geometry(false);
    GdkRectangle r;
    r.width = s.dock_expand ? mon.width : home_rect(true).width;
    r.height = s.dock_height > 0 ? s.dock_height : mon.height / DEFAULT_HEIGHT_DIVISOR;
    const int max_height = std::max(1, mon.height / 2);
    r.height = std::clamp(r.height, std::min(MIN_HEIGHT, max_height), max_height);
    r.x = mon.x + (mon.width - r.width) / 2;
    r.y = s.docking_edge == DockingEdge::Top ? mon.y : mon.y + mon.height - r.height;
    return r;
}

void KeyboardWindow::apply_position()
{
    if (GdkWindow* window = gtk_widget_get_window(window_))
        restore_normal_window_state(gdk_window_get_state(window));

    const Settings& s = app_.settings();
    const GdkRectangle r = s.docking_enabled ? dock_rect() : home_rect();
    const GdkRectangle mon = monitor_geometry(false);
    OB_INFO(LOG, s.docking_enabled ? "docked" : "floating", " at ", r.x, ",", r.y, " ", r.width, "x", r.height,
            " on a ", mon.width, "x", mon.height, " monitor");

#ifdef ONBOARD_HAVE_LAYER_SHELL
    if (layer_shell_) {
        GtkWindow* w = gtkwin(window_);
        const bool top = s.docking_edge == DockingEdge::Top;
        if (s.docking_enabled) {
            gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_TOP, top);
            gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_BOTTOM, !top);
            gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_LEFT, s.dock_expand);
            gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_RIGHT, s.dock_expand);
            for (auto edge : {GTK_LAYER_SHELL_EDGE_LEFT, GTK_LAYER_SHELL_EDGE_RIGHT, GTK_LAYER_SHELL_EDGE_TOP,
                              GTK_LAYER_SHELL_EDGE_BOTTOM})
                gtk_layer_set_margin(w, edge, 0);
        }
        else {
            gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
            gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
            gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_BOTTOM, FALSE);
            gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_RIGHT, FALSE);
            gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_LEFT, r.x - mon.x);
            gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_TOP, r.y - mon.y);
        }
    }
#endif
    move_resize(r);
}

void KeyboardWindow::restore_normal_window_state(GdkWindowState state)
{
    if (layer_shell_ || !app_.settings().prevent_fullscreen || !(state & FULLSCREEN_STATES))
        return;

    save_geometry_timer_.stop();
    GtkWindow* window = GTK_WINDOW(window_);
    if (state & GDK_WINDOW_STATE_FULLSCREEN)
        gtk_window_unfullscreen(window);
    if (state & GDK_WINDOW_STATE_MAXIMIZED)
        gtk_window_unmaximize(window);
}

void KeyboardWindow::move_resize(const GdkRectangle& r)
{
    current_rect_ = r;
    last_move_resize_time_ = g_get_monotonic_time();
    GtkWindow* w = GTK_WINDOW(window_);
    gtk_window_set_default_size(w, r.width, r.height);
#ifdef ONBOARD_HAVE_LAYER_SHELL
    if (layer_shell_) {
        const Settings& s = app_.settings();
        if (!s.docking_enabled) {
            const GdkRectangle mon = monitor_geometry(false);
            gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_LEFT, r.x - mon.x);
            gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_TOP, r.y - mon.y);
        }
        gtk_widget_set_size_request(window_, s.docking_enabled && s.dock_expand ? -1 : r.width, r.height);
        gtk_window_resize(w, r.width, r.height);
        return;
    }
#endif
    if (GdkWindow* gw = gtk_widget_get_window(window_); gw && gtk_widget_get_mapped(window_))
        gdk_window_move_resize(gw, r.x, r.y, r.width, r.height);
    gtk_window_move(w, r.x, r.y);
    gtk_window_resize(w, r.width, r.height);
}

void KeyboardWindow::update_struts()
{
    const Settings& s = app_.settings();
    const bool enable = s.docking_enabled && s.docking_shrink_workarea;

#ifdef ONBOARD_HAVE_LAYER_SHELL
    if (layer_shell_) {
        gtk_layer_set_exclusive_zone(gtkwin(window_), enable ? dock_rect().height : 0);
        return;
    }
#endif
#ifdef GDK_WINDOWING_X11
    GdkWindow* gw = gtk_widget_get_window(window_);
    if (!gw || !GDK_IS_X11_WINDOW(gw))
        return;
    Display* dpy = GDK_WINDOW_XDISPLAY(gw);
    const Window xid = GDK_WINDOW_XID(gw);
    const Atom partial = XInternAtom(dpy, "_NET_WM_STRUT_PARTIAL", False);
    const Atom strut = XInternAtom(dpy, "_NET_WM_STRUT", False);

    if (!enable) {
        if (current_struts_) {
            XDeleteProperty(dpy, xid, partial);
            XDeleteProperty(dpy, xid, strut);
            current_struts_.reset();
        }
        return;
    }

    const GdkRectangle mon = monitor_geometry(false);
    const GdkRectangle r = dock_rect();
    const int scale = gtk_widget_get_scale_factor(window_);
    const long root_h = DisplayHeight(dpy, DefaultScreen(dpy));
    std::array<long, 12> v{};
    if (s.docking_edge == DockingEdge::Bottom) {
        v[3] = (root_h - (mon.y + mon.height) * scale) + r.height * scale;  // bottom
        v[10] = r.x * scale;                                                // bottom_start_x
        v[11] = (r.x + r.width) * scale - 1;                                // bottom_end_x
    }
    else {
        v[2] = (mon.y + r.height) * scale;  // top
        v[8] = r.x * scale;
        v[9] = (r.x + r.width) * scale - 1;
    }
    if (current_struts_ == v)
        return;
    XChangeProperty(dpy, xid, partial, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(v.data()),
                    12);
    XChangeProperty(dpy, xid, strut, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(v.data()), 4);
    current_struts_ = v;
#endif
}

void KeyboardWindow::save_geometry()
{
    Settings& s = app_.settings();
    if (s.docking_enabled) {
        if (drag_handle_ == Handle::North || drag_handle_ == Handle::South)
            s.dock_height = current_rect_.height;
    }
    else {
        if (s.prevent_fullscreen && is_screen_filling(current_rect_, monitor_geometry(true)))
            return;
        WindowGeometry& g = current_geometry();
        g.x = current_rect_.x;
        g.y = current_rect_.y;
        g.width = current_rect_.width;
        g.height = current_rect_.height;
    }
    app_.save_config_delayed();
}

// ---------------------------------------------------------------------------
// KeyboardView
// ---------------------------------------------------------------------------

std::optional<bool> KeyboardWindow::is_visible() const { return visible_; }

void KeyboardWindow::set_visible(bool visible)
{
    if (visible == visible_ && gtk_widget_get_visible(window_) == visible)
        return;
    visible_ = visible;
    if (visible) {
        restoring_screen_filling_geometry_ = false;
        apply_position();
        gtk_widget_show(window_);
        if (!layer_shell_)
            gtk_window_move(GTK_WINDOW(window_), current_rect_.x, current_rect_.y);
        update_struts();
    }
    else {
        close_key_popup();
        hide_touch_feedback(nullptr);
        gtk_widget_hide(window_);
    }
    app_.on_keyboard_visibility_changed(visible);
}

void KeyboardWindow::redraw(const std::vector<Key*>& keys, bool invalidate)
{
    if (keys.empty() || !gtk_widget_get_realized(window_))
        return;
    std::optional<Rect> area;
    for (Key* key : keys) {
        if (!key)
            continue;
        const Rect r = key->canvas_border_rect();
        area = area ? area->united(r) : r;
        if (invalidate)
            key->invalidate_key();
    }
    if (!area)
        return;
    const Rect a = area->inflate(keys.front()->extra_render_size()).inflate(1);
    gtk_widget_queue_draw_area(window_, static_cast<int>(std::floor(a.x)), static_cast<int>(std::floor(a.y)),
                               static_cast<int>(std::ceil(a.w)) + 1, static_cast<int>(std::ceil(a.h)) + 1);
    if (key_popup_)
        key_popup_->redraw(keys, invalidate);
}

void KeyboardWindow::redraw_item(LayoutItem& item)
{
    if (!gtk_widget_get_realized(window_))
        return;
    const Rect r = item.canvas_border_rect().inflate(2.0);
    gtk_widget_queue_draw_area(window_, static_cast<int>(std::floor(r.x)), static_cast<int>(std::floor(r.y)),
                               static_cast<int>(std::ceil(r.w)) + 1, static_cast<int>(std::ceil(r.h)) + 1);
}

void KeyboardWindow::forget_keys(const std::vector<Key*>& keys)
{
    const auto gone = [&](const Key* k) { return k && std::find(keys.begin(), keys.end(), k) != keys.end(); };
    if (gone(hover_key_))
        hover_key_ = nullptr;
    if (gone(dwell_key_)) {
        dwell_key_ = nullptr;
        dwell_timer_.stop();
    }
    if (gone(last_dwelled_key_))
        last_dwelled_key_ = nullptr;
    if (gone(last_click_key_))
        last_click_key_ = nullptr;
    for (auto& [id, seq] : sequences_) {
        if (gone(seq->active_key)) {
            seq->active_key = nullptr;
            seq->long_press_timer.stop();
        }
        if (gone(seq->initial_active_key))
            seq->initial_active_key = nullptr;
    }
    for (Key* k : keys)
        hide_touch_feedback(k);
}

void KeyboardWindow::redraw_all()
{
    gtk_widget_queue_draw(window_);
    if (key_popup_)
        key_popup_->redraw_all();
}

void KeyboardWindow::redraw_labels(bool invalidate)
{
    if (LayoutRoot* layout = keyboard_.layout())
        redraw(renderer_.update_labels(*layout, keyboard_.mod_mask()), invalidate);
}

void KeyboardWindow::update_layout()
{
    update_layout_rect();
    gtk_widget_queue_draw(window_);
}

void KeyboardWindow::apply_ui_updates(unsigned mask)
{
    if (mask & UIMask::SIZE)
        invalidate_for_resize();
    if (mask & (UIMask::LAYOUT | UIMask::LAYERS | UIMask::SIZE))
        dump_keys_pending_ = true;
}

void KeyboardWindow::on_layout_loaded()
{
    close_key_popup();
    renderer_.invalidate_shadow_quality();
    hover_key_ = nullptr;
    // forget_keys() dropped the old keys already; don't redraw them here
    dwell_timer_.stop();
    dwell_key_ = nullptr;
    last_dwelled_key_ = nullptr;
    last_click_key_ = nullptr;
    sequences_.clear();
    update_layout_rect();
    invalidate_for_resize();
}

void KeyboardWindow::invalidate_for_resize()
{
    if (LayoutRoot* layout = keyboard_.layout()) {
        for (Key* key : layout->item().global_keys()) {
            key->invalidate_key();
            key->invalidate_shadow();
            key->invalidate_image();
        }
        layout->invalidate_font_sizes();
    }
    gtk_widget_queue_draw(window_);
}

void KeyboardWindow::update_layout_rect()
{
    LayoutRoot* layout = keyboard_.layout();
    if (!layout)
        return;
    const double fw = frame_width();
    if (canvas_rect_.w < 2 * fw + 1 || canvas_rect_.h < 2 * fw + 1)
        return;

    // remember canvas rects to invalidate only keys that changed
    std::map<Key*, Rect> before;
    for (Key* key : layout->item().keys())
        before[key] = key->canvas_border_rect();

    Rect rect = canvas_rect_.deflate(fw);
    rect.w = std::max(1.0, rect.w);
    rect.h = std::max(1.0, rect.h);

    layout->item().update_log_rects();  // logical tree at the base aspect ratio
    if (app_.settings().keep_aspect_ratio) {
        const Rect ra = rect.resize_to_aspect_range(layout->item().border_rect(), {0.0, 100.0});
        rect = rect.align_rect(ra, 0.5);
    }
    layout->do_fit_inside_canvas(rect);
    dump_keys_pending_ = true;
    keyboard_.on_layout_fitted();  // palettes place their scrolled keys

    bool resized = false;
    for (auto& [key, r] : before) {
        const Rect now = key->canvas_border_rect();
        if (now != r) {
            key->invalidate_key();
            key->invalidate_shadow();
            if (now.w != r.w || now.h != r.h) {
                key->invalidate_image();
                resized = true;
            }
        }
    }
    if (resized)
        layout->invalidate_font_sizes();
}

// ---------------------------------------------------------------------------
// GTK callbacks
// ---------------------------------------------------------------------------

gboolean KeyboardWindow::on_draw(GtkWidget* widget, cairo_t* cr, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    LayoutRoot* layout = self->keyboard_.layout();
    const Rect allocation{0, 0, static_cast<double>(gtk_widget_get_allocated_width(widget)),
                          static_cast<double>(gtk_widget_get_allocated_height(widget))};
    if (!layout) {
        cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 1.0);
        cairo_paint(cr);
        return TRUE;
    }
    if (!layout->font_sizes_valid())
        self->renderer_.update_labels(*layout, self->keyboard_.mod_mask());
    // Window transparency, drawn here because toplevel opacity isn't
    // available everywhere (e.g. GTK 3 on Wayland).
    const double opacity = self->current_opacity();
    const bool translucent = opacity < 0.999 && self->supports_alpha_;
    if (translucent) {
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(cr, 0, 0, 0, 0);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        cairo_push_group(cr);
    }
    self->renderer_.draw_layout(cr, *layout, self->view_style(), allocation, LOD::Full, !self->starting_up_);
    if (translucent) {
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, opacity);
    }
    if (self->touch_handles_active_)
        self->draw_touch_handles(cr);
    if (self->dwell_key_)
        self->draw_dwell_progress(cr);
    if (self->dump_keys_pending_ && std::getenv("ONBOARD_CPP_DUMP_KEYS")) {
        // test hook: print the screen position of every visible key, again
        // after each change of the visible layout (latest lines win)
        self->dump_keys_pending_ = false;
        for (Key* key : layout->item().keys()) {
            if (!key->is_path_visible())
                continue;
            const GdkRectangle r = self->key_root_rect(*key);
            const std::string& name = key->is_word_suggestion() ? key->id : key->theme_id;
            std::printf("KEY %s %d %d %d %d", name.c_str(), r.x + r.width / 2, r.y + r.height / 2, r.width,
                        r.height);
            if (key->is_word_suggestion())
                std::printf(" %s", key->label.c_str());
            std::printf("\n");
        }
        std::fflush(stdout);
    }
    self->starting_up_ = false;
    return TRUE;
}

void KeyboardWindow::on_size_allocate(GtkWidget*, GdkRectangle* alloc, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    const Rect r{0, 0, static_cast<double>(alloc->width), static_cast<double>(alloc->height)};
    if (r != self->canvas_rect_) {
        self->canvas_rect_ = r;
        self->update_layout_rect();
        self->invalidate_for_resize();
    }
}

gboolean KeyboardWindow::on_configure(GtkWidget*, GdkEventConfigure* ev, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    const Settings& s = self->app_.settings();
    if (self->layer_shell_ || s.docking_enabled || !self->visible_ || self->drag_handle_ != Handle::Nothing)
        return FALSE;
    const GdkRectangle r{ev->x, ev->y, ev->width, ev->height};
    if (s.prevent_fullscreen) {
        if (gdk_window_get_state(ev->window) & FULLSCREEN_STATES)
            return FALSE;
        const GdkRectangle area = self->monitor_geometry(true);
        if (is_screen_filling(r, area)) {
            // Some window rules resize the client without setting a fullscreen state.
            // Try the normal size once until the WM reports a non-screen-filling size.
            if (!self->restoring_screen_filling_geometry_) {
                self->restoring_screen_filling_geometry_ = true;
                self->move_resize(is_screen_filling(self->current_rect_, area) ? self->home_rect()
                                                                             : self->current_rect_);
            }
            return FALSE;
        }
        self->restoring_screen_filling_geometry_ = false;
    }

    // Configure events of our own moves and resizes (in particular the
    // full-width docked size arriving after undocking) aren't user changes.
    const bool own = g_get_monotonic_time() - self->last_move_resize_time_ < 1000000;
    if (own || gdk_rectangle_equal(&r, &self->current_rect_))
        return FALSE;

    self->current_rect_ = r;
    self->save_geometry_timer_.start_once(1.0, [self] { self->save_geometry(); });
    return FALSE;
}

gboolean KeyboardWindow::on_window_state(GtkWidget*, GdkEventWindowState* ev, gpointer data)
{
    if (ev->changed_mask & FULLSCREEN_STATES)
        static_cast<KeyboardWindow*>(data)->restore_normal_window_state(ev->new_window_state);
    return FALSE;
}

void KeyboardWindow::on_realize(GtkWidget*, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
#ifdef GDK_WINDOWING_X11
    GdkWindow* gw = gtk_widget_get_window(self->window_);
    if (gw && GDK_IS_X11_WINDOW(gw)) {
        const Settings& s = self->app_.settings();
        // struts fail for override redirect windows in metacity and mutter
        gdk_window_set_override_redirect(gw, s.force_to_top && !s.docking_enabled);
    }
#endif
    self->update_struts();
}

void KeyboardWindow::on_screen_changed(GtkWidget* widget, GdkScreen*, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    self->supports_alpha_ = set_rgba_visual(widget);
}

gboolean KeyboardWindow::on_delete(GtkWidget*, GdkEvent*, gpointer data)
{
    // closing via the window manager hides the keyboard
    static_cast<KeyboardWindow*>(data)->keyboard_.set_visible(false);
    return TRUE;
}

void KeyboardWindow::on_monitors_changed(GdkScreen*, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    self->apply_position();
    self->update_struts();
}

gboolean KeyboardWindow::on_button_press(GtkWidget*, GdkEventButton* ev, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    if (ev->type != GDK_BUTTON_PRESS)
        return TRUE;  // own double click detection
    if (gdk_event_get_pointer_emulated(reinterpret_cast<GdkEvent*>(ev)) && self->touch_active_)
        return TRUE;
    if (ev->button < 1 || ev->button > 3)
        return FALSE;
    self->sequence_begin(nullptr, false, static_cast<int>(ev->button), {ev->x, ev->y},
                         self->to_root(ev->x, ev->y, ev->x_root, ev->y_root), ev->time);
    return TRUE;
}

gboolean KeyboardWindow::on_button_release(GtkWidget*, GdkEventButton* ev, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    if (gdk_event_get_pointer_emulated(reinterpret_cast<GdkEvent*>(ev)) && self->touch_active_)
        return TRUE;
    self->sequence_end(nullptr, {ev->x, ev->y}, self->to_root(ev->x, ev->y, ev->x_root, ev->y_root), ev->time);
    return TRUE;
}

gboolean KeyboardWindow::on_motion(GtkWidget*, GdkEventMotion* ev, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    if (gdk_event_get_pointer_emulated(reinterpret_cast<GdkEvent*>(ev)) && self->touch_active_)
        return TRUE;
    const bool buttons = (ev->state & (GDK_BUTTON1_MASK | GDK_BUTTON2_MASK | GDK_BUTTON3_MASK)) != 0;
    self->sequence_update(nullptr, {ev->x, ev->y}, self->to_root(ev->x, ev->y, ev->x_root, ev->y_root), buttons);
    return TRUE;
}

gboolean KeyboardWindow::on_touch(GtkWidget*, GdkEventTouch* ev, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    const Point p{ev->x, ev->y};
    const Point root = self->to_root(ev->x, ev->y, ev->x_root, ev->y_root);
    switch (ev->type) {
    case GDK_TOUCH_BEGIN:
        self->touch_active_ = true;
        self->sequence_begin(ev->sequence, true, 1, p, root, ev->time);
        break;
    case GDK_TOUCH_UPDATE:
        self->sequence_update(ev->sequence, p, root, true);
        break;
    case GDK_TOUCH_END:
        self->sequence_end(ev->sequence, p, root, ev->time);
        break;
    case GDK_TOUCH_CANCEL:
        self->sequence_end(ev->sequence, p, root, ev->time, true);
        break;
    default:
        break;
    }
    return TRUE;
}

gboolean KeyboardWindow::on_enter(GtkWidget*, GdkEventCrossing*, gpointer data)
{
    static_cast<KeyboardWindow*>(data)->set_inactive(false);
    return FALSE;
}

gboolean KeyboardWindow::on_leave(GtkWidget*, GdkEventCrossing*, gpointer data)
{
    auto* self = static_cast<KeyboardWindow*>(data);
    self->start_inactive_timer();
    if (self->drag_handle_ == Handle::Nothing)
        self->set_cursor_for(Handle::Nothing);
    self->update_hover(nullptr);
    self->update_dwell(nullptr);
    return FALSE;
}

// ---------------------------------------------------------------------------
// input sequences
// ---------------------------------------------------------------------------

Key* KeyboardWindow::key_at(Point p) const
{
    LayoutRoot* layout = keyboard_.layout();
    if (!layout)
        return nullptr;
    return layout->key_at(p, keyboard_.active_layer_ids());
}

void KeyboardWindow::sequence_begin(GdkEventSequence* id, bool touch, int button, Point p, Point root, guint32 time)
{
    close_key_popup();
    stop_dwell();  // a press interrupts dwelling

    auto seq = std::make_unique<Sequence>();
    seq->id = id;
    seq->is_touch = touch;
    seq->button = button;
    seq->point = p;
    seq->root = root;
    seq->time = time;
    Sequence* s = seq.get();
    sequences_[id] = std::move(seq);
    current_sequence_ = s;

    set_inactive(false);
    if (touch_handles_active_) {
        if (auto h = touch_handle_at(p)) {
            touch_handles_timer_.stop();  // until released
            touch_handle_pressed_ = h;
            begin_drag(*h, root);
            current_sequence_ = nullptr;
            gtk_widget_queue_draw(window_);
            return;
        }
        show_touch_handles(false);  // tapped elsewhere
    }
    Key* key = key_at(p);
    OB_DEBUG(LOG, "sequence begin ", (touch ? "touch" : "pointer"), " at ", p.x, ",", p.y, " key=",
             key ? key->theme_id : std::string("-"));

    // handle resizing through the window frame
    if (!key && drag_handle_ == Handle::Nothing) {
        const Handle h = hit_test_frame(p);
        if (h != Handle::Nothing) {
            begin_drag(h, root);
            current_sequence_ = nullptr;
            return;
        }
    }

    // While scanning, the keyboard is a big switch (device "Default").
    // With a switch device, clicks don't press keys either (as Onboard).
    if (Scanner* scanner = keyboard_.scanner()) {
        s->scanner_switch = true;
        if (app_.settings().scanner_device_name == "Default")
            scanner->handle_button(touch ? 1 : button, true);
        current_sequence_ = nullptr;
        return;
    }

    // Emoji/symbol palettes scroll by dragging. On a character, wait a
    // moment whether this turns into scrolling before pressing the key.
    if (CharacterPalette* palette = keyboard_.palette_at(p)) {
        s->palette = palette;
        palette->drag_begin(p);
        if (!palette->is_drag_active()) {
            s->palette_timer.start_once(PALETTE_PRESS_DELAY, [this, id] {
                const auto it = sequences_.find(id);
                if (it == sequences_.end() || !it->second->palette)
                    return;
                Sequence& sq = *it->second;
                sq.palette->drag_cancel();
                sq.palette = nullptr;
                begin_key_press(sq, key_at(sq.point));
            });
        }
        current_sequence_ = nullptr;
        return;
    }

    begin_key_press(*s, key);
    current_sequence_ = nullptr;
}

void KeyboardWindow::begin_key_press(Sequence& seq, Key* key)
{
    Sequence* s = &seq;
    GdkEventSequence* id = seq.id;
    const guint32 time = seq.time;
    const bool touch = seq.is_touch;
    const int button = seq.button;
    current_sequence_ = s;
    s->active_key = key;
    s->initial_active_key = key;
    if (key) {
        gint dbl_ms = 400;
        g_object_get(gtk_widget_get_settings(window_), "gtk-double-click-time", &dbl_ms, nullptr);
        const bool double_click = last_click_key_ == key && time - last_click_time_ <= static_cast<guint32>(dbl_ms);
        s->event_type = double_click ? EventType::DoubleClick : EventType::Click;
        keyboard_.key_down(key, this, KeyEvent{button, s->event_type, touch});

        if (!double_click) {
            double delay = app_.settings().long_press_delay;
            if (key->id == "move")  // don't show touch handles too easily
                delay += 0.3;
            s->long_press_timer.start_once(delay, [this, id] {
                const auto it = sequences_.find(id);
                if (it == sequences_.end() || !it->second->active_key)
                    return;
                Sequence& sq = *it->second;
                const bool long_pressed = keyboard_.key_long_press(sq.active_key, this, sq.button);
                sq.cancel_key_action = long_pressed;  // don't generate the key stroke
            });
        }
        last_click_key_ = key;
        last_click_time_ = time;
    }
    current_sequence_ = nullptr;
}

bool KeyboardWindow::overcome_initial_key_resistance(const Sequence& s) const
{
    // Drag-select: enlarge the hit area of the initially pressed key to make
    // it harder to leave.
    if (s.active_key && s.active_key == s.initial_active_key) {
        const Rect r = s.active_key->canvas_border_rect();
        const double k = std::min(r.w, r.h) * DRAG_SELECT_INITIAL_KEY_ENLARGEMENT;
        if (r.inflate(k).contains(s.point))
            return false;
    }
    return true;
}

void KeyboardWindow::sequence_update(GdkEventSequence* id, Point p, Point root, bool buttons_down)
{
    const auto it = sequences_.find(id);
    if (it == sequences_.end()) {
        // pointer hovering without buttons pressed
        if (!id && !buttons_down) {
            if (drag_handle_ == Handle::Nothing) {
                Key* key = key_at(p);
                update_hover(key);
                update_dwell(key);
                set_cursor_for(key ? Handle::Nothing : hit_test_frame(p));
            }
        }
        else if (!id && drag_handle_ != Handle::Nothing) {
            update_drag(root);
        }
        return;
    }
    Sequence& s = *it->second;
    s.point = p;
    s.root = root;

    if (s.scanner_switch)
        return;  // the scanner got the press, it gets the release; no drag selection

    if (s.palette) {
        s.palette->drag_update(p);
        if (s.palette->is_drag_active()) {
            s.palette_timer.stop();  // scrolling, no key press
        }
        else if (!s.palette->is_drag_pending()) {
            // moved vertically: not a scroll after all, press the key now
            s.palette_timer.stop();
            s.palette = nullptr;
            begin_key_press(s, key_at(p));
            current_sequence_ = nullptr;
        }
        return;
    }

    // redirect to the long press popup for drag selection
    if (key_popup_) {
        key_popup_->redirect_sequence_update(root);
        return;
    }

    if (drag_handle_ != Handle::Nothing) {
        update_drag(root);
        s.long_press_timer.stop();
        return;
    }

    if (!buttons_down)
        return;

    // drag-select a new active key
    Key* hit_key = key_at(p);
    Key* active_key = s.active_key;
    if (active_key != hit_key) {
        if (overcome_initial_key_resistance(s) && (!active_key || !active_key->activated)) {
            s.long_press_timer.stop();
            s.active_key = hit_key;
            current_sequence_ = &s;
            const KeyEvent ev{s.button, s.event_type, s.is_touch};
            keyboard_.key_up(active_key, this, ev, false);
            keyboard_.key_down(hit_key, this, ev, false);
            current_sequence_ = nullptr;
        }
    }
}

void KeyboardWindow::sequence_end(GdkEventSequence* id, Point p, Point root, guint32 /*time*/, bool cancel)
{
    auto it = sequences_.find(id);
    if (it == sequences_.end()) {
        if (!id && drag_handle_ != Handle::Nothing)
            end_drag();
        return;
    }
    std::unique_ptr<Sequence> seq = std::move(it->second);
    sequences_.erase(it);
    start_inactive_timer();
    seq->point = p;
    seq->root = root;
    seq->long_press_timer.stop();

    if (seq->scanner_switch) {
        if (Scanner* scanner = keyboard_.scanner(); scanner && app_.settings().scanner_device_name == "Default")
            scanner->handle_button(seq->is_touch ? 1 : seq->button, false);
        return;
    }

    if (seq->palette) {
        seq->palette_timer.stop();
        if (seq->palette->is_drag_active() || cancel) {
            seq->palette->drag_end();  // keeps coasting
            return;
        }
        // a quick tap on a character: press it now, released below
        seq->palette->drag_cancel();
        seq->palette = nullptr;
        begin_key_press(*seq, key_at(p));
        current_sequence_ = nullptr;
        seq->long_press_timer.stop();
    }

    // end of a drag selection into the long press popup
    if (key_popup_ && key_popup_->got_motion()) {
        key_popup_->redirect_sequence_end(root);
    }

    if (seq->active_key) {
        current_sequence_ = seq.get();
        const KeyEvent ev{seq->button, seq->event_type, seq->is_touch};
        keyboard_.key_up(seq->active_key, this, ev, !(seq->cancel_key_action || cancel));
        current_sequence_ = nullptr;
    }

    if (drag_handle_ != Handle::Nothing && sequences_.empty())
        end_drag();
}

void KeyboardWindow::update_dwell(Key* key)
{
    if (dwell_key_ && dwell_key_ != key)
        stop_dwell();
    if (last_dwelled_key_ && last_dwelled_key_ != key)
        last_dwelled_key_ = nullptr;  // left the key: it may dwell again
    if (!key || dwell_key_ || key == last_dwelled_key_ || !key->sensitive || keyboard_.scanner() ||
        !sequences_.empty())
        return;
    const Settings& s = app_.settings();
    const ButtonController* bc = keyboard_.button_controller(key);
    double delay = 0.0;
    if (s.hover_click_enabled && !keyboard_.hover_click_global)
        delay = s.hover_click_delay;  // Wayland: hover click on the keyboard itself
    else if (bc && bc->can_dwell() && !(s.hover_click_enabled && keyboard_.hover_click_global))
        delay = DWELL_ACTIVATION_DELAY;  // e.g. turn hover click on
    if (delay <= 0.0)
        return;
    dwell_key_ = key;
    dwell_start_ = static_cast<double>(g_get_monotonic_time()) / 1e6;
    dwell_delay_ = std::max(0.2, delay);
    dwell_timer_.start(0.05, [this] {
        Key* k = dwell_key_;
        if (!k)
            return false;
        redraw({k}, false);
        const double t = static_cast<double>(g_get_monotonic_time()) / 1e6;
        if (t - dwell_start_ < dwell_delay_)
            return true;
        stop_dwell();
        last_dwelled_key_ = k;
        const KeyEvent ev{0, EventType::Dwell, false};
        keyboard_.key_down(k, this, ev);
        keyboard_.key_up(k, this, ev);
        return false;
    });
}

void KeyboardWindow::stop_dwell()
{
    if (!dwell_key_)
        return;
    Key* k = dwell_key_;
    dwell_key_ = nullptr;
    dwell_timer_.stop();
    redraw({k}, false);
}

void KeyboardWindow::draw_dwell_progress(cairo_t* cr)
{
    using std::numbers::pi;
    const Rect r = dwell_key_->canvas_rect();
    const double t = static_cast<double>(g_get_monotonic_time()) / 1e6;
    const double k = std::clamp((t - dwell_start_) / dwell_delay_, 0.0, 1.0);
    const double xc = r.x + r.w / 2, yc = r.y + r.h / 2;
    const double radius = std::min(r.w, r.h) / 2.0 * 0.8;
    Rgba c = dwell_key_->get_color("dwell-progress");
    if (c.a <= 0.0)
        c = Rgba{1.0, 0.0, 0.0, 0.75};
    cairo_save(cr);
    cairo_move_to(cr, xc, yc);
    cairo_arc(cr, xc, yc, radius, -pi / 2, -pi / 2 + k * 2 * pi);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a);
    cairo_fill(cr);
    cairo_restore(cr);
}

void KeyboardWindow::update_hover(Key* key)
{
    if (key == hover_key_)
        return;
    std::vector<Key*> changed;
    if (hover_key_) {
        hover_key_->hover = false;
        changed.push_back(hover_key_);
    }
    hover_key_ = key;
    if (key) {
        key->hover = true;
        changed.push_back(key);
    }
    redraw(changed);
}

// ---------------------------------------------------------------------------
// moving and resizing
// ---------------------------------------------------------------------------

Handle KeyboardWindow::hit_test_frame(Point p) const
{
    const Settings& s = app_.settings();
    if (s.window_decoration && !layer_shell_)
        return Handle::Nothing;
    const double w = canvas_rect_.w, h = canvas_rect_.h;
    const double band = std::max(frame_width(), static_cast<double>(HIT_FRAME_WIDTH));
    const double corner = band * 2.0;

    if (s.docking_enabled) {
        // docked: only the inner edge resizes the height
        if (s.docking_edge == DockingEdge::Bottom && p.y < band)
            return Handle::North;
        if (s.docking_edge == DockingEdge::Top && p.y > h - band)
            return Handle::South;
        return Handle::Nothing;
    }
    // Onboard's "Resize protection" handle choice: 0 none, 1 move only,
    // 2 corners, 3 corners and edges
    if (s.window_handles < 2)
        return Handle::Nothing;

    const bool left = p.x < band, right = p.x > w - band;
    const bool top = p.y < band, bottom = p.y > h - band;
    const bool left_c = p.x < corner, right_c = p.x > w - corner;
    const bool top_c = p.y < corner, bottom_c = p.y > h - corner;
    if ((top && left_c) || (left && top_c))
        return Handle::NorthWest;
    if ((top && right_c) || (right && top_c))
        return Handle::NorthEast;
    if ((bottom && left_c) || (left && bottom_c))
        return Handle::SouthWest;
    if ((bottom && right_c) || (right && bottom_c))
        return Handle::SouthEast;
    if (s.window_handles < 3)
        return Handle::Nothing;  // corners only
    if (top)
        return Handle::North;
    if (bottom)
        return Handle::South;
    if (left)
        return Handle::West;
    if (right)
        return Handle::East;
    return Handle::Nothing;
}

// ---------------------------------------------------------------------------
// touch handles (port of Onboard's TouchHandles.py): big move/resize handles
// for touch screens, shown by long-pressing the move key
// ---------------------------------------------------------------------------

namespace {

constexpr double TOUCH_HANDLE_HIDE_DELAY = 4.0;  // s
using std::numbers::pi;

double handle_angle(Handle h)
{
    switch (h) {
    case Handle::East: return 0.0;
    case Handle::South: return pi / 2.0;
    case Handle::West: return pi;
    case Handle::North: return 3.0 * pi / 2.0;
    case Handle::SouthEast: return pi / 4.0;
    case Handle::SouthWest: return 3.0 * pi / 4.0;
    case Handle::NorthWest: return 5.0 * pi / 4.0;
    case Handle::NorthEast: return 7.0 * pi / 4.0;
    default: return 0.0;
    }
}

bool is_edge(Handle h)
{
    return h == Handle::North || h == Handle::South || h == Handle::West || h == Handle::East;
}

}  // namespace

std::vector<Handle> KeyboardWindow::touch_handle_ids() const
{
    const Settings& s = app_.settings();
    if (s.docking_enabled)
        return {s.docking_edge == DockingEdge::Bottom ? Handle::North : Handle::South, Handle::Move};
    return {Handle::North, Handle::South, Handle::West, Handle::East, Handle::NorthWest,
            Handle::NorthEast, Handle::SouthWest, Handle::SouthEast, Handle::Move};
}

Rect KeyboardWindow::touch_handle_rect(Handle h) const
{
    // 5 mm on screen, at least 40 px, at most a third of the keyboard
    double size = 40.0;
    if (GdkMonitor* m = monitor_for_window(window_)) {
        GdkRectangle g;
        gdk_monitor_get_geometry(m, &g);
        const int mm = gdk_monitor_get_width_mm(m);
        if (mm >= 50)
            size = std::max(size, g.width / static_cast<double>(mm) * 5.0);
    }
    const Rect c = canvas_rect_;
    double w = std::min({size, c.w / 3.0, c.h / 3.0});
    double hh = w;
    if (h == Handle::Move) {
        const double d = std::min(c.w - 2.0 * w, c.h - 2.0 * w);
        w = std::min(w * 1.4, d);
        hh = w;
    }
    double x = c.x + (c.w - w) / 2.0, y = c.y + (c.h - hh) / 2.0;
    if (h == Handle::West || h == Handle::NorthWest || h == Handle::SouthWest)
        x = c.x;
    if (h == Handle::East || h == Handle::NorthEast || h == Handle::SouthEast)
        x = c.x + c.w - w;
    if (h == Handle::North || h == Handle::NorthWest || h == Handle::NorthEast)
        y = c.y;
    if (h == Handle::South || h == Handle::SouthWest || h == Handle::SouthEast)
        y = c.y + c.h - hh;
    return {x, y, w, hh};
}

std::optional<Handle> KeyboardWindow::touch_handle_at(Point p) const
{
    for (Handle h : touch_handle_ids()) {
        const Rect r = touch_handle_rect(h);
        const double radius = std::min(r.w, r.h) / 2.0 * 1.5;  // generous hit area
        const double dx = p.x - (r.x + r.w / 2.0), dy = p.y - (r.y + r.h / 2.0);
        if (dx * dx + dy * dy <= radius * radius)
            return h;
    }
    return std::nullopt;
}

void KeyboardWindow::show_touch_handles(bool show)
{
    touch_handles_timer_.stop();
    touch_handle_pressed_.reset();
    if (show && !can_move())
        return;
    touch_handles_active_ = show;
    if (show)
        touch_handles_timer_.start_once(TOUCH_HANDLE_HIDE_DELAY, [this] { show_touch_handles(false); });
    gtk_widget_queue_draw(window_);
}

void KeyboardWindow::draw_touch_handles(cairo_t* cr) const
{
    const bool docked = app_.settings().docking_enabled;
    for (Handle h : touch_handle_ids()) {
        Rect r = touch_handle_rect(h);
        const bool pressed = touch_handle_pressed_ == h;
        if (pressed)
            r = r.offset(1.0, 1.0);
        const double radius = std::min(r.w, r.h) / 2.0;
        const double xc = r.x + r.w / 2.0, yc = r.y + r.h / 2.0;
        const double angle = handle_angle(h);

        // handle body: round on the inside, square towards the window edge
        cairo_new_path(cr);
        if (is_edge(h)) {
            cairo_arc(cr, xc, yc, radius, angle + pi / 2.0, angle + 3.0 * pi / 2.0);
            cairo_line_to(cr, xc + radius * std::cos(angle) + radius * std::sin(angle),
                          yc + radius * std::sin(angle) - radius * std::cos(angle));
            cairo_line_to(cr, xc + radius * std::cos(angle) - radius * std::sin(angle),
                          yc + radius * std::sin(angle) + radius * std::cos(angle));
            cairo_close_path(cr);
        }
        else if (h != Handle::Move) {
            cairo_save(cr);
            cairo_translate(cr, xc, yc);
            cairo_rotate(cr, angle - pi / 4.0);  // drawn as the south east corner
            cairo_arc(cr, 0, 0, radius, pi, 1.5 * pi);
            cairo_line_to(cr, radius, -radius);
            cairo_line_to(cr, radius, radius);
            cairo_line_to(cr, -radius, radius);
            cairo_close_path(cr);
            cairo_restore(cr);
        }
        else {
            cairo_arc(cr, xc, yc, radius, 0, 2.0 * pi);
        }
        const double alpha = 0.45 * (pressed ? 1.5 : 1.0);
        if (touch_handle_prelight_ == h && !pressed)
            cairo_set_source_rgba(cr, 0.98, 0.53, 0.37, alpha);
        else
            cairo_set_source_rgba(cr, 0.78, 0.33, 0.17, alpha);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, radius / 15.0);
        cairo_stroke(cr);

        // arrows
        int arrows = 2;
        double a0 = angle;
        if (h == Handle::Move) {
            arrows = docked ? 2 : 4;  // docked: only up and down
            if (docked)
                a0 += pi / 2.0;
        }
        const double scale = radius / 2.0 / (h == Handle::Move ? 1.4 : 1.0) * 1.2;
        for (int i = 0; i < arrows; ++i) {
            cairo_save(cr);
            cairo_translate(cr, xc, yc);
            cairo_rotate(cr, a0 + i * 2.0 * pi / arrows);
            cairo_scale(cr, scale, scale);
            cairo_translate(cr, h == Handle::Move ? 0.9 : 0.30, 0);
            cairo_move_to(cr, 0.0, -0.5);
            cairo_line_to(cr, 0.5, 0.0);
            cairo_line_to(cr, 0.0, 0.5);
            cairo_close_path(cr);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.8);
            cairo_fill(cr);
            cairo_restore(cr);
        }
    }
}

void KeyboardWindow::set_cursor_for(Handle handle)
{
    GdkWindow* gw = gtk_widget_get_window(window_);
    if (!gw)
        return;
    const char* name = nullptr;
    switch (handle) {
    case Handle::North:
        name = "n-resize";
        break;
    case Handle::South:
        name = "s-resize";
        break;
    case Handle::West:
        name = "w-resize";
        break;
    case Handle::East:
        name = "e-resize";
        break;
    case Handle::NorthWest:
        name = "nw-resize";
        break;
    case Handle::NorthEast:
        name = "ne-resize";
        break;
    case Handle::SouthWest:
        name = "sw-resize";
        break;
    case Handle::SouthEast:
        name = "se-resize";
        break;
    case Handle::Move:
        name = "move";
        break;
    case Handle::Nothing:
        break;
    }
    GdkCursor* cursor = name ? gdk_cursor_new_from_name(gtk_widget_get_display(window_), name) : nullptr;
    gdk_window_set_cursor(gw, cursor);
    if (cursor)
        g_object_unref(cursor);
}

void KeyboardWindow::start_move_window()
{
    if (!can_move())
        return;
    if (current_sequence_)
        begin_drag(Handle::Move, current_sequence_->root);
}

void KeyboardWindow::stop_move_window()
{
    if (drag_handle_ == Handle::Move)
        end_drag();
}

void KeyboardWindow::begin_drag(Handle handle, Point root)
{
    drag_handle_ = handle;
    drag_start_root_ = root;
    drag_start_rect_ = current_rect_;
    if (app_.settings().docking_enabled) {
        // a tap or long press without motion must leave it where it is
        drag_start_rect_ = dock_rect();
        docked_drag_y_ = drag_start_rect_.y;
    }
    if (!layer_shell_) {
        // the actual window position, the WM may have moved it
        GtkWindow* w = GTK_WINDOW(window_);
        gtk_window_get_position(w, &drag_start_rect_.x, &drag_start_rect_.y);
        gtk_window_get_size(w, &drag_start_rect_.width, &drag_start_rect_.height);
    }
    set_cursor_for(handle);
}

void KeyboardWindow::update_drag(Point root)
{
    const int dx = static_cast<int>(std::lround(root.x - drag_start_root_.x));
    const int dy = static_cast<int>(std::lround(root.y - drag_start_root_.y));
    GdkRectangle r = drag_start_rect_;
    switch (drag_handle_) {
    case Handle::Move:
        r.x += dx;
        r.y += dy;
        break;
    case Handle::North:
    case Handle::NorthWest:
    case Handle::NorthEast:
        r.y += dy;
        r.height -= dy;
        break;
    case Handle::South:
    case Handle::SouthWest:
    case Handle::SouthEast:
        r.height += dy;
        break;
    default:
        break;
    }
    switch (drag_handle_) {
    case Handle::West:
    case Handle::NorthWest:
    case Handle::SouthWest:
        r.x += dx;
        r.width -= dx;
        break;
    case Handle::East:
    case Handle::NorthEast:
    case Handle::SouthEast:
        r.width += dx;
        break;
    default:
        break;
    }
    // enforce minimum sizes without moving the opposite edge
    if (r.width < MIN_WIDTH) {
        if (r.x != drag_start_rect_.x)
            r.x -= MIN_WIDTH - r.width;
        r.width = MIN_WIDTH;
    }
    if (r.height < MIN_HEIGHT) {
        if (r.y != drag_start_rect_.y)
            r.y -= MIN_HEIGHT - r.height;
        r.height = MIN_HEIGHT;
    }
    if (app_.settings().docking_enabled) {
        if (drag_handle_ == Handle::Move) {
            move_docked(drag_start_rect_.y + dy);  // x stays locked, as in Onboard
            return;
        }
        app_.settings().dock_height = r.height;
        r = dock_rect();
    }
    move_resize(r);
}

void KeyboardWindow::end_drag()
{
    if (drag_handle_ == Handle::Nothing)
        return;
    if (touch_handles_active_) {
        touch_handle_pressed_.reset();
        touch_handles_timer_.start_once(TOUCH_HANDLE_HIDE_DELAY, [this] { show_touch_handles(false); });
        gtk_widget_queue_draw(window_);
    }
    if (drag_handle_ == Handle::Move && app_.settings().docking_enabled) {
        drag_handle_ = Handle::Nothing;
        set_cursor_for(Handle::Nothing);
        end_docked_move();
        return;
    }
    save_geometry();
    update_struts();
    drag_handle_ = Handle::Nothing;
    set_cursor_for(Handle::Nothing);
}

GdkPoint KeyboardWindow::window_origin() const
{
    if (!layer_shell_) {
        GdkPoint o{current_rect_.x, current_rect_.y};
        if (GdkWindow* gw = gtk_widget_get_window(window_))
            gdk_window_get_origin(gw, &o.x, &o.y);
        return o;
    }
    // Layer surfaces are placed through anchors and margins; GTK 3 doesn't
    // know their position, so use the rectangle we asked for.
    if (app_.settings().docking_enabled && drag_handle_ != Handle::Move) {
        const GdkRectangle d = dock_rect();
        return {d.x, d.y};
    }
    return {current_rect_.x, current_rect_.y};
}

std::optional<GdkRectangle> KeyboardWindow::visible_root_rect() const
{
    if (!visible_ || !gtk_widget_get_mapped(window_))
        return std::nullopt;
    const GdkPoint o = window_origin();
    return GdkRectangle{o.x, o.y, gtk_widget_get_allocated_width(window_), gtk_widget_get_allocated_height(window_)};
}

Point KeyboardWindow::to_root(double x, double y, double x_root, double y_root) const
{
    if (!layer_shell_)
        return {x_root, y_root};
    // GTK 3 reports surface-local "root" coordinates for layer surfaces.
    const GdkPoint o = window_origin();
    return {x + o.x, y + o.y};
}

GdkRectangle KeyboardWindow::key_root_rect(const Key& key) const
{
    const Rect r = key.canvas_border_rect();
    const GdkPoint o = window_origin();
    return {o.x + static_cast<int>(r.x), o.y + static_cast<int>(r.y), static_cast<int>(r.w), static_cast<int>(r.h)};
}

// ---------------------------------------------------------------------------
// popups and dialogs
// ---------------------------------------------------------------------------

void KeyboardWindow::close_key_popup()
{
    popup_close_timer_.stop();
    if (key_popup_) {
        keyboard_.deregister_view(key_popup_.get());
        key_popup_.reset();
    }
}

void KeyboardWindow::close_key_popup_later(double delay)
{
    popup_close_timer_.start_once(delay, [this] { close_key_popup(); });
}

void KeyboardWindow::show_popup_layout(Key& key, LayoutItem& layout)
{
    close_key_popup();
    key_popup_ = KeyPopup::create_for_sublayout(app_, *this, key, layout);
    if (key_popup_)
        key_popup_->show_at(key_root_rect(key));
}

void KeyboardWindow::show_popup_alternative_chars(Key& key, const std::vector<std::string>& chars)
{
    close_key_popup();
    key_popup_ = KeyPopup::create_for_alternatives(app_, *this, key, chars);
    if (key_popup_)
        key_popup_->show_at(key_root_rect(key));
}

void KeyboardWindow::show_language_menu(Key& key, const std::vector<std::string>& languages,
                                        const std::vector<std::string>& recent, const std::string& active,
                                        std::function<void(const std::string&)> on_select,
                                        std::function<void()> on_closed)
{
    struct MenuData {
        std::function<void(const std::string&)> on_select;
        std::function<void()> on_closed;
    };
    auto* data = new MenuData{std::move(on_select), std::move(on_closed)};
    GtkWidget* menu = gtk_menu_new();
    auto add_item = [&](GtkWidget* shell, const std::string& label, const std::string& lang_id, bool checked) {
        GtkWidget* item = gtk_check_menu_item_new_with_label(label.c_str());
        gtk_check_menu_item_set_draw_as_radio(GTK_CHECK_MENU_ITEM(item), TRUE);
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), checked);
        g_object_set_data_full(G_OBJECT(item), "lang-id", g_strdup(lang_id.c_str()), g_free);
        g_signal_connect(item, "activate", G_CALLBACK(+[](GtkMenuItem* mi, gpointer d) {
                             auto* md = static_cast<MenuData*>(d);
                             const char* id = static_cast<const char*>(g_object_get_data(G_OBJECT(mi), "lang-id"));
                             if (md->on_select)
                                 md->on_select(id ? id : "");
                         }),
                         data);
        gtk_menu_shell_append(GTK_MENU_SHELL(shell), item);
    };
    // recently used languages first, all of them in a submenu (as Onboard)
    std::vector<std::string> top;
    for (const std::string& lang : recent)
        if (std::find(languages.begin(), languages.end(), lang) != languages.end() &&
            std::find(top.begin(), top.end(), lang) == top.end())
            top.push_back(lang);
    if (!active.empty() && std::find(top.begin(), top.end(), active) == top.end())
        top.insert(top.begin(), active);
    for (const std::string& lang : top)
        add_item(menu, language_display_name(lang), lang, lang == active);
    if (!top.empty())
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    GtkWidget* other = gtk_menu_item_new_with_label(g_dgettext("onboard", "Other Languages"));
    GtkWidget* submenu = gtk_menu_new();
    for (const std::string& lang : languages)
        add_item(submenu, language_display_name(lang), lang, lang == active);
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(other), submenu);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), other);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    add_item(menu,
             std::string(g_dgettext("onboard", "System Default")) + " (" +
                 language_display_name(system_default_language()) + ")",
             "", active.empty());
    gtk_widget_show_all(menu);
    g_signal_connect(menu, "deactivate", G_CALLBACK(+[](GtkMenuShell* m, gpointer d) {
                         auto* md = static_cast<MenuData*>(d);
                         if (md->on_closed)
                             md->on_closed();
                         // the activate signal comes after deactivate: free later
                         g_idle_add(+[](gpointer w) {
                             gtk_widget_destroy(GTK_WIDGET(w));
                             return G_SOURCE_REMOVE;
                         }, m);
                     }),
                     data);
    g_signal_connect_swapped(menu, "destroy", G_CALLBACK(+[](gpointer d) { delete static_cast<MenuData*>(d); }),
                             data);
    gtk_menu_attach_to_widget(GTK_MENU(menu), window_, nullptr);
    const Rect r = key.canvas_border_rect();
    const GdkRectangle rect{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.w),
                            static_cast<int>(r.h)};
    gtk_menu_popup_at_rect(GTK_MENU(menu), gtk_widget_get_window(window_), &rect, GDK_GRAVITY_NORTH_WEST,
                           GDK_GRAVITY_SOUTH_WEST, nullptr);
}

void KeyboardWindow::show_touch_feedback(Key& key)
{
    if (!touch_feedback_)
        touch_feedback_ = std::make_unique<TouchFeedbackPopup>(app_);
    touch_feedback_->show(key, key_root_rect(key));
}

void KeyboardWindow::hide_touch_feedback(Key* key)
{
    if (touch_feedback_)
        touch_feedback_->hide(key);
}

void KeyboardWindow::show_settings() { app_.show_settings(); }

void KeyboardWindow::edit_snippet(int /*snippet_id*/) { app_.show_settings(); }

void KeyboardWindow::quit() { app_.quit(); }

}  // namespace onboard
