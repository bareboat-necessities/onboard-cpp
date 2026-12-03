// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "settings_dialog.hpp"

#include "scanner_dialog.hpp"

#include "application.hpp"
#include "autostart.hpp"
#include "theme_dialog.hpp"
#include "core/layout_loader.hpp"
#include "core/log.hpp"
#include "core/util.hpp"
#include "platform/key_synth.hpp"
#include "platform/physical_keys.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <set>

namespace onboard {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view LOG = "SettingsDialog";
constexpr double APPLY_DELAY = 0.3;  // s, debounce live updates
constexpr const char* NOT_AVAILABLE = "Not available in onboard-cpp yet";

/// Strings that Onboard's message catalog translates, when installed.
const char* tr(const char* s) { return g_dgettext("onboard", s); }

std::string escape_markup(const std::string& s)
{
    gchar* e = g_markup_escape_text(s.c_str(), -1);
    std::string r(e);
    g_free(e);
    return r;
}

// Widgets of Onboard's preferences that need features onboard-cpp lacks.
constexpr const char* UNSUPPORTED[] = {
    // General
    "onboard_xembed_toggle", "show_tooltips_toggle",
    // Window
    "num_icon_palette_handles_combobox",
    // Layout, Theme
    "layout_new_button", "layout_remove_button", "layout_about_button", "system_theme_tracking_enabled_toggle",
    // Keyboard
    "upper_case_on_right_click_toggle",
    "sticky_key_release_on_hide_delay_spinbutton", "touch_input_combobox", "input_event_source_combobox",
    "inter_key_stroke_delay_spinbutton",
    // Auto-show
    "reposition_method_floating_combobox", "reposition_method_docked_combobox",
    "tablet_mode_detection_enabled_toggle", "tablet_mode_enter_key_entry",
    "tablet_mode_leave_key_entry", "entry1", "entry2",
    // Universal Access
    "hide_click_type_window_toggle",
    "enable_click_type_window_on_exit_toggle",
};

enum LayoutCol { COL_NAME, COL_SUMMARY, COL_FILENAME, COL_HAS_ABOUT, COL_SENSITIVE };
enum SnippetCol { SNIP_NUMBER, SNIP_LABEL, SNIP_TEXT };

void on_check_toggled(GtkToggleButton*, gpointer data)
{
    auto* b = static_cast<SettingsDialog::Binding*>(data);
    b->store();
}

void on_value_changed(GtkWidget*, gpointer data)
{
    auto* b = static_cast<SettingsDialog::Binding*>(data);
    b->store();
}

}  // namespace

SettingsDialog::SettingsDialog(Application& app) : app_(app) {}

SettingsDialog::~SettingsDialog()
{
    if (apply_timer_.is_running()) {
        apply_timer_.stop();
        app_.apply_settings();
    }
    teardown();
}

GtkWidget* SettingsDialog::w(const char* id) const
{
    GObject* o = builder_ ? gtk_builder_get_object(builder_, id) : nullptr;
    return o && GTK_IS_WIDGET(o) ? GTK_WIDGET(o) : nullptr;
}

void SettingsDialog::present()
{
    teardown_timer_.stop();
    if (!window_ && !build())
        return;
    gtk_window_present(GTK_WINDOW(window_));
}

