// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Typing assistance on the keyboard: suggestion keys, completion, learning,
// spelling corrections and punctuation assistance.

#include "core/keyboard.hpp"
#include "core/layout_loader.hpp"
#include "core/log.hpp"
#include "core/us_keymap.hpp"
#include "core/word_suggestions.hpp"
#include "test.hpp"

#include <glib.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <map>

using namespace onboard;
namespace fs = std::filesystem;

namespace {

const fs::path data_dir = ONBOARD_SOURCE_DATA_DIR;

class RecordingVirtKey final : public VirtKey {
public:
    std::vector<std::string> events;
    const char* name() const override { return "fake"; }
    void press_keycode(int kc) override { events.push_back("+" + std::to_string(kc)); }
    void release_keycode(int) override {}
    std::pair<int, uint32_t> keycode_from_keysym(uint32_t keysym) override
    {
        if (keysym == 0xff08)
            return {22, 0};  // BackSpace
        return {static_cast<int>(1000 + keysym), 0};
    }
    uint32_t keysym_from_unicode(char32_t ch) const override { return static_cast<uint32_t>(ch); }
    void lock_mod(uint32_t) override {}
    void unlock_mod(uint32_t) override {}

    /// Typed text: unicode keysyms as characters, BackSpace as '<'.
    std::string text()
    {
        std::string s;
        for (const auto& e : events) {
            const int kc = std::stoi(e.substr(1));
            if (kc == 22)
                s += '<';
            else if (kc >= 1000)
                s += static_cast<char>(kc - 1000);
            else
                s += "[" + std::to_string(kc) + "]";
        }
        events.clear();
        return s;
    }
};

class FakeTextContext final : public TextContext {
public:
    std::optional<State> state;
    bool password = false;
    std::optional<State> read() override { return state; }
    std::string read_document(std::size_t) override { return state ? state->before : ""; }
    bool is_password() const override { return password; }
    void set(const std::string& before)
    {
        state = State{};
        state->before = before;
    }
};

class FakeSpellChecker final : public SpellChecker {
public:
    std::map<std::string, std::vector<std::string>> misspelled{{"teh", {"the", "ten"}}, {"jupiter", {"Jupiter"}}};
    bool set_language(const std::string&) override { return true; }
    std::optional<std::vector<std::string>> check(const std::string& word) override
    {
        const auto it = misspelled.find(word);
        if (it == misspelled.end())
            return std::nullopt;
        return it->second;
    }
};

void pump()
{
    for (int i = 0; i < 20; ++i) {
        while (g_main_context_iteration(nullptr, FALSE)) {
        }
        g_usleep(5000);
    }
}

struct WsFixture {
    Settings settings;
    UsKeymap keymap;
    RecordingVirtKey vk;
    std::unique_ptr<Keyboard> keyboard;
    fs::path user_dir;

    explicit WsFixture(TextContext* context = nullptr, SpellChecker* checker = nullptr)
    {
        set_log_level(LogLevel::Error);
        settings.word_suggestions_enabled = true;
        settings.active_language = "en_US";
        user_dir = fs::path(g_get_tmp_dir()) / ("onboard-cpp-ws-" + std::to_string(getpid()));
        fs::remove_all(user_dir);
        keyboard = std::make_unique<Keyboard>(settings);
        WordSuggestions& ws = keyboard->word_suggestions();
        ws.set_model_dirs(data_dir / "models", user_dir);
        ws.text_extents = [](const std::string& s) {
            return Point{0.6 * static_cast<double>(g_utf8_strlen(s.c_str(), -1)), 1.2};
        };
        ws.set_text_context(context);
        ws.set_spell_checker(checker);
        keyboard->set_virtkey(&vk);
        LayoutLoadOptions opt;
        opt.keymap = &keymap;
        opt.layout_dirs = {data_dir / "layouts"};
        keyboard->set_layout(load_layout(data_dir / "layouts" / "Compact.onboard", opt), nullptr);
        keyboard->layout()->fit_inside_canvas({0, 0, 1000, 300});
        keyboard->on_layout_fitted();
    }
    ~WsFixture()
    {
        keyboard->word_suggestions().set_text_context(nullptr);
        keyboard.reset();
        fs::remove_all(user_dir);
    }

    Key* key(std::string_view id)
    {
        for (Key* k : keyboard->layout()->item().keys())
            if (k->id == id && k->is_path_visible())
                return k;
        return nullptr;
    }
    void click(std::string_view id)
    {
        Key* k = key(id);
        CHECK(k != nullptr);
        if (!k)
            return;
        const KeyEvent ev{1, EventType::Click, false};
        keyboard->key_down(k, nullptr, ev);
        keyboard->key_up(k, nullptr, ev);
        pump();
    }
    std::vector<std::string> visible_predictions()
    {
        std::vector<std::string> out;
        for (Key* k : keyboard->layout()->item().keys())
            if (k->is_prediction_key() && k->is_path_visible())
                out.push_back(k->label);
        return out;
    }
};

}  // namespace

