// Copyright © 2012-2014 Onboard developers (Gerd Kohlberger)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scanner_dialog.hpp"

#include "application.hpp"
#include "core/log.hpp"
#include "core/scanner.hpp"
#include "platform/switch_device.hpp"

#include <memory>
#include <string>
#include <vector>

namespace onboard {

namespace {

constexpr std::string_view LOG = "ScannerDialog";
const char* tr(const char* s) { return g_dgettext("onboard", s); }

enum MapCol { COL_NAME, COL_ACTION, COL_BUTTON, COL_KEY, COL_VISIBLE, COL_WEIGHT };
enum DevCol { DEV_ICON, DEV_NAME, DEV_POINTER, DEV_ID };

const char* action_name(ScanAction a)
{
    switch (a) {
    case ScanAction::Step: return tr("Step");
    case ScanAction::Left: return tr("Left");
    case ScanAction::Right: return tr("Right");
    case ScanAction::Up: return tr("Up");
    case ScanAction::Down: return tr("Down");
    case ScanAction::Activate: return tr("Activate");
    default: return "";
    }
}

class ScannerDialog;
using DoubleData = std::pair<ScannerDialog*, double Settings::*>;
using IntData = std::pair<ScannerDialog*, int Settings::*>;
using BoolData = std::pair<ScannerDialog*, bool Settings::*>;

class ScannerDialog {
public:
    ScannerDialog(Application& app, GtkBuilder* builder) : app_(app), builder_(builder) {}

    GtkWidget* w(const char* id) const
    {
        GObject* o = gtk_builder_get_object(builder_, id);
        return o && GTK_IS_WIDGET(o) ? GTK_WIDGET(o) : nullptr;
    }

    void init()
    {
        Settings& s = app_.settings();
        // scan mode
        if (GtkWidget* combo = w("scan_mode_combo")) {
            gtk_combo_box_set_active(GTK_COMBO_BOX(combo), static_cast<int>(scan_mode_from_string(s.scanner_mode)));
            g_signal_connect(combo, "changed", G_CALLBACK(+[](GtkComboBox* c, gpointer d) {
                                 auto* self = static_cast<ScannerDialog*>(d);
                                 self->stop_capture();  // its action may not exist in the new mode
                                 const int mode = gtk_combo_box_get_active(c);
                                 self->app_.settings().scanner_mode = to_string(static_cast<ScanMode>(mode));
                                 self->update_mode_page();
                                 self->update_mapping();
                                 self->changed();
                             }),
                             this);
        }
        update_mode_page();

        spin("step_interval", &Settings::scanner_interval);
        spin("backtrack_interval", &Settings::scanner_interval);
        spin("forward_interval", &Settings::scanner_interval_fast);
        spin_int("backtrack_steps", &Settings::scanner_backtrack);
        spin_int("cycles", &Settings::scanner_cycles);
        spin_int("cycles_overscan", &Settings::scanner_cycles);
        spin_int("cycles_stepscan", &Settings::scanner_cycles);
        check("user_scan", &Settings::scanner_user_scan);
        check("alternate", &Settings::scanner_alternate);
        check("device_detach", &Settings::scanner_device_detach);

        init_devices();
        init_mapping();
    }

    void changed() { app_.apply_settings(); }

private:
    void update_mode_page()
    {
        if (GtkWidget* nb = w("scan_mode_notebook"))
            gtk_notebook_set_current_page(GTK_NOTEBOOK(nb),
                                          static_cast<int>(scan_mode_from_string(app_.settings().scanner_mode)));
    }

    void spin(const char* id, double Settings::*member)
    {
        GtkWidget* sb = w(id);
        if (!sb)
            return;
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(sb), app_.settings().*member);
        auto* data = new DoubleData(this, member);
        g_signal_connect_data(sb, "value-changed", G_CALLBACK(+[](GtkSpinButton* b, gpointer d) {
                                  auto* p = static_cast<DoubleData*>(d);
                                  p->first->app_.settings().*(p->second) = gtk_spin_button_get_value(b);
                                  p->first->sync_spins();
                                  p->first->changed();
                              }),
                              data, +[](gpointer d, GClosure*) {
                                  delete static_cast<DoubleData*>(d);
                              },
                              GConnectFlags{});
    }