bool SettingsDialog::build()
{
    const fs::path ui = app_.config().data_dir() / "ui" / "settings.ui";
    builder_ = gtk_builder_new();
    gtk_builder_set_translation_domain(builder_, "onboard");  // Onboard's translations, if installed
    GError* error = nullptr;
    if (!gtk_builder_add_from_file(builder_, ui.c_str(), &error)) {
        OB_WARN(LOG, "loading ", ui.string(), " failed: ", error ? error->message : "?");
        g_clear_error(&error);
        g_clear_object(&builder_);
        return false;
    }
    window_ = w("settings_window");
    if (!window_) {
        g_clear_object(&builder_);
        return false;
    }
    gtk_window_set_title(GTK_WINDOW(window_), tr("Onboard Preferences"));
    gtk_window_set_icon_name(GTK_WINDOW(window_), "onboard-cpp");
    gtk_window_set_keep_above(GTK_WINDOW(window_), TRUE);  // the keyboard is kept above too
    g_signal_connect(window_, "response", G_CALLBACK(on_response), this);
    g_signal_connect(window_, "delete-event", G_CALLBACK(on_delete), this);
    if (GtkWidget* close = w("close_button"))
        g_signal_connect_swapped(close, "clicked", G_CALLBACK(+[](gpointer self) {
                                     on_response(nullptr, GTK_RESPONSE_CLOSE, self);
                                 }),
                                 this);

    loading_ = true;
    Settings& s = app_.settings();

    // --- General -------------------------------------------------------------
    for (const char* id : {"auto_show_toggle1", "auto_show_toggle2"})
        bind_check(id, [&s] { return s.auto_show_enabled; }, [&s](bool v) { s.auto_show_enabled = v; });
    // Auto-show page: typing on a physical keyboard hides it and pauses auto-show
    bind_check("hide_on_key_press_toggle", [&s] { return s.auto_show_hide_on_key_press; },
               [&s](bool v) { s.auto_show_hide_on_key_press = v; });
    bind_combo(
        "hide_on_key_press_pause_combobox",
        [&s] { return std::to_string(std::lround(s.auto_show_hide_on_key_press_pause)); },
        [&s](const std::string& id) { s.auto_show_hide_on_key_press_pause = std::strtod(id.c_str(), nullptr); });
    bind_check("keyboard_device_detection_enabled_toggle", [&s] { return s.auto_show_keyboard_device_detection; },
               [&s](bool v) { s.auto_show_keyboard_device_detection = v; });
    init_keyboard_devices_view();
    if (GtkWidget* toggle = w("hide_on_key_press_toggle"); toggle && is_wayland_session())
        gtk_widget_set_tooltip_text(toggle, tr("On Wayland this reads the keyboards in /dev/input: the user needs "
                                               "to be in the group \"input\"."));
    bind_check("start_minimized_toggle", [&s] { return s.start_hidden; }, [&s](bool v) { s.start_hidden = v; });
    bind_check("icon_palette_toggle", [&s] { return s.icon_palette_enabled; },
               [&s](bool v) { s.icon_palette_enabled = v; });
    // Not in Onboard's dialog: start at login (Onboard relies on the desktop).
    if (GtkWidget* start = w("start_minimized_toggle"); start && GTK_IS_BOX(gtk_widget_get_parent(start))) {
        GtkWidget* box = gtk_widget_get_parent(start);
        GtkWidget* login = gtk_check_button_new_with_mnemonic("Start automatically at _login");
        gtk_box_pack_start(GTK_BOX(box), login, FALSE, FALSE, 0);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(login), is_autostart_enabled());
        g_signal_connect(login, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer self) {
                             auto* d = static_cast<SettingsDialog*>(self);
                             if (!set_autostart_enabled(gtk_toggle_button_get_active(b),
                                                        d->app_.config().data_dir() / "onboard-cpp-autostart.desktop"))
                                 gtk_toggle_button_set_active(b, is_autostart_enabled());
                         }),
                         this);
    }

    // --- Window --------------------------------------------------------------
    bind_check("docking_enabled_toggle", [&s] { return s.docking_enabled; }, [&s](bool v) { s.docking_enabled = v; });
    if (GtkWidget* b = w("docking_settings_button"))
        g_signal_connect_swapped(b, "clicked", G_CALLBACK(+[](gpointer self) {
                                     static_cast<SettingsDialog*>(self)->show_docking_dialog();
                                 }),
                                 this);
    bind_check("window_decoration_toggle", [&s] { return s.window_decoration; },
               [&s](bool v) { s.window_decoration = v; });
    bind_check("prevent_fullscreen_toggle", [&s] { return s.prevent_fullscreen; },
               [&s](bool v) { s.prevent_fullscreen = v; });
    bind_check("window_state_sticky_toggle", [&s] { return s.window_state_sticky; },
               [&s](bool v) { s.window_state_sticky = v; });
    bind_check("force_to_top_toggle", [&s] { return s.force_to_top; }, [&s](bool v) { s.force_to_top = v; });
    bind_combo(
        "num_window_handles_combobox", [&s] { return std::to_string(std::clamp(s.window_handles, 0, 3)); },
        [&s](const std::string& id) { s.window_handles = std::atoi(id.c_str()); });
    bind_check("keep_aspect_ratio_toggle", [&s] { return s.keep_aspect_ratio; },
               [&s](bool v) { s.keep_aspect_ratio = v; });
    bind_spin("transparency_spinbutton", [&s] { return s.transparency; }, [&s](double v) { s.transparency = v; });
    bind_spin("background_transparency_spinbutton", [&s] { return s.background_transparency; },
              [&s](double v) { s.background_transparency = v; });
    bind_check("transparent_background_toggle", [&s] { return s.transparent_background; },
               [&s](bool v) { s.transparent_background = v; });
    bind_check("enable_inactive_transparency_toggle", [&s] { return s.enable_inactive_transparency; },
               [&s](bool v) { s.enable_inactive_transparency = v; });
    bind_spin("inactive_transparency_spinbutton", [&s] { return s.inactive_transparency; },
              [&s](double v) { s.inactive_transparency = v; });
    bind_spin("inactive_transparency_delay_spinbutton", [&s] { return s.inactive_transparency_delay; },
              [&s](double v) { s.inactive_transparency_delay = v; });

    // --- Layout, Theme, Snippets -----------------------------------------------
    init_layout_page();
    bind_combo(
        "physical_layout_combobox",
        [&s] {
            return std::string(s.physical_layout == PhysicalLayout::Iso    ? "1"
                               : s.physical_layout == PhysicalLayout::Ansi ? "2"
                                                                           : "0");
        },
        [&s](const std::string& id) {
            s.physical_layout = id == "1" ? PhysicalLayout::Iso : id == "2" ? PhysicalLayout::Ansi : PhysicalLayout::Auto;
        });
    init_theme_page();
    init_snippet_page();

    // --- Keyboard --------------------------------------------------------------
    bind_check("touch_feedback_enabled_toggle", [&s] { return s.touch_feedback_enabled; },
               [&s](bool v) { s.touch_feedback_enabled = v; });
    bind_spin("touch_feedback_size_scale", [&s] { return static_cast<double>(s.touch_feedback_size); },
              [this, &s](double v) {
                  s.touch_feedback_size = v < 20.0 ? 0 : static_cast<int>(std::lround(v));  // 0: automatic
                  update_dependent_widgets();
              });
    bind_check("audio_feedback_enabled_toggle", [&s] { return s.audio_feedback_enabled; },
               [&s](bool v) { s.audio_feedback_enabled = v; });
    bind_check("audio_feedback_place_in_space_toggle", [&s] { return s.audio_feedback_place_in_space; },
               [&s](bool v) { s.audio_feedback_place_in_space = v; });
    bind_check("show_secondary_labels_toggle", [&s] { return s.show_secondary_labels; },
               [&s](bool v) { s.show_secondary_labels = v; });
    bind_combo(
        "default_key_action_combobox",
        [&s] { return std::string(s.default_key_action == KeyAction::SingleStroke ? "0" : "1"); },
        [&s](const std::string& id) {
            s.default_key_action = id == "0" ? KeyAction::SingleStroke : KeyAction::DelayedStroke;
        });
    bind_combo(
        "sticky_key_behavior_combobox",
        [&s] {
            const auto it = s.sticky_key_behavior.find("all");
            return it != s.sticky_key_behavior.end() ? it->second : std::string("cycle");
        },
        [&s](const std::string& id) { s.sticky_key_behavior["all"] = id; });
    bind_spin("sticky_key_release_delay_spinbutton", [&s] { return s.sticky_key_release_delay; },
              [&s](double v) { s.sticky_key_release_delay = v; });
    bind_spin("popup_duration_spinbutton", [&s] { return s.popup_duration; }, [&s](double v) { s.popup_duration = v; });
    // AT-SPI key synthesis isn't ported: drop that choice
    if (GObject* model = gtk_builder_get_object(builder_, "_key_synth_liststore"); model && GTK_IS_LIST_STORE(model)) {
        GtkTreeIter it;
        bool valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(model), &it);
        while (valid) {
            gchar* id = nullptr;
            gtk_tree_model_get(GTK_TREE_MODEL(model), &it, 0, &id, -1);
            const bool atspi = id && std::string_view(id) == "3";
            g_free(id);
            valid = atspi ? gtk_list_store_remove(GTK_LIST_STORE(model), &it)
                          : gtk_tree_model_iter_next(GTK_TREE_MODEL(model), &it);
        }
    }
    bind_combo(
        "key_synth_combobox",
        [&s] {
            return std::string(s.key_synth == KeySynthKind::XTest    ? "1"
                               : s.key_synth == KeySynthKind::UInput ? "2"
                                                                     : "0");
        },
        [&s](const std::string& id) {
            s.key_synth = id == "1" ? KeySynthKind::XTest : id == "2" ? KeySynthKind::UInput : KeySynthKind::Auto;
        });

    // status icon (General)
    bind_check("status_icon_toggle", [&s] { return s.show_status_icon; }, [&s](bool v) { s.show_status_icon = v; });
    bind_combo(
        "status_icon_provider_combobox",
        [&s] {
            return std::string(s.status_icon_provider == "GtkStatusIcon" ? "1"
                               : s.status_icon_provider == "AppIndicator" ? "2"
                                                                           : "0");
        },
        [&s](const std::string& id) {
            s.status_icon_provider = id == "1" ? "GtkStatusIcon" : id == "2" ? "AppIndicator" : "auto";
        });
    bind_combo(
        "status_icon_left_click_action_combobox",
        [&s] { return std::string(s.status_icon_left_click_action == "toggle" ? "1" : "0"); },
        [&s](const std::string& id) { s.status_icon_left_click_action = id == "1" ? "toggle" : "menu"; });

    // Typing Assistance
    bind_check("enable_word_suggestions_toggle", [&s] { return s.word_suggestions_enabled; },
               [&s](bool v) { s.word_suggestions_enabled = v; });
    bind_check("enable_spell_check_toggle", [&s] { return s.spelling_suggestions_enabled; },
               [&s](bool v) { s.spelling_suggestions_enabled = v; });
    bind_check("auto_learn_toggle", [&s] { return s.auto_learn; }, [&s](bool v) { s.auto_learn = v; });
    bind_check("punctuation_assistance_toggle", [&s] { return s.punctuation_assistance; },
               [&s](bool v) { s.punctuation_assistance = v; });
    bind_check("auto_capitalization_toggle", [&s] { return s.auto_capitalization; },
               [&s](bool v) { s.auto_capitalization = v; });
    bind_check("auto_correction_toggle", [&s] { return s.auto_correction; },
               [&s](bool v) { s.auto_correction = v; });
    auto button_toggle = [this, &s](const char* id, std::vector<std::string> buttons) {
        bind_check(
            id,
            [&s, buttons] {
                return std::find(s.wordlist_buttons.begin(), s.wordlist_buttons.end(), buttons.front()) !=
                       s.wordlist_buttons.end();
            },
            [&s, buttons](bool v) {
                auto& wb = s.wordlist_buttons;
                for (const auto& b : buttons) {
                    wb.erase(std::remove(wb.begin(), wb.end(), b), wb.end());
                    if (v)  // in Onboard's order, "hide" last
                        wb.insert(std::find(wb.begin(), wb.end(), std::string("hide")), b);
                }
            });
    };
    button_toggle("more_predictions_button_toggle", {"previous-predictions", "next-predictions"});
    button_toggle("pause_learning_button_toggle", {"pause-learning"});
    button_toggle("language_button_toggle", {"language"});
    bind_combo(
        "learning_behavior_paused_combobox", [&s] { return std::string(s.learn_known_only_when_paused ? "1" : "0"); },
        [&s](const std::string& id) { s.learn_known_only_when_paused = id == "1"; });
    bind_combo(
        "spell_check_backend_combobox", [&s] { return s.spell_check_backend; },
        [&s](const std::string& id) { s.spell_check_backend = id; });

    // Universal Access
    bind_spin("hover_click_delay_spinbutton", [&s] { return s.hover_click_delay; },
              [&s](double v) { s.hover_click_delay = v; });
    bind_spin("hover_click_motion_threshold_spinbutton",
              [&s] { return static_cast<double>(s.hover_click_motion_threshold); },
              [&s](double v) { s.hover_click_motion_threshold = static_cast<int>(v); });
    bind_check("scanner_enabled", [&s] { return s.scanner_enabled; }, [&s](bool v) { s.scanner_enabled = v; });
    if (GtkWidget* b = w("scanner_settings"))
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                             auto* self = static_cast<SettingsDialog*>(d);
                             run_scanner_dialog(self->app(), GTK_WINDOW(self->window()));
                         }),
                         this);

    // show what Onboard would do by default in the insensitive combos
    for (const auto& [id, value] : {std::pair{"num_icon_palette_handles_combobox", "0"},
                                    {"touch_input_combobox", "2"},
                                    {"input_event_source_combobox", "0"},
                                    {"reposition_method_floating_combobox", "0"},
                                    {"reposition_method_docked_combobox", "0"}})
        if (GtkWidget* combo = w(id); combo && GTK_IS_COMBO_BOX(combo))
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), value);
    for (const char* id : UNSUPPORTED)
        unsupported(id);

    init_pages();
    loading_ = false;
    gtk_widget_show_all(window_);
    update_dependent_widgets();
    return true;
}

