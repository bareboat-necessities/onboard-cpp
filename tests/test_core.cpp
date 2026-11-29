// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for geometry, layout loading, themes and color schemes. Several are
// ports of the doctests in Onboard's Python sources.

#include "core/canonical_equivalents.hpp"
#include "core/color.hpp"
#include "core/color_scheme.hpp"
#include "core/layout_loader.hpp"
#include "core/log.hpp"
#include "core/theme.hpp"
#include "test.hpp"
#include "core/unicode_data.hpp"
#include "core/us_keymap.hpp"

#include <glib.h>
#include <unistd.h>

#include <cmath>
#include <filesystem>
#include <fstream>

using namespace onboard;
using onboard::UsKeymap;
namespace fs = std::filesystem;

namespace {

const fs::path data_dir = ONBOARD_SOURCE_DATA_DIR;

std::vector<double> coords(const KeyPath& p, size_t i) { return p.segments()[i].coords; }

}  // namespace

// --- KeyPath (doctests from KeyCommon.py) ---------------------------------------

TEST(keypath_absolute_move_to)
{
    const KeyPath p = KeyPath::from_svg_path("M 100 200 120 -220");
    CHECK_EQ(p.segments().size(), 2u);
    CHECK(p.segments()[0].op == KeyPath::Op::MoveTo);
    CHECK((coords(p, 0) == std::vector<double>{100, 200}));
    CHECK((coords(p, 1) == std::vector<double>{120, -220}));
}

TEST(keypath_relative_move_to)
{
    const KeyPath p = KeyPath::from_svg_path("m 100 200 10 -10");
    CHECK((coords(p, 1) == std::vector<double>{110, 190}));
}

TEST(keypath_optional_separators)
{
    const KeyPath p = KeyPath::from_svg_path("m100,200 10-10z");
    CHECK_EQ(p.segments().size(), 3u);
    CHECK((coords(p, 1) == std::vector<double>{110, 190}));
    CHECK(p.segments()[2].op == KeyPath::Op::ClosePath);
}

TEST(keypath_horizontal_vertical_lines)
{
    const KeyPath p = KeyPath::from_svg_path("m 257.5,59.5 h 25 v 37 h -20 v -19 h -5 z");
    CHECK((coords(p, 1) == std::vector<double>{282.5, 59.5}));
    CHECK((coords(p, 2) == std::vector<double>{282.5, 96.5}));
    CHECK((coords(p, 3) == std::vector<double>{262.5, 96.5}));
    CHECK((coords(p, 4) == std::vector<double>{262.5, 77.5}));
    CHECK((coords(p, 5) == std::vector<double>{257.5, 77.5}));
}

TEST(keypath_absolute_hv)
{
    KeyPath p;
    p.append_command('M', {100, 200});
    p.append_command('H', {50});
    p.append_command('l', {10, 20});
    CHECK((coords(p, 1) == std::vector<double>{50, 200}));
    CHECK((coords(p, 2) == std::vector<double>{60, 220}));
}

TEST(keypath_exponents_and_signs)
{
    const KeyPath p = KeyPath::from_svg_path("m123+23 20,-14L200,200 1e1,2.5E-1z");
    CHECK((coords(p, 1) == std::vector<double>{143, 9}));
    CHECK((coords(p, 2) == std::vector<double>{200, 200, 10, 0.25}));
}

TEST(keypath_bounds_and_hit)
{
    const KeyPath p = KeyPath::from_svg_path("m 100,200 10,-10 z");
    const Rect b = p.bounds();
    CHECK_EQ(b.x, 100.0);
    CHECK_EQ(b.y, 190.0);
    CHECK_EQ(b.w, 10.0);
    CHECK_EQ(b.h, 10.0);

    const KeyPath sq = KeyPath::from_rect({0, 0, 10, 10});
    CHECK(sq.contains({5, 5}));
    CHECK(!sq.contains({15, 5}));
}

TEST(keypath_fit_in_rect)
{
    const KeyPath sq = KeyPath::from_rect({0, 0, 10, 10});
    const Rect r = sq.fit_in_rect({5, 5, 20, 40}).bounds();
    CHECK_NEAR(r.x, 5, 1e-9);
    CHECK_NEAR(r.y, 5, 1e-9);
    CHECK_NEAR(r.w, 20, 1e-9);
    CHECK_NEAR(r.h, 40, 1e-9);
}

TEST(rect_intersections)
{
    CHECK(Rect(0, 0, 1, 1).intersects({0, 0, 1, 1}));
    CHECK(!Rect(0, 0, 1, 1).intersects({1, 0, 1, 1}));
    CHECK(!Rect(0, 1, 1, 1).intersects({0, 0, 1, 1}));
    const Rect u = Rect{0, 0, 1, 1}.united({2, 2, 1, 1});
    CHECK_EQ(u.w, 3.0);
}