    void spin_int(const char* id, int Settings::*member)
    {
        GtkWidget* sb = w(id);
        if (!sb)
            return;
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(sb), app_.settings().*member);
        auto* data = new IntData(this, member);
        g_signal_connect_data(sb, "value-changed", G_CALLBACK(+[](GtkSpinButton* b, gpointer d) {
                                  auto* p = static_cast<IntData*>(d);
                                  p->first->app_.settings().*(p->second) = gtk_spin_button_get_value_as_int(b);
                                  p->first->sync_spins();
                                  p->first->changed();
                              }),
                              data, +[](gpointer d, GClosure*) {
                                  delete static_cast<IntData*>(d);
                              },
                              GConnectFlags{});
    }

    void check(const char* id, bool Settings::*member)
    {
        GtkWidget* cb = w(id);
        if (!cb)
            return;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(cb), app_.settings().*member);
        auto* data = new BoolData(this, member);
        g_signal_connect_data(cb, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer d) {
                                  auto* p = static_cast<BoolData*>(d);
                                  p->first->app_.settings().*(p->second) = gtk_toggle_button_get_active(b);
                                  p->first->changed();
                              }),
                              data, +[](gpointer d, GClosure*) {
                                  delete static_cast<BoolData*>(d);
                              },
                              GConnectFlags{});
    }

    /// Several spin buttons show the same setting (cycles, interval).
    void sync_spins()
    {
        if (syncing_)
            return;
        syncing_ = true;
        const Settings& s = app_.settings();
        for (const char* id : {"step_interval", "backtrack_interval"})
            if (GtkWidget* sb = w(id))
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(sb), s.scanner_interval);
        for (const char* id : {"cycles", "cycles_overscan", "cycles_stepscan"})
            if (GtkWidget* sb = w(id))
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(sb), s.scanner_cycles);
        syncing_ = false;
    }

    // --- devices --------------------------------------------------------------

    void init_devices()
    {
        GtkWidget* combo = w("input_device_combo");
        if (!combo)
            return;
        const Settings& s = app_.settings();
        GtkListStore* store = gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN, G_TYPE_STRING);
        auto add = [&](const char* icon, const std::string& name, bool buttons, const std::string& id) {
            GtkTreeIter it;
            gtk_list_store_append(store, &it);
            gtk_list_store_set(store, &it, DEV_ICON, icon, DEV_NAME, name.c_str(), DEV_POINTER, buttons, DEV_ID,
                               id.c_str(), -1);
        };
        add("input-mouse", "Default", true, "Default");
        const auto devices = list_input_devices();
        bool selected_found = s.scanner_device_name == "Default";
        for (const auto& d : devices)
            if (d.has_buttons)
                add(d.is_mouse ? "input-mouse" : "input-gaming", d.id, true, d.id);
        for (const auto& d : devices)
            if (!d.has_buttons)
                add("input-keyboard", d.id, false, d.id);
        for (const auto& d : devices)
            selected_found = selected_found || d.id == s.scanner_device_name || d.name == s.scanner_device_name;
        if (!selected_found) {
            // keep showing the chosen switch while it's unplugged
            const bool buttons = !s.scanner_device_button_map.empty() || s.scanner_device_key_map.empty();
            add("dialog-warning", s.scanner_device_name + " " + tr("(not connected)"), buttons,
                s.scanner_device_name);
        }
        gtk_combo_box_set_model(GTK_COMBO_BOX(combo), GTK_TREE_MODEL(store));
        g_object_unref(store);
        if (GObject* r = gtk_builder_get_object(builder_, "input_device_icon_renderer"))
            gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(combo), GTK_CELL_RENDERER(r), "icon-name", DEV_ICON,
                                           nullptr);
        if (GObject* r = gtk_builder_get_object(builder_, "input_device_text_renderer"))
            gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(combo), GTK_CELL_RENDERER(r), "text", DEV_NAME, nullptr);
        gtk_combo_box_set_id_column(GTK_COMBO_BOX(combo), DEV_ID);
        if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), s.scanner_device_name.c_str())) {
            // a name from older settings
            for (const auto& d : devices)
                if (d.name == s.scanner_device_name && gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), d.id.c_str()))
                    break;
        }
        update_pointer_selected();
        g_signal_connect(combo, "changed", G_CALLBACK(+[](GtkComboBox* c, gpointer d) {
                             auto* self = static_cast<ScannerDialog*>(d);
                             if (const gchar* id = gtk_combo_box_get_active_id(c)) {
                                 self->stop_capture();
                                 Settings& s = self->app_.settings();
                                 s.scanner_device_name = id;
                                 s.scanner_device_detach = false;
                                 if (GtkWidget* cb = self->w("device_detach"))
                                     gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(cb), FALSE);
                                 self->update_pointer_selected();
                                 self->update_mapping();
                                 self->changed();
                             }
                         }),
                         this);
        // readable devices only, else say what's missing
        for (const auto& d : devices)
            if (!d.readable) {
                gtk_widget_set_tooltip_text(
                    combo, tr("Switch devices other than \"Default\" need access to /dev/input: "
                              "add the user to the group \"input\" and log in again."));
                break;
            }
    }

    void update_pointer_selected()
    {
        GtkWidget* combo = w("input_device_combo");
        GtkTreeIter it;
        pointer_selected_ = true;
        if (combo && gtk_combo_box_get_active_iter(GTK_COMBO_BOX(combo), &it)) {
            gboolean pointer = TRUE;
            gtk_tree_model_get(gtk_combo_box_get_model(GTK_COMBO_BOX(combo)), &it, DEV_POINTER, &pointer, -1);
            pointer_selected_ = pointer;
        }
        if (GtkWidget* cb = w("device_detach"))
            gtk_widget_set_sensitive(cb, app_.settings().scanner_device_name != "Default");
    }

    bool default_device() const { return app_.settings().scanner_device_name == "Default"; }

    // --- mapping --------------------------------------------------------------------

    void init_mapping()
    {
        GtkWidget* view = w("device_mapping");
        GObject* column = gtk_builder_get_object(builder_, "column_mapping");
        if (!view || !column)
            return;
        renderer_ = gtk_cell_renderer_text_new();
        gtk_tree_view_column_pack_start(GTK_TREE_VIEW_COLUMN(column), renderer_, TRUE);
        gtk_tree_view_column_set_cell_data_func(
            GTK_TREE_VIEW_COLUMN(column), renderer_,
            +[](GtkTreeViewColumn*, GtkCellRenderer* r, GtkTreeModel* m, GtkTreeIter* it, gpointer d) {
                auto* self = static_cast<ScannerDialog*>(d);
                gint action = -1, button = 0, key = 0;
                gboolean visible = FALSE;
                gtk_tree_model_get(m, it, COL_ACTION, &action, COL_BUTTON, &button, COL_KEY, &key, COL_VISIBLE,
                                   &visible, -1);
                std::string text;
                if (self->capturing_ && action == self->capture_action_)
                    text = tr("Press a switch...");
                else if (self->pointer_selected_ && button)
                    text = std::string(tr("Button")) + " " + std::to_string(button);
                else if (!self->pointer_selected_ && key)
                    text = self->key_name(key);
                else if (visible)
                    text = tr("Disabled");
                g_object_set(r, "text", text.c_str(), "visible", visible, nullptr);
            },
            this, nullptr);
        g_signal_connect(view, "row-activated",
                         G_CALLBACK(+[](GtkTreeView* v, GtkTreePath* path, GtkTreeViewColumn*, gpointer d) {
                             auto* self = static_cast<ScannerDialog*>(d);
                             GtkTreeModel* m = gtk_tree_view_get_model(v);
                             GtkTreeIter it;
                             gint action = -1;
                             if (gtk_tree_model_get_iter(m, &it, path)) {
                                 gtk_tree_model_get(m, &it, COL_ACTION, &action, -1);
                                 if (action >= 0)
                                     self->start_capture(action);
                             }
                         }),
                         this);
        // captured switches: pointer buttons on the list, keys while it has the focus
        gtk_widget_add_events(view, GDK_BUTTON_PRESS_MASK | GDK_KEY_PRESS_MASK);
        g_signal_connect(view, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
                             auto* self = static_cast<ScannerDialog*>(d);
                             if (!self->capturing_ || ev->type != GDK_BUTTON_PRESS)
                                 return FALSE;
                             // a switch device's presses come from the device itself
                             if (self->default_device())
                                 self->captured(static_cast<int>(ev->button), true);
                             return TRUE;
                         }),
                         this);
        g_signal_connect(view, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventKey* ev, gpointer d) -> gboolean {
                             auto* self = static_cast<ScannerDialog*>(d);
                             if (!self->capturing_)
                                 return FALSE;
                             if (ev->keyval == GDK_KEY_Escape) {
                                 self->stop_capture();
                             }
                             else if (ev->keyval == GDK_KEY_BackSpace) {
                                 self->clear_mapping(self->capture_action_);
                                 self->stop_capture();
                             }
                             else if (self->default_device() && !self->pointer_selected_) {
                                 self->captured(ev->hardware_keycode, false);
                             }
                             return TRUE;
                         }),
                         this);
        update_mapping();
    }

    std::string key_name(int keycode) const
    {
        guint keyval = 0;
        GdkKeymap* km = gdk_keymap_get_for_display(gdk_display_get_default());
        if (gdk_keymap_translate_keyboard_state(km, static_cast<guint>(keycode), GdkModifierType(0), 0, &keyval,
                                                nullptr, nullptr, nullptr))
            if (const gchar* name = gdk_keyval_name(keyval))
                return name;
        return std::string(tr("Key")) + " " + std::to_string(keycode);
    }

    void update_mapping()
    {
        GtkWidget* view = w("device_mapping");
        GObject* model = gtk_builder_get_object(builder_, "device_mapping_model");
        if (!view || !model)
            return;
        GtkTreeStore* store = GTK_TREE_STORE(model);
        gtk_tree_store_clear(store);
        GtkTreeIter parent;
        gtk_tree_store_append(store, &parent, nullptr);
        gtk_tree_store_set(store, &parent, COL_NAME, tr("Action:"), COL_ACTION, -1, COL_WEIGHT, PANGO_WEIGHT_BOLD,
                           COL_VISIBLE, FALSE, -1);
        const Settings& s = app_.settings();
        for (ScanAction a : supported_scan_actions(scan_mode_from_string(s.scanner_mode))) {
            GtkTreeIter child;
            gtk_tree_store_append(store, &child, &parent);
            int button = 0, key = 0;
            for (const auto& [b, act] : s.scanner_device_button_map)
                if (act == static_cast<int>(a))
                    button = b;
            for (const auto& [k, act] : s.scanner_device_key_map)
                if (act == static_cast<int>(a))
                    key = k;
            gtk_tree_store_set(store, &child, COL_NAME, action_name(a), COL_ACTION, static_cast<int>(a), COL_BUTTON,
                               button, COL_KEY, key, COL_VISIBLE, TRUE, COL_WEIGHT, PANGO_WEIGHT_NORMAL, -1);
        }
        gtk_tree_view_expand_all(GTK_TREE_VIEW(view));
    }

    void start_capture(int action)
    {
        capturing_ = true;
        capture_action_ = action;
        app_.switch_capture = [this](int detail, bool is_button) { captured(detail, is_button); };
        // Without scanning running, read the chosen device here (shared:
        // Escape still works when the switch is a keyboard).
        const Settings& s = app_.settings();
        const SwitchDevice* running = app_.switch_device();
        if (!default_device() && !(running && running->is_connected())) {
            capture_device_ = SwitchDevice::open(s.scanner_device_name, false,
                                                 [this](int detail, bool pressed, bool is_button) {
                                                     if (pressed)
                                                         captured(detail, is_button);
                                                 });
            if (!capture_device_)
                OB_INFO(LOG, "can't read '", s.scanner_device_name, "' to learn its switches");
        }
        if (GtkWidget* view = w("device_mapping")) {
            gtk_widget_grab_focus(view);
            gtk_widget_queue_draw(view);
        }
    }

    void stop_capture()
    {
        capturing_ = false;
        app_.switch_capture = nullptr;
        // not from inside its own handler: captured() runs there
        if (capture_device_)
            g_idle_add_full(G_PRIORITY_DEFAULT,
                            +[](gpointer d) -> gboolean {
                                delete static_cast<SwitchDevice*>(d);
                                return G_SOURCE_REMOVE;
                            },
                            capture_device_.release(), nullptr);
        if (GtkWidget* view = w("device_mapping"))
            gtk_widget_queue_draw(view);
    }

    void clear_mapping(int action)
    {
        Settings& s = app_.settings();
        auto& map = pointer_selected_ ? s.scanner_device_button_map : s.scanner_device_key_map;
        std::erase_if(map, [action](const auto& kv) { return kv.second == action; });
        update_mapping();
        changed();
    }

    void captured(int detail, bool is_button)
    {
        if (!capturing_ || is_button != pointer_selected_)
            return;  // the scanner wouldn't look it up in the map shown
        Settings& s = app_.settings();
        auto& map = is_button ? s.scanner_device_button_map : s.scanner_device_key_map;
        // one switch per action and one action per switch
        std::erase_if(map, [&](const auto& kv) { return kv.second == capture_action_ || kv.first == detail; });
        map[detail] = capture_action_;
        OB_DEBUG(LOG, "mapped ", is_button ? "button " : "key ", detail, " to action ", capture_action_);
        stop_capture();
        update_mapping();
        changed();
    }

