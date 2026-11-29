// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "theme_dialog.hpp"

#include "application.hpp"
#include "core/color_scheme.hpp"
#include "core/log.hpp"
#include "core/theme.hpp"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace onboard {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view LOG = "ThemeDialog";
const char* tr(const char* s) { return g_dgettext("onboard", s); }

std::optional<std::string> read_file(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), {});
}

class ThemeDialog;
using ScaleData = std::pair<ThemeDialog*, double Theme::*>;

class ThemeDialog {
public:
    ThemeDialog(Application& app, Theme theme, fs::path user_file)
        : app_(app), original_(theme), theme_(std::move(theme)), user_file_(std::move(user_file)),
          backup_(read_file(user_file_))
    {
    }

    bool run(GtkWindow* parent)
    {
        const fs::path ui = app_.config().data_dir() / "ui" / "settings_theme_dialog.ui";
        GtkBuilder* builder = gtk_builder_new();
        gtk_builder_set_translation_domain(builder, "onboard");
        if (!gtk_builder_add_from_file(builder, ui.c_str(), nullptr)) {
            OB_WARN(LOG, "loading ", ui.string(), " failed");
            g_object_unref(builder);
            return false;
        }
        builder_ = builder;
        GtkWidget* dialog = w("customize_theme_dialog");
        gtk_window_set_transient_for(GTK_WINDOW(dialog), parent);
        gtk_window_set_keep_above(GTK_WINDOW(dialog), TRUE);
        init();

        for (;;) {
            const int response = gtk_dialog_run(GTK_DIALOG(dialog));
            if (GtkWidget* revert = w("revert_button");
                revert && response == gtk_dialog_get_response_for_widget(GTK_DIALOG(dialog), revert)) {
                revert_all();
                continue;
            }
            break;
        }
        gtk_widget_destroy(dialog);
        g_object_unref(builder);
        builder_ = nullptr;
        return !(theme_ == original_);
    }

private:
    GtkWidget* w(const char* id) const
    {
        GObject* o = gtk_builder_get_object(builder_, id);
        return o && GTK_IS_WIDGET(o) ? GTK_WIDGET(o) : nullptr;
    }

    // --- widgets <-> theme ------------------------------------------------------

    void init()
    {
        loading_ = true;
        scale("background_gradient_scale", &Theme::background_gradient);
        scale("key_roundness_scale", &Theme::roundrect_radius);
        scale("key_size_scale", &Theme::key_size);
        scale("key_stroke_width_scale", &Theme::key_stroke_width);
        scale("key_fill_gradient_scale", &Theme::key_fill_gradient);
        scale("key_stroke_gradient_scale", &Theme::key_stroke_gradient);
        scale("key_gradient_direction_scale", &Theme::key_gradient_direction);
        scale("key_shadow_strength_scale", &Theme::key_shadow_strength);
        scale("key_shadow_size_scale", &Theme::key_shadow_size);
        init_key_styles();
        init_color_schemes();
        init_fonts();
        init_superkey();
        init_font_attributes();
        load_color_scheme();
        init_color_buttons();
        load_widgets();
        loading_ = false;
        update_sensitivity();
    }

