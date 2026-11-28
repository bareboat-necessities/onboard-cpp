// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Keyboard logic: sticky modifiers, key actions and layer switching.

#include "core/keyboard.hpp"
#include "core/layout_loader.hpp"
#include "core/log.hpp"
#include "test.hpp"
#include "core/character_palette.hpp"
#include "core/us_keymap.hpp"

#include <filesystem>
#include <string>
#include <vector>

using namespace onboard;
using onboard::UsKeymap;
namespace fs = std::filesystem;

namespace {

const fs::path data_dir = ONBOARD_SOURCE_DATA_DIR;

/// Records synthesized events as strings, e.g. "+38", "-38", "lock:1".
class FakeVirtKey final : public VirtKey {
public:
    std::vector<std::string> events;

    const char* name() const override { return "fake"; }
    void press_keycode(int kc) override { events.push_back("+" + std::to_string(kc)); }
    void release_keycode(int kc) override { events.push_back("-" + std::to_string(kc)); }
    std::pair<int, uint32_t> keycode_from_keysym(uint32_t keysym) override
    {
        if (keysym >= 'A' && keysym <= 'Z')
            return {static_cast<int>(200 + keysym - 'A'), Mod::SHIFT};
        return {static_cast<int>(100 + (keysym & 0xff)), 0};
    }
    uint32_t keysym_from_unicode(char32_t ch) const override { return static_cast<uint32_t>(ch); }
    void lock_mod(uint32_t m) override { events.push_back("lock:" + std::to_string(m)); }
    void unlock_mod(uint32_t m) override { events.push_back("unlock:" + std::to_string(m)); }
};

struct Fixture {
    Settings settings;
    UsKeymap keymap;
    FakeVirtKey vk;
    Keyboard keyboard{settings};

    explicit Fixture(const char* layout = "Compact.onboard")
    {
        set_log_level(LogLevel::Error);
        LayoutLoadOptions opt;
        opt.keymap = &keymap;
        opt.layout_dirs = {data_dir / "layouts"};
        keyboard.set_virtkey(&vk);
        keyboard.set_layout(load_layout(data_dir / "layouts" / layout, opt), nullptr);
        keyboard.layout()->fit_inside_canvas({0, 0, 1000, 300});
    }

    Key* key(std::string_view id)
    {
        // prefer keys on visible paths (several layers reuse ids)
        Key* fallback = nullptr;
        for (Key* k : keyboard.layout()->item().keys()) {
            if (k->id == id) {
                if (k->is_path_visible())
                    return k;
                fallback = k;
            }
        }
        return fallback;
    }

    void click(std::string_view id, EventType type = EventType::Click)
    {
        Key* k = key(id);
        CHECK(k != nullptr);
        const KeyEvent ev{1, type, false};
        keyboard.key_down(k, nullptr, ev);
        keyboard.key_up(k, nullptr, ev);
    }

    std::string events()
    {
        std::string s;
        for (const auto& e : vk.events)
            s += (s.empty() ? "" : " ") + e;
        vk.events.clear();
        return s;
    }
};

}  // namespace

TEST(letter_sends_press_and_release_on_key_up)
{
    Fixture f;
    Key* a = f.key("AC01");
    f.keyboard.key_down(a, nullptr, {});
    CHECK_EQ(f.events(), std::string(""));  // delayed stroke: nothing on press
    f.keyboard.key_up(a, nullptr, {});
    CHECK_EQ(f.events(), std::string("+38 -38"));
}

TEST(backspace_is_single_stroke)
{
    Fixture f;
    Key* bksp = f.key("BKSP");
    f.keyboard.key_down(bksp, nullptr, {});
    CHECK_EQ(f.events(), std::string("+22"));  // press on down: allows auto-repeat
    f.keyboard.key_up(bksp, nullptr, {});
    CHECK_EQ(f.events(), std::string("-22"));
}

TEST(shift_latches_and_releases_after_one_key)
{
    Fixture f;
    f.click("LFSH");
    Key* shift = f.key("LFSH");
    CHECK(shift->active);
    CHECK(!shift->locked);
    CHECK_EQ(f.keyboard.mod_mask(), Mod::SHIFT);
    CHECK_EQ(f.events(), std::string("+62 lock:1"));

    f.click("AC01");
    CHECK(!shift->active);
    CHECK_EQ(f.keyboard.mod_mask(), 0u);
    CHECK_EQ(f.events(), std::string("+38 -38 unlock:1 -62"));
}

TEST(shift_cycles_latch_lock_off)
{
    Fixture f;
    Key* shift = f.key("LFSH");
    f.click("LFSH");
    CHECK(shift->active && !shift->locked);
    f.click("LFSH");
    CHECK(shift->active && shift->locked);
    f.click("AC01");  // locked: stays active
    CHECK(shift->active && shift->locked);
    CHECK_EQ(f.keyboard.mod_mask(), Mod::SHIFT);
    f.click("LFSH");
    CHECK(!shift->active && !shift->locked);
    CHECK_EQ(f.keyboard.mod_mask(), 0u);
}

TEST(double_click_locks_with_dblclick_behavior)
{
    Fixture f;
    f.settings.sticky_key_behavior = {{"all", "dblclick"}};
    Key* shift = f.key("LFSH");
    f.click("LFSH", EventType::Click);
    CHECK(shift->active && !shift->locked);
    f.click("LFSH", EventType::DoubleClick);
    CHECK(shift->active && shift->locked);
}