void SettingsDialog::teardown()
{
    bindings_.clear();
    if (window_) {
        g_signal_handlers_disconnect_by_data(window_, this);
        gtk_widget_destroy(window_);
        window_ = nullptr;
    }
    g_clear_object(&builder_);
    device_watcher_.reset();
    keyboard_store_ = nullptr;
    layout_store_ = nullptr;
    theme_store_ = nullptr;
    snippet_store_ = nullptr;
    snippet_view_ = nullptr;
    trim_memory();  // the dialog is big; give the memory back
}

// --- auto-show: external keyboards ------------------------------------------------

namespace {
enum KeyboardCol { KBD_ID, KBD_IGNORE, KBD_NAME };
}

void SettingsDialog::init_keyboard_devices_view()
{
    GtkWidget* view = w("keyboard_detection_devices_view");
    if (!view || !GTK_IS_TREE_VIEW(view))
        return;
    keyboard_store_ = gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_BOOLEAN, G_TYPE_STRING);
    gtk_tree_view_set_model(GTK_TREE_VIEW(view), GTK_TREE_MODEL(keyboard_store_));
    g_object_unref(keyboard_store_);  // the view keeps it
    GtkCellRenderer* toggle = gtk_cell_renderer_toggle_new();
    // Translators (Onboard's): column with toggles to ignore keyboard devices
    gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(view), -1, tr("Ignore"), toggle, "active", KBD_IGNORE,
                                                nullptr);
    gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(view), -1, tr("Device"), gtk_cell_renderer_text_new(),
                                                "text", KBD_NAME, nullptr);
    g_signal_connect(toggle, "toggled", G_CALLBACK(+[](GtkCellRendererToggle*, gchar* path, gpointer d) {
                         auto* self = static_cast<SettingsDialog*>(d);
                         GtkTreeModel* m = GTK_TREE_MODEL(self->keyboard_store_);
                         GtkTreeIter it;
                         if (!m || !gtk_tree_model_get_iter_from_string(m, &it, path))
                             return;
                         gchar* id = nullptr;
                         gboolean ignore = FALSE;
                         gtk_tree_model_get(m, &it, KBD_ID, &id, KBD_IGNORE, &ignore, -1);
                         auto& exceptions = self->app_.settings().auto_show_keyboard_device_detection_exceptions;
                         std::erase(exceptions, std::string(id ? id : ""));
                         if (!ignore && id)
                             exceptions.emplace_back(id);
                         g_free(id);
                         self->fill_keyboard_devices();
                         self->changed();
                     }),
                     this);
    fill_keyboard_devices();
    device_watcher_ = std::make_unique<InputDeviceWatcher>([this] { fill_keyboard_devices(); });
}

