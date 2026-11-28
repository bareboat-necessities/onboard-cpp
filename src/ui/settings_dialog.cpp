// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "settings_dialog.hpp"

#include "application.hpp"
#include "autostart.hpp"

#include <algorithm>

namespace onboard {

namespace {

constexpr int NUM_SNIPPETS = 16;

GtkWidget* make_grid()
{
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
    return grid;
}

void add_row(GtkWidget* grid, int row, const char* label, GtkWidget* widget)
{
    if (label) {
        GtkWidget* l = gtk_label_new(label);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
        gtk_widget_set_hexpand(widget, TRUE);
        gtk_grid_attach(GTK_GRID(grid), widget, 1, row, 1, 1);
    }
    else {
        gtk_grid_attach(GTK_GRID(grid), widget, 0, row, 2, 1);
    }
}

GtkWidget* combo(std::initializer_list<const char*> items, int active)
{
    GtkWidget* c = gtk_combo_box_text_new();
    for (const char* item : items)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), item);
    gtk_combo_box_set_active(GTK_COMBO_BOX(c), active);
    return c;
}

bool active(GtkWidget* w) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w)); }

}  // namespace

SettingsDialog::SettingsDialog(Application& app) : app_(app)
{
    dialog_ = gtk_dialog_new_with_buttons("Onboard Preferences", nullptr, GTK_DIALOG_DESTROY_WITH_PARENT, "_Close",
                                          GTK_RESPONSE_CLOSE, nullptr);
    g_object_ref_sink(dialog_);
    gtk_window_set_icon_name(GTK_WINDOW(dialog_), "onboard-cpp");
    gtk_window_set_default_size(GTK_WINDOW(dialog_), 480, 420);

    updating_ = true;
    GtkWidget* notebook = gtk_notebook_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_general_page(), gtk_label_new("General"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_window_page(), gtk_label_new("Window"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_keyboard_page(), gtk_label_new("Keyboard"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_snippets_page(), gtk_label_new("Snippets"));
    GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog_));
    gtk_box_pack_start(GTK_BOX(content), notebook, TRUE, TRUE, 0);
    updating_ = false;

    g_signal_connect(dialog_, "response", G_CALLBACK(on_response), this);
    g_signal_connect(dialog_, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), nullptr);
}

void SettingsDialog::on_start_at_login_toggled(GtkToggleButton* button, gpointer data)
{
    auto* self = static_cast<SettingsDialog*>(data);
    const bool want = gtk_toggle_button_get_active(button);
    if (!set_autostart_enabled(want, self->app_.config().data_dir() / "onboard-cpp-autostart.desktop")) {
        g_signal_handlers_block_by_func(button, reinterpret_cast<gpointer>(on_start_at_login_toggled), data);
        gtk_toggle_button_set_active(button, is_autostart_enabled());
        g_signal_handlers_unblock_by_func(button, reinterpret_cast<gpointer>(on_start_at_login_toggled), data);
    }
}

SettingsDialog::~SettingsDialog()
{
    if (apply_source_)
        g_source_remove(apply_source_);
    gtk_widget_destroy(dialog_);
    g_object_unref(dialog_);
}

void SettingsDialog::present()
{
    gtk_widget_show_all(dialog_);
    gtk_window_present(GTK_WINDOW(dialog_));
}