public:
    ~ScannerDialog() { app_.switch_capture = nullptr; }  // capture_device_ closes with us

private:
    Application& app_;
    GtkBuilder* builder_;
    GtkCellRenderer* renderer_ = nullptr;
    bool pointer_selected_ = true;
    bool capturing_ = false;
    int capture_action_ = 0;
    std::unique_ptr<SwitchDevice> capture_device_;  // learning switches while not scanning
    bool syncing_ = false;
};

}  // namespace

void run_scanner_dialog(Application& app, GtkWindow* parent)
{
    const auto ui = app.config().data_dir() / "ui" / "settings_scanner_dialog.ui";
    GtkBuilder* builder = gtk_builder_new();
    gtk_builder_set_translation_domain(builder, "onboard");
    GError* error = nullptr;
    if (!gtk_builder_add_from_file(builder, ui.c_str(), &error)) {
        OB_WARN(LOG, "loading ", ui.string(), " failed: ", error ? error->message : "?");
        g_clear_error(&error);
        g_object_unref(builder);
        return;
    }
    GObject* dialog = gtk_builder_get_object(builder, "dialog");
    if (!dialog || !GTK_IS_DIALOG(dialog)) {
        g_object_unref(builder);
        return;
    }
    {
        ScannerDialog d(app, builder);
        d.init();
        if (GObject* close = gtk_builder_get_object(builder, "dialog_close_button"))
            g_signal_connect_swapped(close, "clicked", G_CALLBACK(+[](gpointer dlg) {
                                         gtk_dialog_response(GTK_DIALOG(dlg), GTK_RESPONSE_CLOSE);
                                     }),
                                     dialog);
        gtk_window_set_transient_for(GTK_WINDOW(dialog), parent);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(GTK_WIDGET(dialog));
    }
    g_object_unref(builder);
}

}  // namespace onboard