void SettingsDialog::fill_keyboard_devices()
{
    if (!keyboard_store_)
        return;
    const auto& exceptions = app_.settings().auto_show_keyboard_device_detection_exceptions;
    gtk_list_store_clear(keyboard_store_);
    for (const InputDeviceInfo& k : connected_keyboards()) {
        const bool ignore = std::find(exceptions.begin(), exceptions.end(), k.hardware_id) != exceptions.end();
        GtkTreeIter it;
        gtk_list_store_append(keyboard_store_, &it);
        gtk_list_store_set(keyboard_store_, &it, KBD_ID, k.hardware_id.c_str(), KBD_IGNORE, ignore, KBD_NAME,
                           k.name.c_str(), -1);
    }
}

// --- bindings ------------------------------------------------------------------

void SettingsDialog::bind_check(const char* id, std::function<bool()> get, std::function<void(bool)> set)
{
    GtkWidget* widget = w(id);
    if (!widget || !GTK_IS_TOGGLE_BUTTON(widget))
        return;
    auto b = std::make_unique<Binding>();
    b->dialog = this;
    b->widget = widget;
    b->load = [widget, get] { gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), get()); };
    b->store = [this, widget, set] {
        set(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget)));
        changed();
    };
    b->load();
    g_signal_connect(widget, "toggled", G_CALLBACK(on_check_toggled), b.get());
    bindings_.push_back(std::move(b));
}