TEST(caps_lock_double_stroke)
{
    Fixture f;
    Key* caps = f.key("CAPS");
    f.click("CAPS");
    CHECK(caps->active && caps->locked);  // lock only
    CHECK_EQ(f.events(), std::string("+66 -66 lock:2"));
    f.click("CAPS");
    CHECK(!caps->active);
    CHECK_EQ(f.events(), std::string("+66 -66 unlock:2"));
}

TEST(alt_is_delayed_until_next_key)
{
    Fixture f;
    f.click("LALT");
    // Alt alone must not reach the window manager (move mode)
    CHECK_EQ(f.events(), std::string(""));
    f.click("AC01");
    CHECK_EQ(f.events(), std::string("+64 lock:8 +38 -38 -64 unlock:8"));
}

TEST(layer_switch_and_unlatch)
{
    Fixture f;
    CHECK_EQ(f.keyboard.active_layer_id().value_or(""), std::string("alpha"));
    f.click("layer1");
    CHECK_EQ(f.keyboard.active_layer_id().value_or(""), std::string("numbers"));
    Key* layer1 = f.key("layer1");
    CHECK(layer1->active);

    // any key of the numbers layer switches back to the first layer
    f.click("KP5");
    CHECK_EQ(f.keyboard.active_layer_id().value_or(""), std::string("alpha"));
    CHECK(!layer1->active);
}

TEST(layer_lock_on_second_click)
{
    Fixture f;
    f.click("layer1");
    f.click("layer1");
    CHECK(f.keyboard.layer_locked());
    f.click("KP5");
    CHECK_EQ(f.keyboard.active_layer_id().value_or(""), std::string("numbers"));
    f.click("layer0");
    CHECK_EQ(f.keyboard.active_layer_id().value_or(""), std::string("alpha"));
    CHECK(!f.keyboard.layer_locked());
}

TEST(char_key_types_unicode_with_modifiers)
{
    Fixture f("Phone.onboard");
    f.keyboard.insert_string("aB");
    // 'B' needs shift: locked temporarily around the key press
    CHECK_EQ(f.events(), std::string("+197 -197 lock:1 +201 -201 unlock:1"));
}

TEST(external_modifier_sync)
{
    Fixture f;
    Key* shift = f.key("LFSH");
    f.keyboard.set_modifiers(Mod::SHIFT);  // physical shift pressed
    CHECK(shift->active);
    f.keyboard.set_modifiers(0);
    CHECK(!shift->active);
    CHECK_EQ(f.events(), std::string(""));  // nothing synthesized
}

TEST(long_press_offers_alternatives)
{
    Fixture f;
    struct View : KeyboardView {
        std::vector<std::string> chars;
        void redraw(const std::vector<Key*>&, bool) override {}
        void redraw_all() override {}
        void redraw_labels(bool) override {}
        void show_popup_alternative_chars(Key&, const std::vector<std::string>& c) override { chars = c; }
    } view;
    f.keyboard.register_view(&view);
    Key* e = f.key("AD03");
    e->configure_label(0);
    f.keyboard.key_down(e, &view, {});
    CHECK(f.keyboard.key_long_press(e, &view, 1));
    f.keyboard.key_up(e, &view, {}, false);
    CHECK(!view.chars.empty());
    CHECK_EQ(view.chars.front(), std::string("é"));
    CHECK_EQ(f.events(), std::string(""));  // no 'e' typed
    f.keyboard.deregister_view(&view);
}

TEST(cancelled_single_stroke_key_is_released)
{
    // e.g. a touch cancel on BackSpace: the press went out on key down and
    // must be released even though the key action is cancelled
    Fixture f;
    Key* bksp = f.key("BKSP");
    CHECK(bksp != nullptr);
    f.keyboard.key_down(bksp, nullptr, {});
    f.keyboard.key_up(bksp, nullptr, {}, false);
    CHECK_EQ(f.events(), std::string("+22 -22"));
}

TEST(character_palettes)
{
    Fixture f;
    // Compact has an emoji and a symbol palette on its utils layer
    Key* utils = f.key("layer2");  // utils layer, opens on the emoji page
    CHECK(utils != nullptr);
    f.keyboard.key_down(utils, nullptr, {});
    f.keyboard.key_up(utils, nullptr, {});
    f.keyboard.layout()->fit_inside_canvas({0, 0, 1000, 300});
    f.keyboard.on_layout_fitted();

    std::vector<Key*> headers, chars;
    for (Key* k : f.keyboard.layout()->item().keys()) {
        if (k->id.starts_with("_palette_header") && k->is_path_visible())
            headers.push_back(k);
        if (k->id.starts_with("_palette_character") && k->is_path_visible())
            chars.push_back(k);
    }
    CHECK_EQ(headers.size(), 9u);  // emoji categories
    CHECK(!chars.empty());
    CHECK(chars.size() < 200);  // only the visible part exists
    CHECK(headers.front()->active);

    // a category key scrolls the grid; the header follows
    CharacterPalette* palette = f.keyboard.palette_for_header_key(headers[3]);
    CHECK(palette != nullptr);
    f.keyboard.key_down(headers[3], nullptr, {});
    f.keyboard.key_up(headers[3], nullptr, {});
    CHECK(headers[3]->active);
    CHECK(!headers.front()->active);

    // tapping a character types it (as a string: emoji aren't in keymaps)
    Key* ch = nullptr;
    for (Key* k : f.keyboard.layout()->item().keys())
        if (k->id.starts_with("_palette_character") && k->is_path_visible() && !k->canvas_border_rect().is_empty())
            ch = k;
    CHECK(ch != nullptr);
    f.keyboard.key_down(ch, nullptr, {});
    f.keyboard.key_up(ch, nullptr, {});
    CHECK(!f.events().empty());
}