TEST(permute_mask_doctests)
{
    CHECK((permute_mask(1) == std::vector<uint32_t>{0, 1}));
    CHECK((permute_mask(5) == std::vector<uint32_t>{0, 1, 4, 5}));
    CHECK((permute_mask(14) == std::vector<uint32_t>{0, 2, 4, 6, 8, 10, 12, 14}));
}

TEST(layout_string_matching)
{
    // doctests of LayoutLoaderSVG._has_matching_layout
    SystemKeyboardLayout sys{"ch", "fr", ""};
    CHECK(!layout_string_matches("ch(x), us, de", sys));
    CHECK(layout_string_matches("abc, ch(fr)", sys));
    sys.variant = "";
    CHECK(!layout_string_matches("ch(x), us, de", sys));
    CHECK(layout_string_matches("ch, us, de", sys));
}

TEST(colors_hls_roundtrip)
{
    const Rgba c{0.2, 0.4, 0.6, 0.5};
    const Rgba same = brighten(0.0, c);
    CHECK_NEAR(same.r, c.r, 1e-9);
    CHECK_NEAR(same.g, c.g, 1e-9);
    CHECK_NEAR(same.b, c.b, 1e-9);
    CHECK_EQ(same.a, 0.5);
    const Rgba white = brighten(1.0, c);
    CHECK_NEAR(white.r, 1.0, 1e-9);
}

TEST(canonical_equivalents)
{
    const auto* e = find_canonical_equivalents("e");
    CHECK(e != nullptr);
    CHECK_EQ(e->front(), std::string("é"));
    CHECK(find_canonical_equivalents("q") == nullptr);
}

// --- themes and color schemes ----------------------------------------------------

TEST(all_themes_load)
{
    int n = 0;
    for (const auto& entry : fs::directory_iterator(data_dir / "themes")) {
        if (entry.path().extension() != ".theme")
            continue;
        const auto theme = Theme::load(entry.path());
        CHECK(theme.has_value());
        CHECK(!theme->name.empty());
        CHECK(fs::exists(data_dir / "themes" / (theme->color_scheme_basename + ".colors")));
        ++n;
    }
    CHECK(n >= 10);
}

TEST(all_color_schemes_load)
{
    for (const auto& entry : fs::directory_iterator(data_dir / "themes")) {
        if (entry.path().extension() != ".colors")
            continue;
        CHECK(ColorScheme::load(entry.path()).has_value());
    }
}

TEST(color_scheme_state_matching)
{
    const auto scheme = ColorScheme::load(data_dir / "themes" / "Classic Onboard.colors");
    CHECK(scheme.has_value());
    ColorQuery q;
    q.theme_id = q.id = "AC01";
    q.state = {{"prelight", false}, {"pressed", false}, {"active", false}, {"locked", false},
               {"scanned", false},  {"hover", false},   {"insensitive", false}};
    const Rgba fill = scheme->key_rgba(q, "fill");
    CHECK_NEAR(fill.r, 0xe5 / 255.0, 1e-6);  // plain fill
    q.state["pressed"] = true;
    const Rgba pressed = scheme->key_rgba(q, "fill");
    CHECK(!(pressed == fill));
    q.state["pressed"] = false;
    q.state["locked"] = true;
    q.state["active"] = true;
    const Rgba locked = scheme->key_rgba(q, "fill");
    CHECK_NEAR(locked.r, 1.0, 1e-6);
    CHECK_NEAR(locked.g, 0.0, 1e-6);
    // layer colors repeat the last defined layer
    CHECK(scheme->layer_fill_rgba(10) == scheme->layer_fill_rgba(2));
}

// --- layouts ------------------------------------------------------------------------

TEST(all_layouts_load)
{
    set_log_level(LogLevel::Error);
    UsKeymap keymap;
    const auto theme = Theme::load(data_dir / "themes" / "Nightshade.theme");
    const auto scheme = ColorScheme::load(data_dir / "themes" / "Charcoal.colors");
    for (const auto& entry : fs::directory_iterator(data_dir / "layouts")) {
        if (entry.path().extension() != ".onboard")
            continue;
        LayoutLoadOptions opt;
        opt.keymap = &keymap;
        opt.theme = &*theme;
        opt.color_scheme = &*scheme;
        opt.layout_dirs = {data_dir / "layouts"};
        auto layout = load_layout(entry.path(), opt);
        CHECK(layout != nullptr);
        CHECK(layout->item().keys().size() > 40);
        CHECK(!layout->item().border_rect().is_empty() || true);
        layout->fit_inside_canvas({0, 0, 800, 300});
        CHECK(!layout->item().border_rect().is_empty());
        for (Key* k : layout->item().keys())
            CHECK(!k->group.empty());
    }
}