void SettingsDialog::bind_spin(const char* id, std::function<double()> get, std::function<void(double)> set)
{
    GtkWidget* widget = w(id);
    if (!widget)
        return;
    auto b = std::make_unique<Binding>();
    b->dialog = this;
    b->widget = widget;
    if (GTK_IS_SPIN_BUTTON(widget)) {
        b->load = [widget, get] { gtk_spin_button_set_value(GTK_SPIN_BUTTON(widget), get()); };
        b->store = [this, widget, set] {
            set(gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget)));
            changed();
        };
    }
    else if (GTK_IS_RANGE(widget)) {
        b->load = [widget, get] { gtk_range_set_value(GTK_RANGE(widget), get()); };
        b->store = [this, widget, set] {
            set(gtk_range_get_value(GTK_RANGE(widget)));
            changed();
        };
    }
    else {
        return;
    }
    b->load();
    g_signal_connect(widget, "value-changed", G_CALLBACK(on_value_changed), b.get());
    bindings_.push_back(std::move(b));
}

void SettingsDialog::bind_combo(const char* id, std::function<std::string()> get,
                                std::function<void(const std::string&)> set)
{
    GtkWidget* widget = w(id);
    if (!widget || !GTK_IS_COMBO_BOX(widget))
        return;
    if (gtk_combo_box_get_id_column(GTK_COMBO_BOX(widget)) < 0)
        gtk_combo_box_set_id_column(GTK_COMBO_BOX(widget), 0);
    auto b = std::make_unique<Binding>();
    b->dialog = this;
    b->widget = widget;
    b->load = [widget, get] { gtk_combo_box_set_active_id(GTK_COMBO_BOX(widget), get().c_str()); };
    b->store = [this, widget, set] {
        if (const gchar* active = gtk_combo_box_get_active_id(GTK_COMBO_BOX(widget))) {
            set(active);
            changed();
        }
    };
    b->load();
    g_signal_connect(widget, "changed", G_CALLBACK(on_value_changed), b.get());
    bindings_.push_back(std::move(b));
}

void SettingsDialog::unsupported(const char* id)
{
    if (GtkWidget* widget = w(id)) {
        gtk_widget_set_sensitive(widget, FALSE);
        gtk_widget_set_tooltip_text(widget, NOT_AVAILABLE);
    }
}

void SettingsDialog::update_dependent_widgets()
{
    const Settings& s = app_.settings();
    const auto sensitive = [this](const char* id, bool on) {
        if (GtkWidget* widget = w(id))
            gtk_widget_set_sensitive(widget, on);
    };
    sensitive("docking_settings_button", s.docking_enabled);
    sensitive("word_suggestions_general_box1", s.word_suggestions_enabled);
    sensitive("scanner_settings", s.scanner_enabled);
    sensitive("auto_show_general_box", s.auto_show_enabled);
    sensitive("auto_show_external_keyboards_box", s.auto_show_enabled);
    sensitive("hide_on_key_press_box", s.auto_show_hide_on_key_press);
    sensitive("keyboard_device_detection_box", s.auto_show_keyboard_device_detection);
    sensitive("status_icon_provider_box", s.show_status_icon);
    sensitive("status_icon_left_click_action_box", s.show_status_icon);
    sensitive("pause_learning_button_toggle", s.auto_learn);
    sensitive("background_transparency_spinbutton", !s.transparent_background);
    sensitive("inactive_transparency_spinbutton", s.enable_inactive_transparency);
    sensitive("inactive_transparency_delay_spinbutton", s.enable_inactive_transparency);
    if (GtkWidget* label = w("touch_feedback_size_label"); label && GTK_IS_LABEL(label))
        gtk_label_set_text(GTK_LABEL(label), s.touch_feedback_size ? std::to_string(s.touch_feedback_size).c_str()
                                                                   : tr("auto"));
    // both auto-show toggles mirror the same setting
    for (auto& b : bindings_)
        if (b->widget == w("auto_show_toggle1") || b->widget == w("auto_show_toggle2")) {
            g_signal_handlers_block_matched(b->widget, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, b.get());
            b->load();
            g_signal_handlers_unblock_matched(b->widget, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, b.get());
        }
}

void SettingsDialog::changed()
{
    if (loading_)
        return;
    update_dependent_widgets();
    apply_timer_.start_once(APPLY_DELAY, [this] { app_.apply_settings(); });
}

// --- pages -----------------------------------------------------------------------

void SettingsDialog::init_pages()
{
    GtkWidget* notebook = w("settings_notebook");
    GtkWidget* pages = w("pages_view");
    if (!notebook || !pages)
        return;
    const int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(notebook));
    const int page = std::clamp(app_.settings().current_settings_page, 0, std::max(0, n - 1));
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook), page);
    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(pages));
    GtkTreePath* path = gtk_tree_path_new_from_indices(page, -1);
    gtk_tree_selection_select_path(sel, path);
    gtk_tree_path_free(path);
    g_signal_connect(sel, "changed", G_CALLBACK(+[](GtkTreeSelection* sel, gpointer self) {
                         auto* d = static_cast<SettingsDialog*>(self);
                         GtkTreeModel* model;
                         GtkTreeIter it;
                         if (!gtk_tree_selection_get_selected(sel, &model, &it))
                             return;
                         GtkTreePath* path = gtk_tree_model_get_path(model, &it);
                         const int page = gtk_tree_path_get_indices(path)[0];
                         gtk_tree_path_free(path);
                         gtk_notebook_set_current_page(GTK_NOTEBOOK(d->w("settings_notebook")), page);
                         d->app_.settings().current_settings_page = page;
                         d->app_.save_config_delayed();
                     }),
                     this);
}

