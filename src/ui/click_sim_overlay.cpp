// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "click_sim_overlay.hpp"

#include "application.hpp"
#include "core/log.hpp"
#include "core/timer.hpp"
#include "keyboard_window.hpp"
#include "platform/click_sim.hpp"
#include "window_utils.hpp"

#include <gtk/gtk.h>
#ifdef ONBOARD_HAVE_LAYER_SHELL
#include <gtk-layer-shell/gtk-layer-shell.h>
#endif

#include <unistd.h>

#include <cmath>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

namespace onboard {

#if defined(ONBOARD_HAVE_LAYER_SHELL) && defined(ONBOARD_HAVE_UINPUT)

namespace {

constexpr std::string_view LOG = "ClickSimOverlay";
constexpr double MAX_ARMED_DURATION = 15.0;  // s, like Onboard's grab limit
constexpr double UNMAP_DELAY = 0.08;         // s, let the compositor drop the overlay
constexpr double STEP_DELAY = 0.02;          // s between injected events
constexpr int DRAG_STEPS = 10;

class ClickSimOverlay final : public ClickSimulator {
public:
    explicit ClickSimOverlay(Application& app) : app_(app) {}
    ~ClickSimOverlay() override
    {
        destroy_overlays();
        if (button_held_ && pointer_)
            pointer_->button(held_button_, false);
    }

    const char* name() const override { return "layer-shell overlay + uinput pointer"; }
    bool supports(int, ClickType) const override { return true; }
    int button() const override { return button_; }
    ClickType click_type() const override { return type_; }

    void map_primary_click(int button, ClickType type) override
    {
        disarm();
        if (button == PRIMARY_BUTTON && type == ClickType::Single)
            return;
        if (!ensure_pointer())
            return;
        button_ = button;
        type_ = type;
        drag_start_.reset();
        show_overlays();
        timeout_.start_once(MAX_ARMED_DURATION, [this] {
            OB_INFO(LOG, "click mapping timed out");
            finish();
        });
    }

private:
    struct Overlay {
        GtkWidget* window = nullptr;
        GdkRectangle monitor{};
    };

    /// Screen layout bounding box; the virtual pointer's axes span it.
    static GdkRectangle layout_box()
    {
        GdkDisplay* display = gdk_display_get_default();
        GdkRectangle box{0, 0, 0, 0};
        for (int i = 0; i < gdk_display_get_n_monitors(display); ++i) {
            GdkRectangle g;
            gdk_monitor_get_geometry(gdk_display_get_monitor(display, i), &g);
            gdk_rectangle_union(i ? &box : &g, &g, &box);
        }
        return box;
    }

    bool ensure_pointer()
    {
        const GdkRectangle box = layout_box();
        if (pointer_ && box.width == box_.width && box.height == box_.height && box.x == box_.x && box.y == box_.y)
            return true;
        pointer_.reset();
        box_ = box;
        pointer_ = create_uinput_pointer(box.width, box.height);
        if (!pointer_)
            OB_WARN(LOG, "no virtual pointer, click helpers unavailable");
        return pointer_ != nullptr;
    }