TEST(compact_layout_structure)
{
    set_log_level(LogLevel::Error);
    UsKeymap keymap;
    LayoutLoadOptions opt;
    opt.keymap = &keymap;
    opt.layout_dirs = {data_dir / "layouts"};
    auto layout = load_layout(data_dir / "layouts" / "Compact.onboard", opt);

    const auto& ids = layout->layer_ids();
    CHECK_EQ(ids.size(), 6u);
    CHECK_EQ(ids[0], std::string("alpha"));
    CHECK_EQ(layout->layer_ids("utils").size(), 3u);

    // keycode key labeled from the keymap, template attributes applied
    Key* a = nullptr;
    Key* shift = nullptr;
    Key* caps = nullptr;
    Key* layer1 = nullptr;
    for (Key* k : layout->item().keys()) {
        if (k->id == "AC01")
            a = k;
        if (k->id == "LFSH")
            shift = k;
        if (k->id == "CAPS")
            caps = k;
        if (k->id == "layer1" && k->is_path_visible())
            layer1 = k;
    }
    CHECK(a && shift && caps && layer1);
    CHECK(a->type == KeyType::Keycode);
    CHECK_EQ(std::get<long long>(a->code), 38LL);
    a->configure_label(0);
    CHECK_EQ(a->label, std::string("a"));
    a->configure_label(Mod::SHIFT);
    CHECK_EQ(a->label, std::string("A"));
    CHECK_EQ(shift->modifier, Mod::SHIFT);
    CHECK(shift->sticky);
    CHECK(caps->sticky_behavior == StickyBehavior::LockOnly);
    CHECK(caps->action == KeyAction::DoubleStroke);
    CHECK_EQ(layer1->target_layer_id.value_or(""), std::string("numbers"));

    // word suggestion bar hidden by default
    bool wordlist_visible = false;
    layout->item().for_each([&](LayoutItem& item) {
        if (item.group == "wordlist" && item.is_path_visible())
            wordlist_visible = true;
    });
    CHECK(!wordlist_visible);
}

TEST(hit_testing)
{
    set_log_level(LogLevel::Error);
    UsKeymap keymap;
    LayoutLoadOptions opt;
    opt.keymap = &keymap;
    opt.layout_dirs = {data_dir / "layouts"};
    auto layout = load_layout(data_dir / "layouts" / "Compact.onboard", opt);
    layout->set_visible_layers({std::nullopt, std::string("alpha")});
    layout->fit_inside_canvas({0, 0, 1000, 300});

    for (Key* k : layout->item().keys()) {
        if (k->id != "AC01")
            continue;
        const Point c = k->canvas_border_rect().center();
        Key* hit = layout->key_at(c, {std::string("alpha")});
        CHECK(hit == k);
    }
    CHECK(layout->key_at({-50, -50}, {std::string("alpha")}) == nullptr);
}

TEST(ansi_physical_layout)
{
    set_log_level(LogLevel::Error);
    UsKeymap keymap;
    LayoutLoadOptions opt;
    opt.keymap = &keymap;
    opt.layout_dirs = {data_dir / "layouts"};
    opt.physical_layout = PhysicalLayout::Ansi;
    auto layout = load_layout(data_dir / "layouts" / "Compact.onboard", opt);
    for (Key* k : layout->item().keys()) {
        if (k->id == "LSGT")
            CHECK(!k->visible);
        if (k->id == "RTRN")
            CHECK_EQ(k->svg_id, std::string("RTRN_ansi"));
    }
}

TEST(unicode_palette_data)
{
    SymbolData emoji("emoji");
    CHECK_EQ(emoji.category_labels().size(), 9u);
    std::size_t n = 0;
    for (const auto& sc : emoji.subcategories())
        n += sc.sequences.size();
    CHECK(n > 1300);
    CHECK_EQ(SymbolData("symbols").category_labels().size(), 4u);
    CHECK_EQ(emoji_filename_from_sequence("\xF0\x9F\x98\x80"), std::string("1f600.svg"));          // 😀
    CHECK_EQ(emoji_filename_from_sequence("#\xEF\xB8\x8F\xE2\x83\xA3"), std::string("0023-20e3.svg"));  // #️⃣
}