void SettingsDialog::init_layout_page()
{
    GtkWidget* view = w("layout_view");
    GObject* store = gtk_builder_get_object(builder_, "_layout_view_model");
    if (!view || !store || !GTK_IS_TREE_STORE(store))
        return;
    layout_store_ = GTK_TREE_STORE(store);

    // sections like Onboard: core layouts, contributions, user layouts
    const fs::path user_dir = app_.config().user_dir() / "layouts";
    std::vector<LayoutInfo> system, contributed, user;
    for (const LayoutInfo& li : app_.config().list_layouts()) {
        std::error_code ec;
        const bool is_user = fs::equivalent(li.filename.parent_path(), user_dir, ec);
        (is_user ? user : li.section == "contributions" ? contributed : system).push_back(li);
    }
    const std::vector<std::string> order{"Small", "Compact", "Full Keyboard", "Full-Keyboard", "Phone", "Grid"};
    const auto rank = [&](const LayoutInfo& li) {
        const std::string name = li.id.empty() ? li.filename.stem().string() : li.id;
        const auto it = std::find(order.begin(), order.end(), name);
        return std::make_pair(static_cast<int>(it - order.begin()), name);
    };
    std::sort(system.begin(), system.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });

    const std::string current = app_.settings().layout;
    GtkTreeIter selected{};
    bool have_selected = false;
    const auto add_section = [&](const std::vector<LayoutInfo>& lis, const char* title) {
        if (lis.empty())
            return;
        GtkTreeIter parent;
        gtk_tree_store_append(layout_store_, &parent, nullptr);
        const std::string markup = "<b>" + escape_markup(tr(title)) + "</b>";
        gtk_tree_store_set(layout_store_, &parent, COL_NAME, markup.c_str(), COL_SENSITIVE, FALSE, -1);
        for (const LayoutInfo& li : lis) {
            GtkTreeIter child;
            gtk_tree_store_append(layout_store_, &child, &parent);
            const std::string name = escape_markup(li.id.empty() ? li.filename.stem().string() : li.id);
            const std::string summary = escape_markup(li.summary);
            const std::string fn = li.filename.string();
            gtk_tree_store_set(layout_store_, &child, COL_NAME, name.c_str(), COL_SUMMARY, summary.c_str(),
                               COL_FILENAME, fn.c_str(), COL_HAS_ABOUT, FALSE, COL_SENSITIVE, TRUE, -1);
            if (li.filename.stem().string() == current || fn == current || li.id == current) {
                selected = child;
                have_selected = true;
            }
        }
    };
    add_section(system, "Core layouts");
    add_section(contributed, "Contributions");
    add_section(user, "My layouts");
    gtk_tree_view_expand_all(GTK_TREE_VIEW(view));

    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(view));
    if (have_selected) {
        gtk_tree_selection_select_iter(sel, &selected);
        GtkTreePath* path = gtk_tree_model_get_path(GTK_TREE_MODEL(layout_store_), &selected);
        gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(view), path, nullptr, FALSE, 0, 0);
        gtk_tree_path_free(path);
    }
    g_signal_connect(sel, "changed", G_CALLBACK(+[](GtkTreeSelection* sel, gpointer self) {
                         auto* d = static_cast<SettingsDialog*>(self);
                         GtkTreeModel* model;
                         GtkTreeIter it;
                         if (d->loading_ || !gtk_tree_selection_get_selected(sel, &model, &it))
                             return;
                         gchar* fn = nullptr;
                         gtk_tree_model_get(model, &it, COL_FILENAME, &fn, -1);
                         if (fn && *fn) {
                             d->app_.settings().layout = fs::path(fn).stem().string();
                             d->changed();
                         }
                         g_free(fn);
                     }),
                     this);

    if (GtkWidget* b = w("layout_folder_button"))
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) {
                             auto* d = static_cast<SettingsDialog*>(self);
                             const fs::path dir = d->app_.config().user_dir() / "layouts";
                             std::error_code ec;
                             fs::create_directories(dir, ec);
                             gchar* uri = g_filename_to_uri(dir.c_str(), nullptr, nullptr);
                             if (uri)
                                 gtk_show_uri_on_window(GTK_WINDOW(d->window_), uri, GDK_CURRENT_TIME, nullptr);
                             g_free(uri);
                         }),
                         this);
}

void SettingsDialog::init_theme_page()
{
    GtkWidget* view = w("theme_view");
    if (!view)
        return;
    theme_store_ = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    gtk_tree_view_set_model(GTK_TREE_VIEW(view), GTK_TREE_MODEL(theme_store_));
    g_object_unref(theme_store_);  // owned by the view
    GtkCellRenderer* renderer = gtk_cell_renderer_text_new();
    gtk_tree_view_append_column(GTK_TREE_VIEW(view),
                                gtk_tree_view_column_new_with_attributes(nullptr, renderer, "markup", 0, nullptr));
    fill_theme_list();

    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(view));
    g_signal_connect(sel, "changed", G_CALLBACK(+[](GtkTreeSelection* sel, gpointer self) {
                         auto* d = static_cast<SettingsDialog*>(self);
                         GtkTreeModel* model;
                         GtkTreeIter it;
                         if (d->loading_ || !gtk_tree_selection_get_selected(sel, &model, &it))
                             return;
                         gchar* base = nullptr;
                         gtk_tree_model_get(model, &it, 1, &base, -1);
                         if (base) {
                             d->app_.settings().theme = base;
                             d->update_theme_buttons();
                             d->changed();
                         }
                         g_free(base);
                     }),
                     this);

    const auto connect = [this](const char* id, void (*fn)(GtkButton*, gpointer)) {
        if (GtkWidget* b = w(id))
            g_signal_connect(b, "clicked", G_CALLBACK(fn), this);
    };
    connect("customize_theme_button", +[](GtkButton*, gpointer self) {
        auto* d = static_cast<SettingsDialog*>(self);
        if (d->apply_timer_.is_running()) {  // the dialog starts from the applied theme
            d->apply_timer_.stop();
            d->app_.apply_settings();
        }
        run_theme_dialog(d->app_, GTK_WINDOW(d->window_));
        d->fill_theme_list();
    });
    connect("new_theme_button", +[](GtkButton*, gpointer self) {
        auto* d = static_cast<SettingsDialog*>(self);
        const std::string base = create_theme_copy(d->app_, GTK_WINDOW(d->window_));
        if (!base.empty()) {
            d->app_.settings().theme = base;
            d->fill_theme_list();
            d->changed();
        }
    });
    connect("delete_theme_button", +[](GtkButton*, gpointer self) {
        auto* d = static_cast<SettingsDialog*>(self);
        const fs::path file = d->app_.config().user_dir() / "themes" / (d->app_.settings().theme + ".theme");
        std::error_code ec;
        if (!fs::remove(file, ec))
            return;
        // an installed theme of the same name shows again, else the default
        if (!d->app_.config().find_theme(d->app_.settings().theme))
            d->app_.settings().theme = Settings{}.theme;
        d->fill_theme_list();
        d->changed();
    });
}