    void show_overlays()
    {
        GdkDisplay* display = gdk_display_get_default();
        for (int i = 0; i < gdk_display_get_n_monitors(display); ++i) {
            GdkMonitor* monitor = gdk_display_get_monitor(display, i);
            Overlay o;
            gdk_monitor_get_geometry(monitor, &o.monitor);
            o.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
            GtkWindow* w = GTK_WINDOW(o.window);
            set_rgba_visual(o.window);
            gtk_widget_set_app_paintable(o.window, TRUE);
            gtk_layer_init_for_window(w);
            gtk_layer_set_layer(w, GTK_LAYER_SHELL_LAYER_OVERLAY);
            gtk_layer_set_namespace(w, "onboard-click");
            gtk_layer_set_keyboard_mode(w, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
            gtk_layer_set_monitor(w, monitor);
            for (auto edge : {GTK_LAYER_SHELL_EDGE_LEFT, GTK_LAYER_SHELL_EDGE_RIGHT, GTK_LAYER_SHELL_EDGE_TOP,
                              GTK_LAYER_SHELL_EDGE_BOTTOM})
                gtk_layer_set_anchor(w, edge, TRUE);
            gtk_layer_set_exclusive_zone(w, -1);
            gtk_widget_add_events(o.window, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_TOUCH_MASK);
            g_signal_connect(o.window, "draw", G_CALLBACK(on_draw), nullptr);
            g_signal_connect(o.window, "realize", G_CALLBACK(on_realize), this);
            g_signal_connect(o.window, "size-allocate", G_CALLBACK(on_size_allocate), this);
            g_signal_connect(o.window, "button-press-event", G_CALLBACK(on_button), this);
            g_signal_connect(o.window, "button-release-event", G_CALLBACK(on_button), this);
            g_signal_connect(o.window, "touch-event", G_CALLBACK(on_touch), this);
            overlays_.push_back(o);
            gtk_widget_show(o.window);
        }
    }

    void hide_overlays()
    {
        for (const Overlay& o : overlays_)
            gtk_widget_hide(o.window);
    }

    void destroy_overlays()
    {
        for (const Overlay& o : overlays_) {
            g_signal_handlers_disconnect_by_data(o.window, this);
            gtk_widget_destroy(o.window);
        }
        overlays_.clear();
    }

    /// Leave the keyboard clickable: it's below the overlay layer.
    void update_input_region(const Overlay& o)
    {
        const int w = gtk_widget_get_allocated_width(o.window);
        const int h = gtk_widget_get_allocated_height(o.window);
        const cairo_rectangle_int_t all{0, 0, w, h};
        cairo_region_t* region = cairo_region_create_rectangle(&all);
        if (KeyboardWindow* kw = app_.keyboard_window()) {
            if (auto r = kw->visible_root_rect()) {
                const cairo_rectangle_int_t kr{r->x - o.monitor.x, r->y - o.monitor.y, r->width, r->height};
                cairo_region_subtract_rectangle(region, &kr);
            }
        }
        gtk_widget_input_shape_combine_region(o.window, region);
        cairo_region_destroy(region);
    }

    const Overlay* overlay_of(GtkWidget* widget) const
    {
        for (const Overlay& o : overlays_)
            if (o.window == widget)
                return &o;
        return nullptr;
    }

    void on_press_release(GtkWidget* widget, double x, double y, bool press)
    {
        const Overlay* o = overlay_of(widget);
        if (!o || press)
            return;
        const Point p{x + o->monitor.x, y + o->monitor.y};
        if (type_ == ClickType::Drag && !drag_start_) {
            drag_start_ = p;  // first tap: press position; wait for the release position
            return;
        }
        // Get the overlay out of the way, then click whatever is below.
        hide_overlays();
        timeout_.stop();
        const int button = button_;
        const ClickType type = type_;
        const std::optional<Point> start = drag_start_;
        steps_.clear();
        steps_.push_back([this] { destroy_overlays(); });
        if (type == ClickType::Drag && start) {
            add_move(*start);
            add_button(button, true);
            for (int i = 1; i <= DRAG_STEPS; ++i) {
                const double t = static_cast<double>(i) / DRAG_STEPS;
                add_move({start->x + (p.x - start->x) * t, start->y + (p.y - start->y) * t});
            }
            add_button(button, false);
        }
        else {
            add_move(p);
            const int clicks = type == ClickType::Double ? 2 : 1;
            for (int i = 0; i < clicks; ++i) {
                add_button(button, true);
                add_button(button, false);
            }
        }
        steps_.push_back([this] { finish(); });
        run_steps(UNMAP_DELAY);
    }

    void add_move(Point p)
    {
        const int x = static_cast<int>(std::lround(p.x)) - box_.x;
        const int y = static_cast<int>(std::lround(p.y)) - box_.y;
        steps_.push_back([this, x, y] { pointer_->move_to(x, y); });
    }

    void add_button(int button, bool press)
    {
        steps_.push_back([this, button, press] {
            pointer_->button(button, press);
            button_held_ = press;
            held_button_ = button;
        });
    }

    void run_steps(double initial_delay)
    {
        step_timer_.start_once(initial_delay, [this] {
            step_timer_.start(STEP_DELAY, [this] {
                if (steps_.empty())
                    return false;
                auto step = std::move(steps_.front());
                steps_.pop_front();
                step();  // may finish() and clear everything
                return !steps_.empty();
            });
        });
    }

    void disarm()
    {
        timeout_.stop();
        step_timer_.stop();
        steps_.clear();
        destroy_overlays();
        if (button_held_ && pointer_)
            pointer_->button(held_button_, false);
        button_held_ = false;
        drag_start_.reset();
        button_ = PRIMARY_BUTTON;
        type_ = ClickType::Single;
    }

    void finish()
    {
        disarm();
        if (on_done)
            on_done();
    }

    static gboolean on_draw(GtkWidget*, cairo_t* cr, gpointer)
    {
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(cr, 0, 0, 0, 0);
        cairo_paint(cr);
        return TRUE;
    }

    static void on_realize(GtkWidget* widget, gpointer)
    {
        GdkWindow* gw = gtk_widget_get_window(widget);
        GdkCursor* cursor = gdk_cursor_new_from_name(gdk_window_get_display(gw), "crosshair");
        gdk_window_set_cursor(gw, cursor);
        if (cursor)
            g_object_unref(cursor);
    }

    static void on_size_allocate(GtkWidget* widget, GdkRectangle*, gpointer data)
    {
        auto* self = static_cast<ClickSimOverlay*>(data);
        if (const Overlay* o = self->overlay_of(widget))
            self->update_input_region(*o);
    }

    static gboolean on_button(GtkWidget* widget, GdkEventButton* ev, gpointer data)
    {
        if (gdk_event_get_pointer_emulated(reinterpret_cast<GdkEvent*>(ev)))
            return TRUE;  // handled as touch
        if (ev->button == 1 && (ev->type == GDK_BUTTON_PRESS || ev->type == GDK_BUTTON_RELEASE))
            static_cast<ClickSimOverlay*>(data)->on_press_release(widget, ev->x, ev->y,
                                                                  ev->type == GDK_BUTTON_PRESS);
        return TRUE;
    }

    static gboolean on_touch(GtkWidget* widget, GdkEventTouch* ev, gpointer data)
    {
        if (ev->type == GDK_TOUCH_BEGIN || ev->type == GDK_TOUCH_END)
            static_cast<ClickSimOverlay*>(data)->on_press_release(widget, ev->x, ev->y, ev->type == GDK_TOUCH_BEGIN);
        return TRUE;
    }

    Application& app_;
    std::vector<Overlay> overlays_;
    std::unique_ptr<PointerInjector> pointer_;
    GdkRectangle box_{0, 0, 0, 0};
    int button_ = PRIMARY_BUTTON;
    ClickType type_ = ClickType::Single;
    std::optional<Point> drag_start_;
    bool button_held_ = false;
    int held_button_ = PRIMARY_BUTTON;
    std::deque<std::function<void()>> steps_;
    Timer timeout_;
    Timer step_timer_;
};

}  // namespace

std::unique_ptr<ClickSimulator> create_click_simulator_overlay(Application& app)
{
    if (!app.use_layer_shell())
        return nullptr;
    // The virtual pointer is created on first use; check access up front.
    if (access("/dev/uinput", W_OK) != 0) {
        OB_INFO(LOG, "/dev/uinput not writable, click helpers unavailable");
        return nullptr;
    }
    return std::make_unique<ClickSimOverlay>(app);
}

#else

std::unique_ptr<ClickSimulator> create_click_simulator_overlay(Application&) { return nullptr; }

#endif

}  // namespace onboard
