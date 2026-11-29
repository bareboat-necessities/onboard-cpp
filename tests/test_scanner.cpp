// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Scanning: chunking of keys and the scan modes.

#include "core/keyboard.hpp"
#include "core/layout_loader.hpp"
#include "core/log.hpp"
#include "core/auto_show_pause.hpp"
#include "core/scanner.hpp"
#include "core/us_keymap.hpp"
#include "test.hpp"

#include <glib.h>

#include <algorithm>
#include <filesystem>

using namespace onboard;
namespace fs = std::filesystem;

namespace {

const fs::path data_dir = ONBOARD_SOURCE_DATA_DIR;

class CountingVirtKey final : public VirtKey {
public:
    std::vector<int> pressed;
    const char* name() const override { return "fake"; }
    void press_keycode(int kc) override { pressed.push_back(kc); }
    void release_keycode(int) override {}
    std::pair<int, uint32_t> keycode_from_keysym(uint32_t keysym) override { return {static_cast<int>(keysym), 0}; }
    uint32_t keysym_from_unicode(char32_t ch) const override { return static_cast<uint32_t>(ch); }
    void lock_mod(uint32_t) override {}
    void unlock_mod(uint32_t) override {}
};

void pump(double seconds)
{
    const gint64 end = g_get_monotonic_time() + static_cast<gint64>(seconds * 1e6);
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(nullptr, FALSE)) {
        }
        g_usleep(2000);
    }
}

struct ScanFixture {
    Settings settings;
    UsKeymap keymap;
    CountingVirtKey vk;
    std::unique_ptr<Keyboard> keyboard;

    explicit ScanFixture(const char* mode)
    {
        set_log_level(LogLevel::Error);
        settings.scanner_enabled = true;
        settings.scanner_mode = mode;
        settings.scanner_feedback_flash = false;
        settings.scanner_interval = 0.02;
        settings.scanner_interval_fast = 0.01;
        keyboard = std::make_unique<Keyboard>(settings);
        keyboard->set_virtkey(&vk);
        LayoutLoadOptions opt;
        opt.keymap = &keymap;
        opt.layout_dirs = {data_dir / "layouts"};
        keyboard->set_layout(load_layout(data_dir / "layouts" / "Compact.onboard", opt), nullptr);
        keyboard->layout()->fit_inside_canvas({0, 0, 1000, 300});
        keyboard->apply_scanner_settings();
    }
    std::vector<Key*> scanned()
    {
        std::vector<Key*> out;
        for (Key* k : keyboard->layout()->item().keys())
            if (k->scanned)
                out.push_back(k);
        return out;
    }
    Scanner& scanner() { return *keyboard->scanner(); }
};

}  // namespace

TEST(chunker_flat_orders_by_rows)
{
    ScanFixture f("Overscan");
    Chunker* c = f.scanner().chunker();
    CHECK(c != nullptr && !c->empty());
    // the first key is top left, the next one to its right
    Key* first = c->key();
    CHECK(first != nullptr);
    c->next();
    Key* second = c->key();
    CHECK(second != nullptr);
    CHECK(second->canvas_border_rect().x > first->canvas_border_rect().x ||
          second->canvas_border_rect().y > first->canvas_border_rect().y);
    // wraps around and counts cycles
    for (int i = 0; i < 500 && c->cycles == 0; ++i)
        c->next();
    CHECK_EQ(c->cycles, 1);
    CHECK(c->key() == first);
}

TEST(chunker_group_descends_into_rows)
{
    ScanFixture f("Stepscan");
    Chunker* c = f.scanner().chunker();
    CHECK(c->can_descend());
    CHECK(c->key() == nullptr);  // a group of rows
    c->highlight_all(false);
    const auto group = c->highlight(true);
    CHECK(group.size() > 1);
    c->highlight(false);
    CHECK(c->descend());
    // single element levels are skipped: eventually a key
    while (c->can_descend())
        c->descend();
    CHECK(c->key() != nullptr);
    CHECK(c->ascend());
}

TEST(stepscan_steps_and_activates)
{
    ScanFixture f("Stepscan");
    const auto first = f.scanned();  // highlighted right away
    CHECK(!first.empty());
    f.scanner().handle_button(1, true);  // step
    f.scanner().handle_button(1, false);
    const auto second = f.scanned();
    CHECK(!second.empty());
    CHECK(second != first);
    f.scanner().handle_button(1, true);  // around to the letters again
    CHECK(f.scanned() == first);
    // activate: group -> row -> key
    for (int i = 0; i < 6 && f.vk.pressed.empty(); ++i)
        f.scanner().handle_button(3, true);
    CHECK(!f.vk.pressed.empty());
}

TEST(directed_scan_moves_in_the_grid)
{
    ScanFixture f("Directed");
    f.settings.scanner_device_button_map = {{1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 5}};  // left, right, up, down, activate
    Chunker* c = f.scanner().chunker();
    Key* start = c->key();
    CHECK(start != nullptr);
    CHECK_EQ(f.scanned().size(), 1u);
    f.scanner().handle_button(2, true);  // right
    Key* right = c->key();
    CHECK(right != start);
    CHECK(right->canvas_border_rect().x > start->canvas_border_rect().x);
    f.scanner().handle_button(4, true);  // down
    Key* below = c->key();
    CHECK(below->canvas_border_rect().y > right->canvas_border_rect().y);
    f.scanner().handle_button(3, true);  // up again
    CHECK(c->key()->canvas_border_rect().y < below->canvas_border_rect().y);
    CHECK_EQ(f.scanned().size(), 1u);
    f.scanner().handle_button(5, true);  // activate
    CHECK(!f.vk.pressed.empty());
}