void SettingsDialog::fill_theme_list()
{
    GtkWidget* view = w("theme_view");
    if (!view || !theme_store_)
        return;
    const bool was = loading_;
    loading_ = true;
    gtk_list_store_clear(theme_store_);
    auto themes = app_.config().list_themes();
    std::sort(themes.begin(), themes.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(view));
    const fs::path user_dir = app_.config().user_dir() / "themes";
    for (const auto& [base, name] : themes) {
        GtkTreeIter it;
        gtk_list_store_append(theme_store_, &it);
        // user themes in italics, like Onboard
        std::error_code ec;
        const bool user = fs::exists(user_dir / (base + ".theme"), ec);
        const std::string markup = user ? "<i>" + escape_markup(name) + "</i>" : escape_markup(name);
        gtk_list_store_set(theme_store_, &it, 0, markup.c_str(), 1, base.c_str(), -1);
        if (base == app_.settings().theme || name == app_.settings().theme) {
            gtk_tree_selection_select_iter(sel, &it);
            GtkTreePath* path = gtk_tree_model_get_path(GTK_TREE_MODEL(theme_store_), &it);
            gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(view), path, nullptr, FALSE, 0, 0);
            gtk_tree_path_free(path);
        }
    }
    loading_ = was;
    update_theme_buttons();
}

void SettingsDialog::update_theme_buttons()
{
    std::error_code ec;
    const bool user = fs::exists(app_.config().user_dir() / "themes" / (app_.settings().theme + ".theme"), ec);
    if (GtkWidget* b = w("delete_theme_button"))
        gtk_widget_set_sensitive(b, user);
}

void SettingsDialog::init_snippet_page()
{
    GtkWidget* scrolled = w("snippet_scrolled_window");
    if (!scrolled)
        return;
    // port of SnippetView: button number, button label, snippet text
    snippet_store_ = gtk_list_store_new(3, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING);
    gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(snippet_store_), SNIP_NUMBER, GTK_SORT_ASCENDING);
    for (const auto& [n, sn] : app_.settings().snippets) {
        GtkTreeIter it;
        gtk_list_store_append(snippet_store_, &it);
        gtk_list_store_set(snippet_store_, &it, SNIP_NUMBER, n, SNIP_LABEL, sn.label.c_str(), SNIP_TEXT,
                           sn.text.c_str(), -1);
    }
    snippet_view_ = gtk_tree_view_new_with_model(GTK_TREE_MODEL(snippet_store_));
    g_object_unref(snippet_store_);
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(snippet_view_), TRUE);

    const auto sync = [](SettingsDialog* d) {
        std::map<int, Snippet> snippets;
        GtkTreeIter it;
        bool valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(d->snippet_store_), &it);
        while (valid) {
            int n = 0;
            gchar* label = nullptr;
            gchar* text = nullptr;
            gtk_tree_model_get(GTK_TREE_MODEL(d->snippet_store_), &it, SNIP_NUMBER, &n, SNIP_LABEL, &label, SNIP_TEXT,
                               &text, -1);
            snippets[n] = Snippet{label ? label : "", text ? text : ""};
            g_free(label);
            g_free(text);
            valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(d->snippet_store_), &it);
        }
        d->app_.settings().snippets = std::move(snippets);
        d->changed();
    };
    static decltype(sync) s_sync = sync;  // captureless lambdas below call it

    GtkAdjustment* adj = gtk_adjustment_new(0, 0, 999, 1, 10, 0);
    GtkCellRenderer* number = gtk_cell_renderer_spin_new();
    g_object_set(number, "editable", TRUE, "adjustment", adj, nullptr);
    g_signal_connect(number, "edited", G_CALLBACK(+[](GtkCellRendererText*, gchar* path, gchar* text, gpointer self) {
                         auto* d = static_cast<SettingsDialog*>(self);
                         GtkTreeIter it;
                         if (gtk_tree_model_get_iter_from_string(GTK_TREE_MODEL(d->snippet_store_), &it, path)) {
                             gtk_list_store_set(d->snippet_store_, &it, SNIP_NUMBER, std::atoi(text), -1);
                             s_sync(d);
                         }
                     }),
                     this);
    gtk_tree_view_append_column(GTK_TREE_VIEW(snippet_view_),
                                gtk_tree_view_column_new_with_attributes(tr("Button Number"), number, "text",
                                                                         SNIP_NUMBER, nullptr));
    const auto add_text_column = [&](const char* title, int col) {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        g_object_set(r, "editable", TRUE, nullptr);
        g_object_set_data(G_OBJECT(r), "column", GINT_TO_POINTER(col));
        g_signal_connect(r, "edited", G_CALLBACK(+[](GtkCellRendererText* r, gchar* path, gchar* text, gpointer self) {
                             auto* d = static_cast<SettingsDialog*>(self);
                             const int col = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "column"));
                             GtkTreeIter it;
                             if (gtk_tree_model_get_iter_from_string(GTK_TREE_MODEL(d->snippet_store_), &it, path)) {
                                 gtk_list_store_set(d->snippet_store_, &it, col, text, -1);
                                 s_sync(d);
                             }
                         }),
                         this);
        GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes(title, r, "text", col, nullptr);
        gtk_tree_view_column_set_expand(c, TRUE);
        gtk_tree_view_append_column(GTK_TREE_VIEW(snippet_view_), c);
    };
    add_text_column(tr("Button Label"), SNIP_LABEL);
    add_text_column(tr("Snippet Text"), SNIP_TEXT);
    gtk_container_add(GTK_CONTAINER(scrolled), snippet_view_);

    if (GtkWidget* b = w("snippet_add_button"))
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) {
                             auto* d = static_cast<SettingsDialog*>(self);
                             int n = 0;  // first free button number
                             while (d->app_.settings().snippets.contains(n))
                                 ++n;
                             GtkTreeIter it;
                             gtk_list_store_append(d->snippet_store_, &it);
                             gtk_list_store_set(d->snippet_store_, &it, SNIP_NUMBER, n, SNIP_LABEL, "", SNIP_TEXT, "",
                                                -1);
                             s_sync(d);
                         }),
                         this);
    if (GtkWidget* b = w("snippet_remove_button"))
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) {
                             auto* d = static_cast<SettingsDialog*>(self);
                             GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(d->snippet_view_));
                             GtkTreeModel* model;
                             GtkTreeIter it;
                             if (gtk_tree_selection_get_selected(sel, &model, &it)) {
                                 gtk_list_store_remove(d->snippet_store_, &it);
                                 s_sync(d);
                             }
                         }),
                         this);
}