GtkWidget* SettingsDialog::build_general_page()
{
    const Settings& s = app_.settings();
    GtkWidget* grid = make_grid();
    int row = 0;

    layout_combo_ = gtk_combo_box_text_new();
    for (const auto& info : app_.config().list_layouts()) {
        layout_names_.push_back(info.filename.stem().string());
        const std::string text = info.summary.empty() ? info.id : info.id + " – " + info.summary;
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(layout_combo_), text.c_str());
        if (layout_names_.back() == s.layout || info.id == s.layout)
            gtk_combo_box_set_active(GTK_COMBO_BOX(layout_combo_), static_cast<int>(layout_names_.size()) - 1);
    }
    add_row(grid, row++, "Layout", layout_combo_);

    theme_combo_ = gtk_combo_box_text_new();
    for (const auto& [base, name] : app_.config().list_themes()) {
        theme_names_.push_back(base);
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(theme_combo_), name.c_str());
        if (base == s.theme || name == s.theme)
            gtk_combo_box_set_active(GTK_COMBO_BOX(theme_combo_), static_cast<int>(theme_names_.size()) - 1);
    }
    add_row(grid, row++, "Theme", theme_combo_);

    secondary_labels_ = gtk_check_button_new_with_label("Show secondary labels");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(secondary_labels_), s.show_secondary_labels);
    add_row(grid, row++, nullptr, secondary_labels_);

    touch_feedback_ = gtk_check_button_new_with_label("Show enlarged key label while pressing (touch feedback)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(touch_feedback_), s.touch_feedback_enabled);
    add_row(grid, row++, nullptr, touch_feedback_);

    icon_palette_ = gtk_check_button_new_with_label("Show floating icon when the keyboard is hidden");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(icon_palette_), s.icon_palette_enabled);
    add_row(grid, row++, nullptr, icon_palette_);

    auto_show_ = gtk_check_button_new_with_label("Auto-show when editing text (AT-SPI)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(auto_show_), s.auto_show_enabled);
    add_row(grid, row++, nullptr, auto_show_);

    start_hidden_ = gtk_check_button_new_with_label("Start hidden");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(start_hidden_), s.start_hidden);
    add_row(grid, row++, nullptr, start_hidden_);

    start_at_login_ = gtk_check_button_new_with_label("Start automatically at login");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(start_at_login_), is_autostart_enabled());
    add_row(grid, row++, nullptr, start_at_login_);
    g_signal_connect(start_at_login_, "toggled", G_CALLBACK(on_start_at_login_toggled), this);

    for (GtkWidget* w : {layout_combo_, theme_combo_})
        g_signal_connect(w, "changed", G_CALLBACK(on_changed), this);
    for (GtkWidget* w : {secondary_labels_, touch_feedback_, icon_palette_, auto_show_, start_hidden_})
        g_signal_connect(w, "toggled", G_CALLBACK(on_changed), this);
    return grid;
}

GtkWidget* SettingsDialog::build_window_page()
{
    const Settings& s = app_.settings();
    GtkWidget* grid = make_grid();
    int row = 0;

    docking_ = gtk_check_button_new_with_label("Dock to screen edge");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(docking_), s.docking_enabled);
    add_row(grid, row++, nullptr, docking_);
    docking_edge_ = combo({"Bottom", "Top"}, s.docking_edge == DockingEdge::Top ? 1 : 0);
    add_row(grid, row++, "Docking edge", docking_edge_);
    dock_expand_ = gtk_check_button_new_with_label("Expand docked keyboard to the full screen width");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dock_expand_), s.dock_expand);
    add_row(grid, row++, nullptr, dock_expand_);
    shrink_workarea_ = gtk_check_button_new_with_label("Docked keyboard reserves screen space (struts)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(shrink_workarea_), s.docking_shrink_workarea);
    add_row(grid, row++, nullptr, shrink_workarea_);
    force_to_top_ = gtk_check_button_new_with_label("Force keyboard to top (X11 override redirect)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(force_to_top_), s.force_to_top);
    add_row(grid, row++, nullptr, force_to_top_);
    decoration_ = gtk_check_button_new_with_label("Show window decoration");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(decoration_), s.window_decoration);
    add_row(grid, row++, nullptr, decoration_);
    transparent_bg_ = gtk_check_button_new_with_label("Transparent background");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(transparent_bg_), s.transparent_background);
    add_row(grid, row++, nullptr, transparent_bg_);
    transparency_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_range_set_value(GTK_RANGE(transparency_), s.background_transparency);
    add_row(grid, row++, "Background transparency", transparency_);
    keep_aspect_ = gtk_check_button_new_with_label("Keep aspect ratio of the layout");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(keep_aspect_), s.keep_aspect_ratio);
    add_row(grid, row++, nullptr, keep_aspect_);

    for (GtkWidget* w : {docking_, dock_expand_, shrink_workarea_, force_to_top_, decoration_, transparent_bg_,
                         keep_aspect_})
        g_signal_connect(w, "toggled", G_CALLBACK(on_changed), this);
    g_signal_connect(docking_edge_, "changed", G_CALLBACK(on_changed), this);
    g_signal_connect(transparency_, "value-changed", G_CALLBACK(on_changed), this);
    return grid;
}