    void scale(const char* id, double Theme::* field)
    {
        GtkWidget* x = w(id);
        if (!x || !GTK_IS_RANGE(x))
            return;
        loaders_.push_back([this, x, field] { gtk_range_set_value(GTK_RANGE(x), theme_.*field); });
        auto* data = new ScaleData(this, field);
        g_signal_connect_data(
            x, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
                auto* p = static_cast<ScaleData*>(d);
                if (p->first->loading_)
                    return;
                p->first->theme_.*(p->second) = std::round(gtk_range_get_value(r));
                p->first->changed();
            }),
            data, +[](gpointer d, GClosure*) { delete static_cast<ScaleData*>(d); },
            GConnectFlags(0));
    }

    void init_key_styles()
    {
        GtkWidget* combo = w("key_style_combobox");
        if (!combo)
            return;
        GtkListStore* store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_INT);
        const std::pair<const char*, KeyStyle> styles[] = {
            {"Flat", KeyStyle::Flat}, {"Gradient", KeyStyle::Gradient}, {"Dish", KeyStyle::Dish}};
        for (const auto& [name, style] : styles) {
            GtkTreeIter it;
            gtk_list_store_append(store, &it);
            gtk_list_store_set(store, &it, 0, tr(name), 1, static_cast<int>(style), -1);
        }
        set_model(combo, store);
        loaders_.push_back([combo, this] { gtk_combo_box_set_active(GTK_COMBO_BOX(combo), static_cast<int>(theme_.key_style)); });
        g_signal_connect(combo, "changed", G_CALLBACK(+[](GtkComboBox* c, gpointer d) {
                             auto* self = static_cast<ThemeDialog*>(d);
                             if (self->loading_ || gtk_combo_box_get_active(c) < 0)
                                 return;
                             self->theme_.key_style = static_cast<KeyStyle>(gtk_combo_box_get_active(c));
                             self->changed();
                         }),
                         this);
    }

    static void set_model(GtkWidget* combo, GtkListStore* store)
    {
        gtk_combo_box_set_model(GTK_COMBO_BOX(combo), GTK_TREE_MODEL(store));
        g_object_unref(store);
        gtk_cell_layout_clear(GTK_CELL_LAYOUT(combo));
        GtkCellRenderer* cell = gtk_cell_renderer_text_new();
        gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(combo), cell, TRUE);
        gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(combo), cell, "markup", 0);
    }

    void init_color_schemes()
    {
        GtkWidget* combo = w("color_scheme_combobox");
        if (!combo)
            return;
        fill_color_schemes();
        gtk_combo_box_set_id_column(GTK_COMBO_BOX(combo), 1);
        loaders_.push_back(
            [combo, this] { gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), theme_.color_scheme_basename.c_str()); });
        g_signal_connect(combo, "changed", G_CALLBACK(+[](GtkComboBox* c, gpointer d) {
                             auto* self = static_cast<ThemeDialog*>(d);
                             const gchar* id = gtk_combo_box_get_active_id(c);
                             if (self->loading_ || !id)
                                 return;
                             self->theme_.color_scheme_basename = id;
                             self->load_color_scheme();
                             self->update_color_buttons();
                             self->changed();
                         }),
                         this);
    }

    void fill_color_schemes()
    {
        GtkWidget* combo = w("color_scheme_combobox");
        if (!combo)
            return;
        std::vector<std::pair<std::string, std::string>> schemes;  // name, basename
        std::vector<std::string> seen;
        for (const fs::path& dir : app_.config().theme_dirs()) {
            std::error_code ec;
            for (const auto& entry : fs::directory_iterator(dir, ec)) {
                if (entry.path().extension() != ".colors")
                    continue;
                const std::string base = entry.path().stem().string();
                if (std::find(seen.begin(), seen.end(), base) != seen.end())
                    continue;  // a user copy hides the installed one
                seen.push_back(base);
                const auto cs = ColorScheme::load(entry.path());
                schemes.emplace_back(cs && !cs->name().empty() ? cs->name() : base, base);
            }
        }
        std::sort(schemes.begin(), schemes.end());
        GtkListStore* store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
        for (const auto& [name, base] : schemes) {
            GtkTreeIter it;
            gtk_list_store_append(store, &it);
            gchar* escaped = g_markup_escape_text(name.c_str(), -1);
            gtk_list_store_set(store, &it, 0, escaped, 1, base.c_str(), -1);
            g_free(escaped);
        }
        const bool was = loading_;
        loading_ = true;
        set_model(combo, store);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), theme_.color_scheme_basename.c_str());
        loading_ = was;
    }

    // --- colors (Onboard's color grid) --------------------------------------------

    struct ColorState {
        const char* id;
        const char* name;
        KeyState state;
    };
    static const std::vector<ColorState>& color_states()
    {
        static const std::vector<ColorState> states{
            {"normal", "Normal", {}},
            {"hover", "Hover", {{"hover", true}}},
            {"pressed", "Pressed", {{"pressed", true}}},
            {"active", "Active", {{"active", true}}},
            {"locked", "Locked", {{"active", true}, {"locked", true}}},
            {"scanned", "Scanned", {{"scanned", true}}},
        };
        return states;
    }
    static constexpr const char* ELEMENTS[] = {"fill", "stroke", "label"};

    void load_color_scheme()
    {
        scheme_.reset();
        if (const auto file = app_.config().find_color_scheme(theme_.color_scheme_basename))
            if (auto cs = ColorScheme::load(*file))
                scheme_ = std::move(*cs);
    }

    void init_color_buttons()
    {
        GtkWidget* grid = w("color_grid");
        if (!grid || !GTK_IS_GRID(grid))
            return;
        const char* headers[] = {tr("Fill"), tr("Border"), tr("Label")};
        for (int col = 0; col < 3; ++col) {
            GtkWidget* label = gtk_label_new(headers[col]);
            gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
            gtk_grid_attach(GTK_GRID(grid), label, col + 1, 0, 1, 1);
        }
        int row = 1;
        for (const ColorState& cs : color_states()) {
            GtkWidget* label = gtk_label_new(tr(cs.name));
            gtk_widget_set_halign(label, GTK_ALIGN_START);
            gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
            for (int col = 0; col < 3; ++col)
                gtk_grid_attach(GTK_GRID(grid), color_button(ELEMENTS[col], cs.id), col + 1, row, 1, 1);
            ++row;
        }
        GtkWidget* label = gtk_label_new(tr("Background"));
        gtk_widget_set_halign(label, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), color_button("background", "normal"), 1, row, 1, 1);
        gtk_widget_show_all(grid);
        loaders_.push_back([this] { update_color_buttons(); });
    }

    GtkWidget* color_button(const char* element, const char* state_id)
    {
        GtkWidget* b = gtk_color_button_new();
        gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(b), TRUE);
        g_object_set_data(G_OBJECT(b), "element", const_cast<char*>(element));
        g_object_set_data(G_OBJECT(b), "state", const_cast<char*>(state_id));
        g_signal_connect(b, "color-set", G_CALLBACK(+[](GtkColorButton* btn, gpointer d) {
                             auto* self = static_cast<ThemeDialog*>(d);
                             GdkRGBA c;
                             gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(btn), &c);
                             self->color_set(static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "element")),
                                             static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "state")),
                                             Rgba{c.red, c.green, c.blue, c.alpha});
                         }),
                         this);
        color_buttons_.push_back(b);
        return b;
    }

    static const KeyState& state_for(std::string_view id)
    {
        for (const ColorState& cs : color_states())
            if (id == cs.id)
                return cs.state;
        return color_states().front().state;
    }

    void update_color_buttons()
    {
        const bool was = loading_;
        loading_ = true;
        for (GtkWidget* b : color_buttons_) {
            gtk_widget_set_sensitive(b, scheme_.has_value());
            if (!scheme_)
                continue;
            const std::string_view element = static_cast<const char*>(g_object_get_data(G_OBJECT(b), "element"));
            const std::string_view state = static_cast<const char*>(g_object_get_data(G_OBJECT(b), "state"));
            // all flags given, as Onboard's _get_color_state()
            KeyState full{{"prelight", false}, {"pressed", false}, {"active", false}, {"locked", false},
                          {"scanned", false}, {"hover", false}, {"insensitive", false}};
            for (const auto& [k, v] : state_for(state))
                full[k] = v;
            const Rgba c = element == "background" ? scheme_->layer_fill_rgba(0)
                                                   : scheme_->default_key_rgba(element, full);
            const GdkRGBA g{c.r, c.g, c.b, c.a};
            gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(b), &g);
        }
        loading_ = was;
    }

    /// The theme's own custom color scheme, "<theme>-custom", created from
    /// the current one on the first color change (as Onboard).
    bool is_custom_scheme() const
    {
        if (!scheme_)
            return false;
        const fs::path user_dir = app_.config().user_dir() / "themes";
        const std::string base = user_file_.stem().string() + "-custom";
        const std::string b = scheme_->basename();
        return scheme_->filename().parent_path() == user_dir && (b == base || b.starts_with(base + "-"));
    }

    void color_set(const std::string& element, const std::string& state_id, const Rgba& rgba)
    {
        if (!scheme_ || loading_)
            return;
        const fs::path dir = app_.config().user_dir() / "themes";
        if (!is_custom_scheme()) {
            const std::string base = user_file_.stem().string() + "-custom";
            std::string candidate = base;
            std::error_code ec;
            for (int n = 2; fs::exists(dir / (candidate + ".colors"), ec); ++n)
                candidate = base + "-" + std::to_string(n);
            ColorScheme copy = scheme_->clone();
            if (!copy.save(dir / (candidate + ".colors"), theme_.name + " " + tr("Custom Colors")))
                return;
            created_schemes_.push_back(copy.filename());
            scheme_ = std::move(copy);
            theme_.color_scheme_basename = candidate;
            fill_color_schemes();
        }
        else if (!scheme_backups_.contains(scheme_->filename().string()) &&
                 std::find(created_schemes_.begin(), created_schemes_.end(), scheme_->filename()) ==
                     created_schemes_.end()) {
            // a custom scheme from before: Revert restores it
            if (auto content = read_file(scheme_->filename()))
                scheme_backups_[scheme_->filename().string()] = *content;
        }
        ColorScheme before = scheme_->clone();
        if (element == "background")
            scheme_->set_layer_fill_rgba(0, rgba);
        else
            scheme_->set_default_key_rgba(element, state_for(state_id), rgba);
        if (!scheme_->save(scheme_->filename(), scheme_->name())) {
            scheme_ = std::move(before);
            update_color_buttons();
            show_error(std::string(tr("Saving the colors failed:")) + " " + scheme_->filename().string());
            return;
        }
        update_color_buttons();  // states that inherit this color show it too
        changed();
    }

    void show_error(const std::string& message)
    {
        OB_WARN(LOG, message);
        GtkWidget* dialog = w("customize_theme_dialog");
        GtkWidget* md = gtk_message_dialog_new(dialog ? GTK_WINDOW(dialog) : nullptr, GTK_DIALOG_MODAL,
                                               GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", message.c_str());
        gtk_dialog_run(GTK_DIALOG(md));
        gtk_widget_destroy(md);
    }

    // --- font attributes ------------------------------------------------------------

    void init_font_attributes()
    {
        GtkWidget* view = w("font_attributes_view");
        if (!view || !GTK_IS_TREE_VIEW(view))
            return;
        GtkListStore* store = gtk_list_store_new(3, G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING);
        for (const auto& [name, id] : {std::pair{"Bold", "bold"}, {"Italic", "italic"}, {"Condensed", "condensed"}}) {
            GtkTreeIter it;
            gtk_list_store_append(store, &it);
            gtk_list_store_set(store, &it, 0, FALSE, 1, tr(name), 2, id, -1);
        }
        gtk_tree_view_set_model(GTK_TREE_VIEW(view), GTK_TREE_MODEL(store));
        g_object_unref(store);
        GtkCellRenderer* toggle = gtk_cell_renderer_toggle_new();
        gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(view), -1, "", toggle, "active", 0, nullptr);
        gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(view), -1, "", gtk_cell_renderer_text_new(),
                                                    "text", 1, nullptr);
        g_signal_connect(toggle, "toggled", G_CALLBACK(+[](GtkCellRendererToggle*, gchar* path, gpointer d) {
                             auto* self = static_cast<ThemeDialog*>(d);
                             GtkTreeModel* m = gtk_tree_view_get_model(GTK_TREE_VIEW(self->w("font_attributes_view")));
                             GtkTreeIter it;
                             if (!gtk_tree_model_get_iter_from_string(m, &it, path))
                                 return;
                             gboolean on = FALSE;
                             gtk_tree_model_get(m, &it, 0, &on, -1);
                             gtk_list_store_set(GTK_LIST_STORE(m), &it, 0, !on, -1);
                             self->store_font();
                         }),
                         this);
        loaders_.push_back([this, view] {
            PangoFontDescription* fd = pango_font_description_from_string(theme_.key_label_font.c_str());
            const bool attrs[] = {pango_font_description_get_weight(fd) >= PANGO_WEIGHT_BOLD,
                                  pango_font_description_get_style(fd) == PANGO_STYLE_ITALIC,
                                  pango_font_description_get_stretch(fd) == PANGO_STRETCH_CONDENSED};
            pango_font_description_free(fd);
            GtkTreeModel* m = gtk_tree_view_get_model(GTK_TREE_VIEW(view));
            GtkTreeIter it;
            int i = 0;
            for (bool ok = gtk_tree_model_get_iter_first(m, &it); ok && i < 3; ok = gtk_tree_model_iter_next(m, &it))
                gtk_list_store_set(GTK_LIST_STORE(m), &it, 0, attrs[i++], -1);
        });
    }

    /// Family from the combo plus the checked attributes, e.g. "Ubuntu bold".
    void store_font()
    {
        if (loading_)
            return;
        std::string font;
        if (GtkWidget* combo = w("font_combobox"))
            if (const gchar* id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo)))
                font = id;
        if (GtkWidget* view = w("font_attributes_view")) {
            GtkTreeModel* m = gtk_tree_view_get_model(GTK_TREE_VIEW(view));
            GtkTreeIter it;
            for (bool ok = m && gtk_tree_model_get_iter_first(m, &it); ok; ok = gtk_tree_model_iter_next(m, &it)) {
                gboolean on = FALSE;
                gchar* id = nullptr;
                gtk_tree_model_get(m, &it, 0, &on, 2, &id, -1);
                if (on && id)
                    font += (font.empty() ? "" : " ") + std::string(id);
                g_free(id);
            }
        }
        theme_.key_label_font = font;
        changed();
    }

    void init_fonts()
    {
        GtkWidget* combo = w("font_combobox");
        if (!combo)
            return;
        GtkListStore* store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
        GtkTreeIter it;
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, tr("Default"), 1, "", -1);
        PangoFontFamily** families = nullptr;
        int n = 0;
        pango_font_map_list_families(pango_cairo_font_map_get_default(), &families, &n);
        std::vector<std::string> names;
        for (int i = 0; i < n; ++i)
            names.emplace_back(pango_font_family_get_name(families[i]));
        g_free(families);
        std::sort(names.begin(), names.end());
        for (const std::string& name : names) {
            gtk_list_store_append(store, &it);
            gchar* escaped = g_markup_escape_text(name.c_str(), -1);
            gtk_list_store_set(store, &it, 0, escaped, 1, name.c_str(), -1);
            g_free(escaped);
        }
        set_model(combo, store);
        gtk_combo_box_set_id_column(GTK_COMBO_BOX(combo), 1);
        loaders_.push_back([combo, this] {
            // the family part of e.g. "Sans bold"
            PangoFontDescription* fd = pango_font_description_from_string(theme_.key_label_font.c_str());
            const char* family = pango_font_description_get_family(fd);
            if (!family || !gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), family))
                gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
            pango_font_description_free(fd);
        });
        g_signal_connect(combo, "changed", G_CALLBACK(+[](GtkComboBox* c, gpointer d) {
                             auto* self = static_cast<ThemeDialog*>(d);
                             if (self->loading_ || !gtk_combo_box_get_active_id(c))
                                 return;
                             self->store_font();
                         }),
                         this);
    }

    void init_superkey()
    {
        GtkWidget* combo = w("superkey_label_combobox");
        GObject* model = gtk_builder_get_object(builder_, "superkey_label_model");
        GtkWidget* check = w("superkey_label_size_checkbutton");
        if (!combo || !model || !GTK_IS_LIST_STORE(model))
            return;
        gtk_list_store_clear(GTK_LIST_STORE(model));
        for (const auto& [label, descr] : {std::pair{"", "Default"}, std::pair{"⌘", "Command"}}) {
            GtkTreeIter it;
            gtk_list_store_append(GTK_LIST_STORE(model), &it);
            gtk_list_store_set(GTK_LIST_STORE(model), &it, 0, label, 1, tr(descr), -1);
        }
        GtkWidget* entry = gtk_bin_get_child(GTK_BIN(combo));
        loaders_.push_back([this, entry, check] {
            const auto it = theme_.key_label_overrides.find("LWIN");
            if (entry && GTK_IS_ENTRY(entry))
                gtk_entry_set_text(GTK_ENTRY(entry), it != theme_.key_label_overrides.end() ? it->second.label.c_str() : "");
            if (check)
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check),
                                             it != theme_.key_label_overrides.end() && !it->second.group.empty());
        });
        const auto store = +[](gpointer d) {
            auto* self = static_cast<ThemeDialog*>(d);
            if (self->loading_)
                return;
            GtkWidget* combo = self->w("superkey_label_combobox");
            GtkWidget* entry = combo ? gtk_bin_get_child(GTK_BIN(combo)) : nullptr;
            GtkWidget* check = self->w("superkey_label_size_checkbutton");
            const std::string label = entry && GTK_IS_ENTRY(entry) ? gtk_entry_get_text(GTK_ENTRY(entry)) : "";
            const std::string group = check && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check)) ? "super" : "";
            if (label.empty()) {
                self->theme_.key_label_overrides.erase("LWIN");
                self->theme_.key_label_overrides.erase("RWIN");
            }
            else {
                self->theme_.key_label_overrides["LWIN"] = {label, group};
                self->theme_.key_label_overrides["RWIN"] = {label, group};
            }
            self->changed();
        };
        g_signal_connect_swapped(combo, "changed", G_CALLBACK(store), this);
        if (check)
            g_signal_connect_swapped(check, "toggled", G_CALLBACK(store), this);
    }

    void load_widgets()
    {
        const bool was = loading_;
        loading_ = true;
        for (auto& load : loaders_)
            load();
        loading_ = was;
    }

    void update_sensitivity()
    {
        if (GtkWidget* x = w("revert_button"))
            gtk_widget_set_sensitive(x, !(theme_ == original_) || !created_schemes_.empty() ||
                                            !scheme_backups_.empty());
        if (GtkWidget* x = w("gradients_box"))
            gtk_widget_set_sensitive(x, theme_.key_style != KeyStyle::Flat);
        if (GtkWidget* x = w("superkey_label_size_checkbutton"))
            gtk_widget_set_sensitive(x, theme_.key_label_overrides.contains("LWIN"));
    }

    /// Store as user theme and apply right away.
    void changed()
    {
        update_sensitivity();
        if (theme_.save(user_file_)) {
            app_.settings().theme = user_file_.stem().string();
            app_.apply_settings();
        }
    }

    void revert_all()
    {
        theme_ = original_;
        std::error_code ec;
        for (const fs::path& p : created_schemes_)
            fs::remove(p, ec);
        created_schemes_.clear();
        for (const auto& [file, content] : scheme_backups_)
            std::ofstream(file, std::ios::binary | std::ios::trunc) << content;
        scheme_backups_.clear();
        load_color_scheme();
        fill_color_schemes();
        if (backup_) {
            std::ofstream(user_file_, std::ios::binary | std::ios::trunc) << *backup_;
        }
        else {
            fs::remove(user_file_, ec);  // we created it
        }
        app_.apply_settings();
        load_widgets();
        update_sensitivity();
    }

    Application& app_;
    const Theme original_;
    Theme theme_;
    fs::path user_file_;
    std::optional<std::string> backup_;  // user theme content before the dialog
    GtkBuilder* builder_ = nullptr;
    bool loading_ = false;
    std::vector<std::function<void()>> loaders_;
    std::optional<ColorScheme> scheme_;           // the theme's color scheme, for the color buttons
    std::vector<GtkWidget*> color_buttons_;
    std::vector<fs::path> created_schemes_;       // removed again by Revert
    std::map<std::string, std::string> scheme_backups_;  // custom schemes before the dialog
};