TEST(word_suggestions_complete_typed_words)
{
    WsFixture f;
    f.click("AD05");  // t
    f.click("AC06");  // h
    CHECK_EQ(f.keyboard->word_suggestions().typed_context(), std::string("th"));
    const auto shown = f.visible_predictions();
    CHECK(!shown.empty());
    CHECK(shown.size() <= 5u);
    CHECK_EQ(shown.front(), std::string("the"));
    f.vk.text();
    f.click("prediction0");
    CHECK_EQ(f.vk.text(), std::string("e "));  // the remainder and a separator
    CHECK_EQ(f.keyboard->word_suggestions().typed_context(), std::string("the "));
}

TEST(word_suggestions_scroll_buttons)
{
    WsFixture f;
    f.click("AD05");
    Key* next = f.key("next-predictions");
    CHECK(next != nullptr);  // more choices than fit
    const auto first_page = f.visible_predictions();
    f.click("next-predictions");
    const auto second_page = f.visible_predictions();
    CHECK(!second_page.empty());
    CHECK(second_page.front() != first_page.front());
    CHECK(f.key("previous-predictions") != nullptr);
    f.click("previous-predictions");
    CHECK((f.visible_predictions() == first_page));
}

TEST(word_suggestions_navigation_resets_typed_context)
{
    WsFixture f;
    f.click("AD05");
    CHECK_EQ(f.keyboard->word_suggestions().typed_context(), std::string("t"));
    f.click("BKSP");
    CHECK_EQ(f.keyboard->word_suggestions().typed_context(), std::string(""));
    f.click("AD05");
    f.click("LEFT");
    CHECK_EQ(f.keyboard->word_suggestions().typed_context(), std::string(""));
    CHECK(f.visible_predictions().empty());
}

TEST(word_suggestions_punctuation_assistance)
{
    WsFixture f;
    f.click("AD05");
    f.click("AC06");
    f.click("prediction0");
    f.vk.text();
    f.click("AB09");  // '.' after the added space: "the ." -> "the. "
    CHECK_EQ(f.vk.text(), std::string("<[60] "));
}

TEST(word_suggestions_learn_from_atspi_context)
{
    FakeTextContext ctx;
    WsFixture f(&ctx);
    ctx.set("Hello zorgl");
    f.click("SPCE");  // completes "zorgl": learned with its history
    ctx.set("Hello ");
    f.keyboard->invalidate_context_ui();
    f.keyboard->commit_ui_updates();
    const auto shown = f.visible_predictions();
    CHECK(!shown.empty() && shown.front() == "zorgl");

    // never in password entries
    ctx.password = true;
    f.keyboard->invalidate_context_ui();
    f.keyboard->commit_ui_updates();
    CHECK(f.visible_predictions().empty());
}

TEST(word_suggestions_spelling_corrections)
{
    FakeTextContext ctx;
    FakeSpellChecker checker;
    WsFixture f(&ctx, &checker);
    ctx.set("I saw teh ");
    f.keyboard->invalidate_context_ui();
    f.keyboard->commit_ui_updates();
    WordSuggestions& ws = f.keyboard->word_suggestions();
    CHECK((ws.correction_choices() == std::vector<std::string>{"the", "ten"}));
    CHECK(f.key("correction0") != nullptr);
    CHECK(f.key("expand-corrections") != nullptr);
    f.vk.text();
    f.click("correction0");
    CHECK_EQ(f.vk.text(), std::string("<<<<the "));
}

TEST(word_suggestions_auto_capitalization)
{
    FakeTextContext ctx;
    FakeSpellChecker checker;
    WsFixture f(&ctx, &checker);
    f.settings.auto_capitalization = true;
    ctx.set("we saw jupiter");
    f.vk.text();
    f.click("SPCE");
    CHECK_EQ(f.vk.text(), std::string("<<<<<<<Jupiter[65]"));
}

TEST(word_suggestions_language_selection)
{
    WsFixture f;
    WordSuggestions& ws = f.keyboard->word_suggestions();
    const auto langs = ws.languages();
    CHECK(std::find(langs.begin(), langs.end(), "de_DE") != langs.end());
    ws.set_language("de_DE");
    CHECK_EQ(ws.language(), std::string("de_DE"));
    CHECK_EQ(f.settings.recent_languages.front(), std::string("de_DE"));
    f.click("AD05");  // t
    f.click("AC09");  // l -> no, keep it simple: "t" alone
    CHECK_EQ(language_code("de_DE"), std::string("de"));
    CHECK_EQ(language_display_name("en_GB"), std::string("English (UK)"));
    CHECK_EQ(language_display_name("eo_XX"), std::string("Esperanto"));
    CHECK(f.key("language") != nullptr);
    CHECK_EQ(f.key("language")->label, std::string("De"));
}

TEST(word_predictor_user_model_persists)
{
    const fs::path dir = fs::path(g_get_tmp_dir()) / ("onboard-cpp-wp-" + std::to_string(getpid()));
    fs::remove_all(dir);
    {
        WordPredictor p(data_dir / "models", dir);
        p.set_language("en_US");
        p.learn_last_ngrams({"<s>", "frobnicate"}, true, true);
        CHECK(p.word_exists("frobnicate"));
    }  // saved on destruction
    CHECK(fs::exists(dir / "en_US.lm"));
    {
        WordPredictor p(data_dir / "models", dir);
        p.set_language("en_US");
        CHECK(p.word_exists("frobnicate"));
        const auto c = p.predict("frobn", 3, 0);
        CHECK(!c.empty() && c.front() == "frobnicate");
    }
    fs::remove_all(dir);
}