GtkWidget* SettingsDialog::build_keyboard_page()
{
    const Settings& s = app_.settings();
    GtkWidget* grid = make_grid();
    int row = 0;

    key_action_ = combo({"Send key on release (allows long press)", "Send key on press"},
                        s.default_key_action == KeyAction::SingleStroke ? 1 : 0);
    add_row(grid, row++, "Key action", key_action_);

    static const char* behaviors[] = {"cycle", "dblclick", "latch", "lock", "push"};
    const auto it = s.sticky_key_behavior.find("all");
    const std::string current = it != s.sticky_key_behavior.end() ? it->second : "cycle";
    int sticky_index = 0;
    for (int i = 0; i < 5; ++i)
        if (current == behaviors[i])
            sticky_index = i;
    sticky_behavior_ = combo({"Latch, lock, release (cycle)", "Latch, double click locks", "Latch only",
                              "Lock only", "Push button (no latching)"},
                             sticky_index);
    add_row(grid, row++, "Sticky keys", sticky_behavior_);

    long_press_ = gtk_spin_button_new_with_range(0.2, 3.0, 0.1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(long_press_), s.long_press_delay);
    add_row(grid, row++, "Long press delay [s]", long_press_);

    key_synth_ = combo({"Automatic", "XTest (X11)", "uinput (Wayland)"},
                       s.key_synth == KeySynthKind::XTest    ? 1
                       : s.key_synth == KeySynthKind::UInput ? 2
                                                             : 0);
    add_row(grid, row++, "Key synthesis", key_synth_);

    physical_layout_ = combo({"Automatic", "ISO (105 keys)", "ANSI (104 keys)"},
                             s.physical_layout == PhysicalLayout::Iso    ? 1
                             : s.physical_layout == PhysicalLayout::Ansi ? 2
                                                                         : 0);
    add_row(grid, row++, "Physical layout", physical_layout_);

    for (GtkWidget* w : {key_action_, sticky_behavior_, key_synth_, physical_layout_})
        g_signal_connect(w, "changed", G_CALLBACK(on_changed), this);
    g_signal_connect(long_press_, "value-changed", G_CALLBACK(on_changed), this);
    return grid;
}

GtkWidget* SettingsDialog::build_snippets_page()
{
    const Settings& s = app_.settings();
    GtkWidget* grid = make_grid();
    GtkWidget* h1 = gtk_label_new("Label");
    GtkWidget* h2 = gtk_label_new("Text (\\n for a new line)");
    gtk_grid_attach(GTK_GRID(grid), h1, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), h2, 2, 0, 1, 1);
    for (int i = 0; i < NUM_SNIPPETS; ++i) {
        GtkWidget* num = gtk_label_new(std::to_string(i).c_str());
        GtkWidget* label = gtk_entry_new();
        GtkWidget* text = gtk_entry_new();
        gtk_entry_set_width_chars(GTK_ENTRY(label), 10);
        gtk_widget_set_hexpand(text, TRUE);
        if (const auto it = s.snippets.find(i); it != s.snippets.end()) {
            gtk_entry_set_text(GTK_ENTRY(label), it->second.label.c_str());
            gtk_entry_set_text(GTK_ENTRY(text), it->second.text.c_str());
        }
        gtk_grid_attach(GTK_GRID(grid), num, 0, i + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), label, 1, i + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), text, 2, i + 1, 1, 1);
        g_signal_connect(label, "changed", G_CALLBACK(on_changed), this);
        g_signal_connect(text, "changed", G_CALLBACK(on_changed), this);
        snippet_entries_.emplace_back(label, text);
    }
    GtkWidget* scrolled = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scrolled), grid);
    return scrolled;
}