std::optional<Theme> current_theme(Application& app)
{
    const auto file = app.config().find_theme(app.settings().theme);
    return file ? Theme::load(*file) : std::nullopt;
}

}  // namespace

bool run_theme_dialog(Application& app, GtkWindow* parent)
{
    auto theme = current_theme(app);
    if (!theme)
        return false;
    const fs::path user_file = app.config().user_dir() / "themes" / (theme->basename() + ".theme");
    ThemeDialog dialog(app, std::move(*theme), user_file);
    return dialog.run(parent);
}

std::string create_theme_copy(Application& app, GtkWindow* parent)
{
    auto theme = current_theme(app);
    if (!theme)
        return {};
    GtkWidget* dialog = gtk_dialog_new_with_buttons(tr("New Theme"), parent, GTK_DIALOG_MODAL, tr("_Cancel"),
                                                    GTK_RESPONSE_CANCEL, tr("_OK"), GTK_RESPONSE_OK, nullptr);
    gtk_window_set_keep_above(GTK_WINDOW(dialog), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 6);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new(tr("Name:")), FALSE, FALSE, 0);
    GtkWidget* entry = gtk_entry_new();
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_entry_set_text(GTK_ENTRY(entry), (theme->name + " 2").c_str());
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_widget_show_all(dialog);
    std::string name;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK)
        name = gtk_entry_get_text(GTK_ENTRY(entry));
    gtk_widget_destroy(dialog);

    // file name from the theme name, like Onboard: no path separators
    std::string base;
    for (char c : name)
        base += (c == '/' || c == '\\') ? '_' : c;
    if (base.empty())
        return {};
    // never overwrite an existing theme: number the copy instead
    const fs::path dir = app.config().user_dir() / "themes";
    std::string unique = base;
    std::error_code ec;
    for (int n = 2; fs::exists(dir / (unique + ".theme"), ec) || app.config().find_theme(unique); ++n)
        unique = base + " " + std::to_string(n);
    theme->name = unique == base ? name : name + unique.substr(base.size());
    if (!theme->save(dir / (unique + ".theme")))
        return {};
    return unique;
}

}  // namespace onboard