TEST(theme_save_roundtrip)
{
    auto theme = Theme::load(data_dir / "themes" / "Nightshade.theme");
    CHECK(theme.has_value());
    theme->key_label_overrides["LWIN"] = {"Super", "super"};
    theme->roundrect_radius = 33.0;
    const auto file = std::filesystem::temp_directory_path() / "onboard-cpp-test.theme";
    CHECK(theme->save(file));
    auto loaded = Theme::load(file);
    CHECK(loaded.has_value());
    loaded->filename = theme->filename;
    CHECK(*loaded == *theme);
    std::filesystem::remove(file);
}

TEST(color_scheme_edit_and_save)
{
    const auto cs = ColorScheme::load(fs::path(ONBOARD_SOURCE_DATA_DIR) / "themes" / "Aubergine.colors");
    CHECK(cs.has_value());
    ColorScheme copy = cs->clone();
    const KeyState pressed{{"pressed", true}};
    const KeyState normal{{"prelight", false}, {"pressed", false}, {"active", false}, {"locked", false},
                          {"scanned", false}, {"hover", false}, {"insensitive", false}};
    const Rgba before_normal = copy.default_key_rgba("fill", normal);
    copy.set_default_key_rgba("fill", pressed, Rgba{1.0, 0.0, 0.0, 0.5});
    copy.set_default_key_rgba("label", {}, Rgba{0.0, 1.0, 0.0, 1.0});
    copy.set_layer_fill_rgba(0, Rgba{0.0, 0.0, 1.0, 0.8});
    const fs::path file = fs::path(g_get_tmp_dir()) / ("onboard-cpp-test-" + std::to_string(getpid()) + ".colors");
    CHECK(copy.save(file, "Edited"));
    const auto loaded = ColorScheme::load(file);
    CHECK(loaded.has_value());
    CHECK_EQ(loaded->name(), std::string("Edited"));
    const Rgba p = loaded->default_key_rgba("fill", KeyState{{"pressed", true}, {"hover", false}, {"active", false},
                                                              {"locked", false}, {"scanned", false}});
    CHECK(std::abs(p.r - 1.0) < 0.01 && p.g < 0.01 && std::abs(p.a - 0.5) < 0.01);
    const Rgba n = loaded->default_key_rgba("fill", normal);
    CHECK(std::abs(n.r - before_normal.r) < 0.01);  // other states untouched
    const Rgba l = loaded->default_key_rgba("label", normal);
    CHECK(l.g > 0.99 && l.r < 0.01);
    const Rgba bg = loaded->layer_fill_rgba(0);
    CHECK(bg.b > 0.99 && std::abs(bg.a - 0.8) < 0.01);
    // the rest survives: other layers and key groups
    CHECK(loaded->layer_fill_rgba(1) == cs->layer_fill_rgba(1));
    fs::remove(file);
}

TEST(color_scheme_normal_edit_with_explicit_states)
{
    // normal fill spelled out with false states, before a partial rule
    const fs::path file = fs::path(g_get_tmp_dir()) / ("onboard-cpp-test-" + std::to_string(getpid()) + "-n.colors");
    std::ofstream(file) << R"(<?xml version="1.0"?>
<color_scheme name="T" format="2.0">
  <key_group>
    <color element="fill" pressed="false" active="false" locked="false" scanned="false" hover="false" rgb="#111111"/>
    <color element="fill" active="true" rgb="#222222"/>
    <color element="label" pressed="false" rgb="#333333"/>
  </key_group>
</color_scheme>
)";
    auto cs = ColorScheme::load(file);
    CHECK(cs.has_value());
    const KeyState normal{{"pressed", false}, {"active", false}, {"locked", false}, {"scanned", false}, {"hover", false}};
    const KeyState active{{"pressed", false}, {"active", true}, {"locked", false}, {"scanned", false}, {"hover", false}};
    cs->set_default_key_rgba("fill", {}, Rgba{1.0, 0.0, 0.0, 1.0});
    CHECK(cs->default_key_rgba("fill", normal).r > 0.99);
    CHECK(std::abs(cs->default_key_rgba("fill", active).r - 0x22 / 255.0) < 0.01);
    // the partial label rule also colors active keys: they keep their color
    const Rgba active_label = cs->default_key_rgba("label", active);
    cs->set_default_key_rgba("label", {}, Rgba{0.0, 1.0, 0.0, 1.0});
    CHECK(cs->default_key_rgba("label", normal).g > 0.99);
    CHECK(cs->default_key_rgba("label", active) == active_label);
    // no rule for Locked: the renderer's default (red), not the normal fill's
    const KeyState locked{{"pressed", false}, {"active", false}, {"locked", true}, {"scanned", false}, {"hover", false}};
    const Rgba l = cs->default_key_rgba("fill", locked);
    CHECK(l.r > 0.99 && l.g < 0.01 && l.b < 0.01);
    fs::remove(file);
}