void SettingsDialog::show_docking_dialog()
{
    const fs::path ui = app_.config().data_dir() / "ui" / "settings_docking_dialog.ui";
    GtkBuilder* builder = gtk_builder_new();
    gtk_builder_set_translation_domain(builder, "onboard");
    if (!gtk_builder_add_from_file(builder, ui.c_str(), nullptr)) {
        OB_WARN(LOG, "loading ", ui.string(), " failed");
        g_object_unref(builder);
        return;
    }
    GtkWidget* dialog = GTK_WIDGET(gtk_builder_get_object(builder, "dialog"));
    gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(window_));
    gtk_window_set_keep_above(GTK_WINDOW(dialog), TRUE);
    Settings& s = app_.settings();
    const auto toggle = [&](const char* id, bool value) -> GtkToggleButton* {
        GObject* o = gtk_builder_get_object(builder, id);
        if (!o || !GTK_IS_TOGGLE_BUTTON(o))
            return nullptr;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(o), value);
        return GTK_TOGGLE_BUTTON(o);
    };
    GtkToggleButton* shrink = toggle("docking_shrink_workarea_toggle", s.docking_shrink_workarea);
    GtkToggleButton* landscape = toggle("landscape_dock_expand_toggle", s.dock_expand);
    GtkToggleButton* portrait = toggle("portrait_dock_expand_toggle", s.dock_expand);
    GObject* edge = gtk_builder_get_object(builder, "docking_edge_combobox");
    if (edge && GTK_IS_COMBO_BOX(edge))
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(edge), s.docking_edge == DockingEdge::Top ? "0" : "3");
    if (GObject* monitor = gtk_builder_get_object(builder, "docking_monitor_combobox"); monitor && GTK_IS_WIDGET(monitor)) {
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(monitor), "100");  // the active monitor, as Onboard's default
        gtk_widget_set_sensitive(GTK_WIDGET(monitor), FALSE);
        gtk_widget_set_tooltip_text(GTK_WIDGET(monitor), NOT_AVAILABLE);
    }

    gtk_dialog_run(GTK_DIALOG(dialog));  // modal, like Onboard's

    if (shrink)
        s.docking_shrink_workarea = gtk_toggle_button_get_active(shrink);
    if (landscape && portrait)  // one setting for both orientations
        s.dock_expand = gtk_toggle_button_get_active(landscape) != s.dock_expand
                            ? gtk_toggle_button_get_active(landscape)
                            : gtk_toggle_button_get_active(portrait);
    if (edge && GTK_IS_COMBO_BOX(edge))
        if (const gchar* id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(edge)))
            s.docking_edge = std::string_view(id) == "0" ? DockingEdge::Top : DockingEdge::Bottom;
    gtk_widget_destroy(dialog);
    g_object_unref(builder);
    changed();
}

// --- closing ---------------------------------------------------------------------

void SettingsDialog::on_response(GtkDialog*, int, gpointer data)
{
    auto* self = static_cast<SettingsDialog*>(data);
    if (self->window_)
        gtk_widget_hide(self->window_);
    if (self->apply_timer_.is_running()) {
        self->apply_timer_.stop();
        self->app_.apply_settings();
    }
    // Free the dialog once we're out of its signal handlers.
    self->teardown_timer_.start_once(0.0, [self] { self->teardown(); });
}

gboolean SettingsDialog::on_delete(GtkWidget*, GdkEvent*, gpointer data)
{
    on_response(nullptr, GTK_RESPONSE_DELETE_EVENT, data);
    return TRUE;
}

}  // namespace onboard