TEST(autoscan_runs_with_the_timer)
{
    ScanFixture f("Autoscan");
    CHECK(f.scanned().empty());          // idle until the switch
    f.scanner().handle_button(1, true);  // start
    pump(0.05);
    CHECK(!f.scanned().empty());
    f.scanner().handle_button(1, true);  // select the group
    for (int i = 0; i < 4 && f.vk.pressed.empty(); ++i) {
        pump(0.03);
        f.scanner().handle_button(1, true);
    }
    CHECK(!f.vk.pressed.empty());
    // after the maximum number of cycles it stops by itself
    f.scanner().handle_button(1, true);
    pump(3.0);
    CHECK(f.scanned().empty());
}

TEST(overscan_backtracks_then_activates)
{
    ScanFixture f("Overscan");
    Chunker* c = f.scanner().chunker();
    Key* first = c->key();
    CHECK(first != nullptr);
    f.scanner().handle_button(1, true);  // fast forward from the first key
    f.scanner().handle_button(1, true);  // backtrack slowly
    CHECK(c->key() == first);            // no tick yet
    f.scanner().handle_button(1, true);  // activate it
    CHECK_EQ(f.vk.pressed.size(), 1u);
    CHECK(f.scanned().empty());
    CHECK(f.scanner().chunker()->is_reset());
    // with the timer: it moves, and the next press again starts a scan
    f.scanner().handle_button(1, true);
    pump(0.05);
    CHECK_EQ(f.scanned().size(), 1u);
}

TEST(chunker_counts_cycles_on_a_level_of_one)
{
    ScanFixture f("Overscan");
    Chunker one(Chunker::Kind::Flat);
    one.chunk({f.scanner().chunker()->key()});
    one.next();
    CHECK_EQ(one.cycles, 1);
    one.previous();
    CHECK_EQ(one.cycles, 2);
}

TEST(user_scan_enters_a_group_after_a_quick_tap)
{
    ScanFixture f("Autoscan");
    f.settings.scanner_user_scan = true;
    f.keyboard->apply_scanner_settings();
    Chunker* c = f.scanner().chunker();
    f.scanner().handle_button(1, true);  // the first group lights up
    f.scanner().handle_button(1, false); // released before the first tick
    CHECK(!c->can_ascend());
    f.scanner().handle_button(1, true);  // enters that group
    CHECK(c->can_ascend());
    f.scanner().handle_button(1, false);
}

TEST(bindings_of_other_modes_are_ignored)
{
    // default bindings: button 1 steps, button 3 activates
    ScanFixture directed("Directed");
    Key* start = directed.scanner().chunker()->key();
    directed.scanner().handle_button(1, true);  // Step: Directed has none
    CHECK(directed.vk.pressed.empty());
    CHECK(directed.scanner().chunker()->key() == start);
    directed.scanner().handle_button(3, true);  // Activate
    CHECK_EQ(directed.vk.pressed.size(), 1u);
    CHECK_EQ(directed.scanned().size(), 1u);  // highlighted again afterwards

    ScanFixture autoscan("Autoscan");
    autoscan.scanner().handle_button(3, true);  // Activate: Autoscan only steps
    pump(0.05);
    CHECK(autoscan.scanned().empty());
}

TEST(stepscan_shows_the_position_after_the_flash)
{
    ScanFixture f("Stepscan");
    f.settings.scanner_feedback_flash = true;
    for (int i = 0; i < 6 && f.vk.pressed.empty(); ++i) {
        f.scanner().handle_button(3, true);
        pump(Scanner::ACTIVATION_FLASH_INTERVAL * (Scanner::ACTIVATION_FLASH_COUNT + 2));
    }
    CHECK(!f.vk.pressed.empty());
    CHECK_EQ(f.scanned().size(), 1u);
}

TEST(auto_show_pause_after_physical_keys)
{
    AutoShowPause p;
    CHECK(!p.is_paused());
    // generous times: emulated CI builds are slow
    CHECK(p.on_physical_key(1.0));   // the first key hides the keyboard
    CHECK(p.is_paused());
    CHECK(!p.on_physical_key(1.0));  // further keys only extend the pause
    pump(0.3);
    CHECK(!p.on_physical_key(1.0));  // extended: paused until 1.3 s
    pump(0.8);
    CHECK(p.is_paused());
    pump(0.8);
    CHECK(!p.is_paused());           // over

    CHECK(p.on_physical_key(-1));     // until shown by hand
    pump(0.05);
    CHECK(p.is_paused());
    p.resume();
    CHECK(!p.is_paused());

    CHECK(p.on_physical_key(0));      // "never": hide on every key, no pause
    CHECK(!p.is_paused());
    CHECK(p.on_physical_key(0));
}