void SettingsDialog::on_changed(GtkWidget*, gpointer data)
{
    auto* self = static_cast<SettingsDialog*>(data);
    if (!self->updating_)
        self->schedule_apply();
}

void SettingsDialog::schedule_apply()
{
    // coalesce rapid changes, e.g. typing snippets or dragging the slider
    if (apply_source_)
        g_source_remove(apply_source_);
    apply_source_ = g_timeout_add(
        300,
        [](gpointer data) {
            auto* self = static_cast<SettingsDialog*>(data);
            self->apply_source_ = 0;
            self->apply();
            return G_SOURCE_REMOVE;
        },
        this);
}

void SettingsDialog::apply()
{
    Settings& s = app_.settings();

    const int li = gtk_combo_box_get_active(GTK_COMBO_BOX(layout_combo_));
    if (li >= 0 && li < static_cast<int>(layout_names_.size()))
        s.layout = layout_names_[static_cast<size_t>(li)];
    const int ti = gtk_combo_box_get_active(GTK_COMBO_BOX(theme_combo_));
    if (ti >= 0 && ti < static_cast<int>(theme_names_.size()))
        s.theme = theme_names_[static_cast<size_t>(ti)];
    s.show_secondary_labels = active(secondary_labels_);
    s.touch_feedback_enabled = active(touch_feedback_);
    s.icon_palette_enabled = active(icon_palette_);
    s.auto_show_enabled = active(auto_show_);
    s.start_hidden = active(start_hidden_);

    s.docking_enabled = active(docking_);
    s.docking_edge = gtk_combo_box_get_active(GTK_COMBO_BOX(docking_edge_)) == 1 ? DockingEdge::Top : DockingEdge::Bottom;
    s.dock_expand = active(dock_expand_);
    s.docking_shrink_workarea = active(shrink_workarea_);
    s.force_to_top = active(force_to_top_);
    s.window_decoration = active(decoration_);
    s.transparent_background = active(transparent_bg_);
    s.background_transparency = gtk_range_get_value(GTK_RANGE(transparency_));
    s.keep_aspect_ratio = active(keep_aspect_);

    s.default_key_action =
        gtk_combo_box_get_active(GTK_COMBO_BOX(key_action_)) == 1 ? KeyAction::SingleStroke : KeyAction::DelayedStroke;
    static const char* behaviors[] = {"cycle", "dblclick", "latch", "lock", "push"};
    const int bi = std::clamp(gtk_combo_box_get_active(GTK_COMBO_BOX(sticky_behavior_)), 0, 4);
    s.sticky_key_behavior["all"] = behaviors[bi];
    s.long_press_delay = gtk_spin_button_get_value(GTK_SPIN_BUTTON(long_press_));
    const int ki = gtk_combo_box_get_active(GTK_COMBO_BOX(key_synth_));
    s.key_synth = ki == 1 ? KeySynthKind::XTest : ki == 2 ? KeySynthKind::UInput : KeySynthKind::Auto;
    const int pi = gtk_combo_box_get_active(GTK_COMBO_BOX(physical_layout_));
    s.physical_layout = pi == 1 ? PhysicalLayout::Iso : pi == 2 ? PhysicalLayout::Ansi : PhysicalLayout::Auto;

    s.snippets.clear();
    for (size_t i = 0; i < snippet_entries_.size(); ++i) {
        const std::string label = gtk_entry_get_text(GTK_ENTRY(snippet_entries_[i].first));
        const std::string text = gtk_entry_get_text(GTK_ENTRY(snippet_entries_[i].second));
        if (!text.empty())
            s.snippets[static_cast<int>(i)] = {label.empty() ? text : label, text};
    }

    app_.apply_settings();
}

void SettingsDialog::on_response(GtkDialog* dialog, int, gpointer data)
{
    auto* self = static_cast<SettingsDialog*>(data);
    if (self->apply_source_) {
        g_source_remove(self->apply_source_);
        self->apply_source_ = 0;
        self->apply();
    }
    gtk_widget_hide(GTK_WIDGET(dialog));
}

}  // namespace onboard
