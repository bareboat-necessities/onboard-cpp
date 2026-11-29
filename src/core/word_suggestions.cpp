// Copyright © 2012-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "word_suggestions.hpp"

#include "config.hpp"
#include "keyboard.hpp"
#include "layout.hpp"
#include "layout_loader.hpp"
#include "log.hpp"
#include "tokenizer.hpp"
#include "util.hpp"

#include <glib.h>

#include <algorithm>
#include <cstdlib>
#include <set>

namespace onboard {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view LOG = "WordSuggestions";
constexpr const char* SUGGESTIONS_GROUP = "_suggestion_";
constexpr double WORDLIST_LABEL_MARGIN = 2.0;
constexpr double WORDLIST_BUTTON_SPACING = 0.5;
constexpr double WORDLIST_ENTRY_SPACING = 1.0;
constexpr std::size_t CONTEXT_CHARS = 256;
constexpr std::size_t DOCUMENT_BYTES = 4096;
constexpr uint32_t KEYSYM_BACKSPACE = 0xff08;

const std::vector<std::string> HIDEABLE_BUTTONS{"previous-predictions", "next-predictions", "pause-learning",
                                                "language", "hide"};
constexpr std::string_view PUNCTUATION_CAPITALIZE = ".?!";
constexpr std::string_view PUNCTUATION_NO_CAPITALIZE = ",:;)}]\"'";

bool has(const std::vector<std::string>& v, const std::string& s)
{
    return std::find(v.begin(), v.end(), s) != v.end();
}

bool ends_with_word_char(std::string_view s)
{
    if (s.empty())
        return false;
    const char* p = g_utf8_find_prev_char(s.data(), s.data() + s.size());
    if (!p)
        return false;
    const gunichar c = g_utf8_get_char(p);
    return g_unichar_isalnum(c) || c == '_' || c == '\'' || c == '-';
}

std::size_t utf8_chars(std::string_view s) { return static_cast<std::size_t>(g_utf8_strlen(s.data(), static_cast<gssize>(s.size()))); }

std::string capitalize(std::string_view word)
{
    if (word.empty())
        return {};
    const gunichar c = g_utf8_get_char(word.data());
    char buf[8];
    const int n = g_unichar_to_utf8(g_unichar_totitle(c), buf);
    return std::string(buf, static_cast<std::size_t>(n)) + std::string(word.substr(g_utf8_next_char(word.data()) - word.data()));
}

bool starts_upper(std::string_view word)
{
    return !word.empty() && g_unichar_isupper(g_utf8_get_char_validated(word.data(), static_cast<gssize>(word.size())));
}

std::string fold_lower(std::string_view s)
{
    gchar* l = g_utf8_strdown(s.data(), static_cast<gssize>(s.size()));
    std::string out(l);
    g_free(l);
    return out;
}

/// Levenshtein distance over code points, for auto-correction.
std::size_t string_distance(std::string_view a, std::string_view b)
{
    const std::vector<char32_t> s = utf8_decode(a), t = utf8_decode(b);
    std::vector<std::size_t> prev(t.size() + 1), cur(t.size() + 1);
    for (std::size_t j = 0; j <= t.size(); ++j)
        prev[j] = j;
    for (std::size_t i = 1; i <= s.size(); ++i) {
        cur[0] = i;
        for (std::size_t j = 1; j <= t.size(); ++j)
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (s[i - 1] == t[j - 1] ? 0 : 1)});
        std::swap(prev, cur);
    }
    return prev[t.size()];
}

/// The last CONTEXT_CHARS characters of s.
std::string context_tail(const std::string& s)
{
    const std::size_t n = utf8_chars(s);
    if (n <= CONTEXT_CHARS)
        return s;
    const char* p = g_utf8_offset_to_pointer(s.c_str(), static_cast<glong>(n - CONTEXT_CHARS));
    return std::string(p);
}

struct LanguageName {
    std::string_view code;
    std::string_view name;
};
constexpr LanguageName LANGUAGES[] = {
    {"bg", "Bulgarian"}, {"cs", "Czech"},     {"da", "Danish"},    {"de", "German"},     {"el", "Greek"},
    {"en", "English"},   {"eo", "Esperanto"}, {"es", "Spanish"},   {"fi", "Finnish"},    {"fr", "French"},
    {"ga", "Irish"},     {"gd", "Scottish Gaelic"}, {"hu", "Hungarian"}, {"it", "Italian"}, {"lb", "Luxembourgish"},
    {"nb", "Norwegian"}, {"nl", "Dutch"},     {"pl", "Polish"},    {"pt", "Portuguese"}, {"ro", "Romanian"},
    {"ru", "Russian"},   {"sk", "Slovak"},    {"sv", "Swedish"},   {"tr", "Turkish"},    {"uk", "Ukrainian"},
};
constexpr LanguageName COUNTRIES[] = {
    {"AN", "Netherlands Antilles"}, {"AT", "Austria"}, {"AU", "Australia"}, {"AW", "Aruba"},
    {"BE", "Belgium"}, {"BG", "Bulgaria"}, {"BR", "Brazil"}, {"CA", "Canada"}, {"CH", "Switzerland"},
    {"CZ", "Czechia"}, {"DE", "Germany"}, {"DK", "Denmark"}, {"ES", "Spain"}, {"FI", "Finland"},
    {"FR", "France"}, {"GB", "UK"}, {"GR", "Greece"}, {"HU", "Hungary"}, {"IE", "Ireland"}, {"IT", "Italy"},
    {"LU", "Luxembourg"}, {"NL", "Netherlands"}, {"NO", "Norway"}, {"PL", "Poland"}, {"PT", "Portugal"},
    {"RO", "Romania"}, {"RU", "Russia"}, {"SE", "Sweden"}, {"SK", "Slovakia"}, {"SR", "Suriname"},
    {"TR", "Turkey"}, {"UA", "Ukraine"}, {"US", "USA"},
};

std::vector<std::string> model_names(const fs::path& dir)
{
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.path().extension() == ".lm" && e.path().stem().string().find('.') == std::string::npos)
            out.push_back(e.path().stem().string());
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// languages

std::string language_code(std::string_view lang_id)
{
    return std::string(lang_id.substr(0, lang_id.find('_')));
}

std::string language_display_name(std::string_view lang_id)
{
    const std::string code = language_code(lang_id);
    std::string name = code;
    for (const auto& l : LANGUAGES)
        if (l.code == code)
            name = l.name;
    const auto us = lang_id.find('_');
    if (us != std::string_view::npos) {
        const std::string_view country = lang_id.substr(us + 1);
        std::string cname(country);
        for (const auto& c : COUNTRIES)
            if (c.code == country)
                cname = c.name;
        if (country != "XX")
            name += " (" + cname + ")";
    }
    return name;
}

std::string system_default_language()
{
    for (const char* var : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* v = std::getenv(var);
        if (!v || !*v || std::string_view(v) == "C" || std::string_view(v) == "POSIX")
            continue;
        std::string s(v);
        s = s.substr(0, s.find_first_of(".@"));
        if (s.size() >= 2)
            return s;
    }
    return "en_US";
}

// ---------------------------------------------------------------------------
// WordPredictor

WordPredictor::WordPredictor(fs::path system_dir, fs::path user_dir, fs::path import_dir)
    : system_dir_(std::move(system_dir)), user_dir_(std::move(user_dir)), import_dir_(std::move(import_dir))
{
}

WordPredictor::~WordPredictor()
{
    autosave_timer_.stop();
    save();
}

void WordPredictor::set_language(const std::string& lang_id)
{
    if (lang_id == lang_id_)
        return;
    save();
    lang_id_ = lang_id;
    loaded_ = false;
    system_.reset();
    user_.reset();
    scratch_.reset();
}

std::string WordPredictor::system_model_language(const std::string& lang_id) const
{
    const auto names = model_names(system_dir_);
    if (std::find(names.begin(), names.end(), lang_id) != names.end())
        return lang_id;
    const std::string code = language_code(lang_id);
    std::string upper = code;
    for (char& c : upper)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const std::string preferred = code + "_" + upper;  // de_DE for de_AT
    if (std::find(names.begin(), names.end(), preferred) != names.end())
        return preferred;
    for (const std::string& n : names)
        if (language_code(n) == code)
            return n;
    return "en_US";
}

std::vector<std::string> WordPredictor::available_languages() const
{
    std::set<std::string> all;
    for (const auto& n : model_names(system_dir_))
        all.insert(n);
    for (const auto& n : model_names(user_dir_))
        all.insert(n);
    return {all.begin(), all.end()};
}

fs::path WordPredictor::user_model_file() const { return user_dir_ / (lang_id_ + ".lm"); }

void WordPredictor::load_models() { ensure_loaded(); }

void WordPredictor::ensure_loaded()
{
    if (loaded_)
        return;
    loaded_ = true;
    std::string error;

    system_ = std::make_unique<lm::DynamicModel>();
    const fs::path sys = system_dir_ / (system_model_language(lang_id_) + ".lm");
    if (!fs::exists(sys))
        OB_WARN(LOG, "system language model '", sys.string(), "' doesn't exist, skipping");
    else if (!system_->load(sys, &error))
        OB_ERROR(LOG, "failed to load language model '", sys.string(), "': ", error);
    else
        OB_INFO(LOG, "loaded language model '", sys.string(), "'");

    user_ = std::make_unique<lm::DynamicModel>(3);
    user_->recency_enabled = true;
    fs::path user = user_model_file();
    bool imported = false;
    if (!fs::exists(user) && !import_dir_.empty() && fs::exists(import_dir_ / (lang_id_ + ".lm"))) {
        user = import_dir_ / (lang_id_ + ".lm");  // learned by the original Onboard
        imported = true;
    }
    if (fs::exists(user)) {
        if (!user_->load(user, &error))
            OB_ERROR(LOG, "failed to load language model '", user.string(), "': ", error,
                     "; saving word suggestions disabled to prevent further data loss");
        else
            OB_INFO(LOG, "loaded user language model '", user.string(), "'");
        if (imported && !user_->load_error)
            user_->modified = true;  // save a copy of our own
    }
    scratch_ = std::make_unique<lm::DynamicModel>(3);
    trim_memory();  // loading left lots of temporary strings behind
}

std::vector<std::string> WordPredictor::predict(std::string_view context, int limit, uint32_t options)
{
    ensure_loaded();
    const auto tokens = lm::token_texts(lm::tokenize_context(context));
    if (tokens.empty())
        return {};
    const lm::DynamicModel* models[] = {system_.get(), user_.get(), scratch_.get()};
    std::vector<std::string> out;
    for (auto& p : lm::overlay_predict(models, tokens, limit, options))
        out.push_back(std::move(p.word));
    return out;
}

void WordPredictor::learn_last_ngrams(const std::vector<std::string>& tokens, bool to_user_model,
                                      bool allow_new_words)
{
    ensure_loaded();
    if (tokens.empty() || tokens.back() == "<s>" || tokens.back() == "<unk>" || tokens.back() == "<num>")
        return;
    // the section of up to 'order' tokens ending at the new word
    std::vector<std::string_view> section;
    for (std::size_t i = tokens.size(); i-- > 0 && section.size() < 3;) {
        if (tokens[i] == "<unk>")
            break;
        section.insert(section.begin(), tokens[i]);
        if (tokens[i] == "<s>")
            break;  // sentence begin starts the section
    }
    for (std::size_t n = 1; n <= section.size(); ++n) {
        const std::span<const std::string_view> ngram(section.data() + section.size() - n, n);
        scratch_->count_ngram(ngram);
        if (to_user_model) {
            if (!allow_new_words) {
                const bool known = std::all_of(ngram.begin(), ngram.end(), [this](std::string_view w) {
                    return w == "<s>" || system_->lookup_word(w) == 1 || user_->lookup_word(w) == 1;
                });
                if (!known)
                    break;  // longer n-grams contain the unknown word too
            }
            user_->count_ngram(ngram);
        }
    }
    if (to_user_model)
        autosave_timer_.start_once(60.0, [this] { save(); });
}

void WordPredictor::set_document_text(std::string_view text)
{
    ensure_loaded();
    scratch_->clear();
    scratch_->learn_tokens(lm::token_texts(lm::tokenize_text(text)));
}

bool WordPredictor::word_exists(std::string_view word)
{
    ensure_loaded();
    return system_->lookup_word(word) == 1 || user_->lookup_word(word) == 1;
}

bool WordPredictor::save()
{
    if (!user_ || !user_->modified)
        return true;
    if (user_->load_error) {
        OB_WARN(LOG, "not saving the modified user model due to an error on load");
        return false;
    }
    const fs::path file = user_model_file();
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp.replace_extension(".tmp");
    if (!user_->save(tmp)) {
        OB_WARN(LOG, "failed to save language model '", file.string(), "'");
        return false;
    }
    if (fs::exists(file)) {
        fs::path bak = file;
        bak += ".bak";
        fs::rename(file, bak, ec);
    }
    fs::rename(tmp, file, ec);
    if (ec) {
        OB_WARN(LOG, "failed to save language model '", file.string(), "': ", ec.message());
        return false;
    }
    user_->modified = false;
    OB_INFO(LOG, "saved language model '", file.string(), "'");
    return true;
}

std::size_t WordPredictor::memory_size() const
{
    std::size_t n = 0;
    for (const auto* m : {system_.get(), user_.get(), scratch_.get()})
        if (m)
            n += m->memory_size();
    return n;
}

// ---------------------------------------------------------------------------
// WordSuggestions

WordSuggestions::WordSuggestions(Keyboard& keyboard) : keyboard_(keyboard), settings_(keyboard.settings()) {}

WordSuggestions::~WordSuggestions() = default;

void WordSuggestions::set_model_dirs(fs::path system_dir, fs::path user_dir, fs::path import_dir)
{
    system_dir_ = std::move(system_dir);
    user_dir_ = std::move(user_dir);
    import_dir_ = std::move(import_dir);
}

void WordSuggestions::set_text_context(TextContext* context)
{
    if (text_context_ && text_context_ != context) {
        text_context_->on_text_changed = nullptr;
        text_context_->on_focus_changed = nullptr;
    }
    text_context_ = context;
    if (text_context_) {
        text_context_->on_text_changed = [this] { on_context_text_changed(); };
        text_context_->on_focus_changed = [this] { on_context_focus_changed(); };
    }
}

void WordSuggestions::set_spell_checker(SpellChecker* checker)
{
    if (checker == spell_checker_)
        return;
    spell_checker_ = checker;
    spell_checker_language_.clear();
}

bool WordSuggestions::is_enabled() const
{
    return settings_.word_suggestions_enabled && !wordlist_panels().empty();
}

std::vector<LayoutPanel*> WordSuggestions::wordlist_panels() const
{
    std::vector<LayoutPanel*> out;
    if (LayoutRoot* layout = keyboard_.layout())
        layout->item().for_each_global([&](LayoutItem& item) {
            if (item.kind() == LayoutItem::Kind::Panel &&
                static_cast<LayoutPanel&>(item).panel_class == PanelClass::WordList)
                out.push_back(&static_cast<LayoutPanel&>(item));
        });
    return out;
}

std::string WordSuggestions::language() const
{
    return settings_.active_language.empty() ? system_default_language() : settings_.active_language;
}

std::vector<std::string> WordSuggestions::languages() const
{
    if (predictor_)
        return predictor_->available_languages();
    return WordPredictor(system_dir_, user_dir_).available_languages();
}

void WordSuggestions::set_language(const std::string& lang_id)
{
    settings_.active_language = lang_id;
    if (!lang_id.empty()) {
        auto& recent = settings_.recent_languages;
        recent.erase(std::remove(recent.begin(), recent.end(), lang_id), recent.end());
        recent.insert(recent.begin(), lang_id);
        if (recent.size() > 5)
            recent.resize(5);
    }
    update_predictor();
    if (keyboard_.on_settings_changed)
        keyboard_.on_settings_changed();
    keyboard_.invalidate_context_ui();
    keyboard_.commit_ui_updates();
}

void WordSuggestions::apply_settings()
{
    if (LayoutRoot* layout = keyboard_.layout()) {
        apply_word_suggestion_visibility(layout->item(), settings_.word_suggestions_enabled);
        keyboard_.invalidate_layout();
    }
    update_predictor();
    keyboard_.invalidate_ui();
}

void WordSuggestions::update_predictor()
{
    if (is_enabled()) {
        if (!predictor_)
            predictor_ = std::make_unique<WordPredictor>(system_dir_, user_dir_, import_dir_);
        predictor_->set_language(language());
        // load the models a little delayed: no delay on the first key press,
        // no burden on the startup either
        load_timer_.start_once(1.0, [this] {
            if (predictor_)
                predictor_->load_models();
        });
    }
    else if (predictor_) {
        predictor_.reset();  // saves the user model
        prediction_choices_.clear();
        correction_choices_.clear();
    }
    const bool needs_spelling =
        settings_.spelling_suggestions_enabled || settings_.auto_correction || settings_.auto_capitalization;
    if (spell_checker_ && is_enabled() && needs_spelling && spell_checker_language_ != language()) {
        spell_checker_language_ = language();
        if (!spell_checker_->set_language(spell_checker_language_))
            OB_INFO(LOG, "no spelling dictionary for ", spell_checker_language_);
    }
}

void WordSuggestions::on_layout_loaded()
{
    pools_.clear();  // the keys went with the previous layout
    if (LayoutRoot* layout = keyboard_.layout())
        apply_word_suggestion_visibility(layout->item(), settings_.word_suggestions_enabled);
    update_predictor();
}

void WordSuggestions::on_layout_fitted()
{
    if (!is_enabled())
        return;
    for (LayoutPanel* panel : wordlist_panels())
        update_wordlist_keys(*panel);
}

// --- context ------------------------------------------------------------------------

std::optional<WordSuggestions::Context> WordSuggestions::current_context()
{
    if (text_context_) {
        if (text_context_->is_password())
            return std::nullopt;
        if (auto st = text_context_->read()) {
            Context c;
            c.before = context_tail(st->before);
            c.begin_of_text = st->begin_of_text && utf8_chars(st->before) <= CONTEXT_CHARS;
            c.from_atspi = true;
            c.has_selection = !st->selection.empty();
            return c;
        }
    }
    if (typed_valid_) {
        Context c;
        c.before = context_tail(typed_);
        return c;
    }
    return std::nullopt;
}

void WordSuggestions::reset_typed()
{
    typed_.clear();
    typed_valid_ = true;
    separator_added_ = false;
}

void WordSuggestions::on_text_inserted(const std::string& text)
{
    typed_ += text;
    separator_added_ = false;
    schedule_update(0.0);
}

void WordSuggestions::on_outside_click()
{
    // the caret may have moved anywhere
    reset_typed();
    if (is_enabled())
        schedule_update(0.0);
}

void WordSuggestions::on_context_focus_changed()
{
    reset_typed();
    expand_corrections(false);
    first_prediction_ = 0;
    previous_firsts_.clear();
    if (!is_enabled())
        return;
    if (predictor_ && text_context_ && !text_context_->is_password())
        predictor_->set_document_text(text_context_->read_document(DOCUMENT_BYTES));
    schedule_update(0.02);
}

void WordSuggestions::on_context_text_changed()
{
    if (is_enabled())
        schedule_update(0.02);
}

void WordSuggestions::schedule_update(double delay)
{
    if (!is_enabled())
        return;
    update_timer_.start_once(delay, [this] {
        keyboard_.invalidate_context_ui();
        keyboard_.commit_ui_updates();
    });
}

// --- typing hooks ---------------------------------------------------------------------

namespace {

/// Text a key produces right now; nullopt for navigation/editing keys
/// that leave the typed context unknown.
std::optional<std::string> produced_text(const Key& key, uint32_t mod_mask)
{
    if (mod_mask & (Mod::CTRL | Mod::ALT | Mod::SUPER))
        return std::nullopt;  // shortcut
    if (key.id == "BKSP")
        return std::string("\b");
    if (key.id == "SPCE")
        return std::string(" ");
    static const std::set<std::string_view> navigation{
        "RTRN", "KPEN", "TAB", "ESC", "LEFT", "RGHT", "UP", "DOWN", "HOME", "END", "PGUP", "PGDN",
        "INS", "DELE", "PRSC", "PAUS", "SCLK", "MENU", "KPLF", "KPRT", "KPUP", "KPDN", "KPHM", "KPEN",
        "KPPU", "KPPD", "KPIN", "KPDL", "KP5"};
    if (navigation.contains(key.id) || (key.id.size() >= 2 && key.id[0] == 'F' && g_ascii_isdigit(key.id[1])))
        return std::nullopt;
    if (key.type == KeyType::Char)
        return std::get<std::string>(key.code);
    if (key.type == KeyType::Keysym) {
        const auto ks = static_cast<uint32_t>(std::get<long long>(key.code));
        if (ks >= 0xff00 && ks < 0x1000000)
            return std::nullopt;  // function and navigation keysyms
    }
    if (utf8_length(key.label) == 1) {
        const char32_t c = utf8_first_codepoint(key.label);
        const bool symbol_glyph = (c >= 0x2190 && c <= 0x23ff) || (c >= 0x25a0 && c <= 0x27bf);  // arrows, ⌫ ⏎
        if (!g_unichar_iscntrl(c) && g_unichar_isprint(c) && !symbol_glyph)
            return key.label;
    }
    return std::nullopt;
}

}  // namespace

void WordSuggestions::on_before_key_press(Key& key)
{
    if (!is_enabled() || key.is_word_suggestion())
        return;
    const auto text = produced_text(key, keyboard_.mod_mask());

    // learn the word just completed; auto-correct it first
    if (text && !text->empty() && *text != "\b" && !ends_with_word_char(*text)) {
        if (*text == " ")
            auto_correct_before_separator();
        if (auto ctx = current_context(); ctx && ends_with_word_char(ctx->before))
            learn_completed_word(ctx->before, ctx->from_atspi);
    }

    // punctuation assistance: "word |." -> "word.|"
    separator_removed_ = false;
    if (separator_added_ && text && settings_.punctuation_assistance && text->size() == 1) {
        const char c = (*text)[0];
        if (PUNCTUATION_CAPITALIZE.find(c) != std::string_view::npos ||
            PUNCTUATION_NO_CAPITALIZE.find(c) != std::string_view::npos) {
            keyboard_.send_keysym(KEYSYM_BACKSPACE);
            if (!typed_.empty())
                typed_.pop_back();
            separator_removed_ = true;
            caps_requested_ = PUNCTUATION_CAPITALIZE.find(c) != std::string_view::npos &&
                              settings_.auto_capitalization;
        }
    }
    separator_added_ = false;

    // track the typed text for contexts without AT-SPI
    if (!text) {
        reset_typed();
    }
    else if (*text == "\b") {
        if (!typed_.empty()) {
            const char* p = g_utf8_find_prev_char(typed_.c_str(), typed_.c_str() + typed_.size());
            typed_.resize(p ? static_cast<std::size_t>(p - typed_.c_str()) : 0);
        }
    }
    else {
        typed_ += *text;
    }
}

void WordSuggestions::on_after_key_release(Key& key)
{
    if (!is_enabled())
        return;
    if (separator_removed_) {
        // re-add the separator after the punctuation, always a space
        separator_removed_ = false;
        keyboard_.type_string(" ");
        typed_ += " ";
    }
    if (caps_requested_) {
        caps_requested_ = false;
        caps_timer_.start_once(0.0, [this] { keyboard_.request_capitalization(); });
    }
    if (key.is_text_changing() || key.type == KeyType::Button) {
        // a new context: start at the first page of predictions
        if (key.is_text_changing()) {
            first_prediction_ = 0;
            previous_firsts_.clear();
            expand_corrections(false);
        }
        // AT-SPI reports our own typing a moment later
        schedule_update(text_context_ && text_context_->read() ? 0.05 : 0.0);
    }
}

void WordSuggestions::type_text(const std::string& text)
{
    keyboard_.type_string(text);
    typed_ += text;
}

void WordSuggestions::delete_chars(std::size_t count)
{
    for (std::size_t i = 0; i < count; ++i) {
        keyboard_.send_keysym(KEYSYM_BACKSPACE);
        if (!typed_.empty()) {
            const char* p = g_utf8_find_prev_char(typed_.c_str(), typed_.c_str() + typed_.size());
            typed_.resize(p ? static_cast<std::size_t>(p - typed_.c_str()) : 0);
        }
    }
}

void WordSuggestions::replace_word_before_caret(std::size_t delete_count, const std::string& insertion)
{
    keyboard_.suppress_modifiers([&] {
        delete_chars(delete_count);
        type_text(insertion);
    });
}

bool WordSuggestions::can_learn(bool from_atspi) const
{
    if (!predictor_ || !settings_.auto_learn)
        return false;
    if (pause_learning_ && !settings_.learn_known_only_when_paused)
        return false;
    // Without AT-SPI there is no telling password entries apart: only
    // explicitly chosen suggestions are learned then.
    return from_atspi;
}

void WordSuggestions::learn_completed_word(const std::string& context_with_word, bool from_atspi)
{
    // Typed text is learned, even only for the session, when AT-SPI tells
    // what was typed into and that it isn't a password entry. Chosen
    // suggestions are learned in insert_choice().
    if (!predictor_ || !from_atspi)
        return;
    std::vector<std::string> tokens = lm::token_texts(lm::tokenize_text(context_with_word));
    for (std::string& t : tokens)  // like WPEngine.learn_text()
        if (t.size() > 1 && t.back() == '\'')
            t.pop_back();
    const bool to_user = can_learn(from_atspi);
    predictor_->learn_last_ngrams(tokens, to_user, !pause_learning_);
}

void WordSuggestions::auto_correct_before_separator()
{
    if (!spell_checker_ || !(settings_.auto_correction || settings_.auto_capitalization))
        return;
    auto ctx = current_context();
    // With a selection the first BackSpace would remove it, not the word.
    if (!ctx || ctx->has_selection || !ends_with_word_char(ctx->before))
        return;
    const auto tokens = lm::tokenize_text(ctx->before);
    if (tokens.empty() || tokens.back().end != ctx->before.size() || tokens.back().text.starts_with('<'))
        return;
    const std::string word = tokens.back().text;
    // URLs, file names, e-mail addresses
    const std::size_t section_begin = ctx->before.find_last_of(" \t\n", tokens.back().begin);
    const std::string section =
        ctx->before.substr(section_begin == std::string::npos ? 0 : section_begin + 1);
    if (section.find_first_of("/@\\") != std::string::npos || section.find("://") != std::string::npos)
        return;

    const auto choices = spell_checker_->check(word);
    if (!choices || choices->empty())
        return;
    std::string replacement;
    // auto-capitalization: names, acronyms ("jupiter" -> "Jupiter", "usa" -> "USA")
    if (settings_.auto_capitalization) {
        const std::string& first = choices->front();
        if (fold_lower(first) == fold_lower(word))
            replacement = first;
        else if (!starts_upper(word) && !spell_checker_->check(capitalize(word)))
            replacement = capitalize(word);
    }
    if (replacement.empty() && settings_.auto_correction && utf8_chars(word) > 2 &&
        string_distance(word, choices->front()) <= 2)
        replacement = choices->front();
    if (!replacement.empty() && replacement != word) {
        OB_DEBUG(LOG, "auto-correcting '", word, "' to '", replacement, "'");
        replace_word_before_caret(utf8_chars(word), replacement);
    }
}

// --- choices ------------------------------------------------------------------------------

void WordSuggestions::update_choices()
{
    prediction_choices_.clear();
    correction_choices_.clear();
    correction_word_.clear();
    if (!predictor_)
        return;
    auto ctx = current_context();
    if (!ctx)
        return;
    std::string context = ctx->before;
    if (ctx->begin_of_text)
        context = "<s> " + context;  // sentence begin at the begin of the text

    // spelling suggestions for the word before the caret, not while it's typed
    if (spell_checker_ && settings_.spelling_suggestions_enabled && !ends_with_word_char(ctx->before)) {
        std::size_t spaces = 0;
        std::string_view b = ctx->before;
        while (!b.empty() && b.back() == ' ' && spaces < 2) {
            b.remove_suffix(1);
            ++spaces;
        }
        if (spaces == 1 && ends_with_word_char(b)) {
            const auto tokens = lm::tokenize_text(b);
            if (!tokens.empty() && tokens.back().end == b.size() && !tokens.back().text.starts_with('<')) {
                const std::size_t section_begin = b.find_last_of(" \t\n");
                const std::string_view section =
                    b.substr(section_begin == std::string_view::npos ? 0 : section_begin + 1);
                if (section.find_first_of("/@\\") == std::string_view::npos)
                    if (auto choices = spell_checker_->check(tokens.back().text); choices && !choices->empty()) {
                        correction_choices_ = *choices;
                        correction_word_ = tokens.back().text;
                        correction_offset_ = spaces;
                    }
            }
        }
    }

    // word completion and prediction
    const auto tokens = lm::token_texts(lm::tokenize_context(context));
    if (tokens.empty())
        return;
    const std::string& prefix = tokens.back();
    const bool shift = keyboard_.mod_mask() & Mod::SHIFT;
    const bool sentence_begin = tokens.size() >= 2 && tokens[tokens.size() - 2] == "<s>";
    const bool capitalized = starts_upper(prefix);
    const bool empty_prefix = prefix.empty();
    const bool ignore_non_caps = !sentence_begin && (capitalized || (empty_prefix && shift));
    const bool caps = sentence_begin && (capitalized || shift);
    const bool case_insensitive = sentence_begin || !(capitalized || shift);

    uint32_t options = 0;
    if (case_insensitive)
        options |= caps ? lm::Options::CASE_INSENSITIVE : lm::Options::CASE_INSENSITIVE_SMART;
    if (settings_.accent_insensitive)
        options |= lm::Options::ACCENT_INSENSITIVE_SMART;
    if (ignore_non_caps)
        options |= lm::Options::IGNORE_NON_CAPITALIZED;

    const int limit = std::max(1, settings_.max_word_choices) * 8;
    std::vector<std::string> choices;
    std::set<std::string> seen;
    for (std::string& c : predictor_->predict(context, limit, options)) {
        if (c.starts_with("<bot:") || c.starts_with('<'))
            continue;
        if (caps)
            c = capitalize(c);
        if (seen.insert(c).second)
            choices.push_back(std::move(c));
    }
    prediction_choices_ = std::move(choices);
}

void WordSuggestions::insert_choice(const Key& key)
{
    if (!predictor_ || !std::holds_alternative<long long>(key.code))
        return;
    const auto index = static_cast<std::size_t>(std::get<long long>(key.code));

    if (key.type == KeyType::Correction) {
        if (index >= correction_choices_.size() || correction_word_.empty())
            return;
        const std::string spaces(correction_offset_, ' ');
        replace_word_before_caret(utf8_chars(correction_word_) + correction_offset_,
                                  correction_choices_[index] + spaces);
        expand_corrections(false);
        schedule_update(0.0);
        return;
    }

    const std::size_t i = first_prediction_ + index;
    if (i >= prediction_choices_.size())
        return;
    const std::string choice = prediction_choices_[i];
    auto ctx = current_context();
    const std::string before = ctx ? ctx->before : std::string();
    const std::string prefix = lm::last_context_fragment(before);

    // only the remainder if the case matches, else replace the whole word
    std::size_t deletion = 0;
    std::string insertion;
    if (choice.starts_with(prefix)) {
        insertion = choice.substr(prefix.size());
    }
    else {
        deletion = utf8_chars(prefix);
        insertion = choice;
    }
    const bool add_separator = true;  // DomainGenericText: always a space
    keyboard_.suppress_modifiers([&] {
        delete_chars(deletion);
        type_text(insertion + (add_separator ? " " : ""));
    });
    separator_added_ = add_separator;

    // learn the chosen word with its history
    const std::string completed = before.substr(0, before.size() - prefix.size()) + choice;
    if (predictor_) {
        std::vector<std::string> tokens = lm::token_texts(lm::tokenize_text(completed));
        const bool to_user = settings_.auto_learn && (!pause_learning_ || settings_.learn_known_only_when_paused);
        predictor_->learn_last_ngrams(tokens, to_user, !pause_learning_ && (ctx && ctx->from_atspi));
    }
    first_prediction_ = 0;
    previous_firsts_.clear();
    schedule_update(text_context_ && ctx && ctx->from_atspi ? 0.05 : 0.0);
}

void WordSuggestions::set_pause_learning(int value)
{
    pause_learning_ = std::clamp(value, 0, 2);
}

void WordSuggestions::goto_next_predictions()
{
    previous_firsts_.push_back(first_prediction_);
    first_prediction_ += next_increment_;
    keyboard_.invalidate_context_ui();
}

void WordSuggestions::goto_previous_predictions()
{
    if (!previous_firsts_.empty()) {
        first_prediction_ = previous_firsts_.back();
        previous_firsts_.pop_back();
    }
    keyboard_.invalidate_context_ui();
}

void WordSuggestions::expand_corrections(bool expand) { corrections_expanded_ = expand; }

// --- word list keys ---------------------------------------------------------------------

std::vector<std::string> WordSuggestions::shown_button_ids() const
{
    std::vector<std::string> out;
    for (const std::string& id : settings_.wordlist_buttons) {
        if (id == "pause-learning" && !settings_.auto_learn)
            continue;
        out.push_back(id);
    }
    return out;
}

namespace {

Key* child_key(LayoutPanel& panel, std::string_view id)
{
    for (const auto& item : panel.items())
        if (item->is_key() && item->id == id)
            return item->as_key();
    return nullptr;
}

double key_size_factor(const Key& key) { return key.get_theme().key_size / 100.0; }

}  // namespace

Key* WordSuggestions::pool_key(LayoutPanel& panel, bool correction, std::size_t index)
{
    KeyPool& pool = pools_[&panel];
    std::vector<Key*>& keys = correction ? pool.corrections : pool.predictions;
    while (keys.size() <= index) {
        Key* tmpl = child_key(panel, correction ? "correction" : "prediction");
        Key* wordlist = child_key(panel, "wordlist");
        auto key = std::make_unique<Key>();
        const std::string base = correction ? "correction" : "prediction";
        key->set_id(base + std::to_string(keys.size()), base);
        key->type = correction ? KeyType::Correction : KeyType::Word;
        key->code = static_cast<long long>(keys.size());
        key->group = SUGGESTIONS_GROUP;
        key->fixed_font = true;
        key->variant = KeyVariant::Bar;
        key->label_popup = false;
        const Key* style = tmpl ? tmpl : wordlist;
        if (style) {
            key->theme = style->theme;
            key->color_scheme = style->color_scheme;
            key->context = style->context;
            key->layer_id = style->layer_id;
        }
        if (tmpl && tmpl->tooltip)
            key->tooltip = tmpl->tooltip;
        key->visible = false;
        keys.push_back(key.get());
        panel.append_item(std::move(key));
    }
    return keys[index];
}

Key* WordSuggestions::pool_background(LayoutPanel& panel, bool corrections)
{
    KeyPool& pool = pools_[&panel];
    Key*& slot = corrections ? pool.corrections_bg : pool.predictions_bg;
    if (!slot) {
        Key* wordlist = child_key(panel, "wordlist");
        auto key = std::make_unique<Key>();
        key->set_id(corrections ? "correctionsbg" : "predictionsbg", "wordlist");
        key->variant = KeyVariant::Wordlist;
        key->sensitive = false;
        key->scannable = false;
        key->label_popup = false;
        if (wordlist) {
            key->theme = wordlist->theme;
            key->color_scheme = wordlist->color_scheme;
            key->context = wordlist->context;
            key->layer_id = wordlist->layer_id;
            key->geometry = wordlist->geometry;
        }
        key->visible = false;
        slot = key.get();
        // backgrounds go first, behind the word keys
        auto items = panel.take_items();
        std::vector<std::unique_ptr<LayoutItem>> reordered;
        for (auto& item : items)
            if (item.get() == wordlist)
                reordered.push_back(std::move(item));
        reordered.push_back(std::move(key));
        for (auto& item : items)
            if (item)
                reordered.push_back(std::move(item));
        panel.append_items(std::move(reordered));
    }
    return slot;
}

std::vector<WordSuggestions::ChoiceInfo> WordSuggestions::fit_choices(const std::vector<std::string>& choices,
                                                                      const Rect& rect, const Key& wordlist,
                                                                      int font_size, bool& filled_up,
                                                                      double& xend) const
{
    std::vector<ChoiceInfo> out;
    filled_up = false;
    const double spacing = WORDLIST_ENTRY_SPACING * 2 * (2.0 - key_size_factor(wordlist));
    const double margins = WORDLIST_LABEL_MARGIN * 2;
    const double scale = wordlist.context.scale_log_to_canvas_x(1.0);  // canvas per logical unit
    auto width = [&](const std::string& s) { return text_extents(s).x * font_size / scale; };  // logical
    double x = 0.0;
    for (const std::string& choice : choices) {
        const double max_w = rect.w - margins;
        std::string label = choice;
        double lw = width(label);
        if (lw > max_w) {  // shorten very long words, add an ellipsis
            const std::vector<char32_t> cps = utf8_decode(choice);
            std::string best = "...";
            double best_w = width(best);
            std::string head;
            for (std::size_t n = 1; n < cps.size(); ++n) {
                head += utf8_encode(cps[n - 1]);
                std::string candidate = head + "...";
                const double w = width(candidate);
                if (w > max_w)
                    break;
                best = std::move(candidate);
                best_w = w;
            }
            label = best;
            lw = best_w;
        }
        double w = lw + margins;
        // long words may expand into the remaining space, short ones stay short
        const bool expand = w >= rect.h;
        if (!expand)
            w = rect.h;
        if (x + w > rect.w) {
            filled_up = true;
            break;
        }
        out.push_back({label, w, expand});
        x += w + spacing;
    }
    if (!out.empty())
        x -= spacing;
    xend = x;
    return out;
}

std::size_t WordSuggestions::place_predictions(LayoutPanel& panel, const std::vector<std::string>& choices,
                                               const Rect& rect, const Key& wordlist, int font_size, bool apply)
{
    bool filled_up = false;
    double xend = 0.0;
    const auto infos = fit_choices(choices, rect, wordlist, font_size, filled_up, xend);
    if (!apply || infos.empty())
        return infos.size();
    const double spacing = WORDLIST_ENTRY_SPACING * 2 * (2.0 - key_size_factor(wordlist));
    const double all_spacings = static_cast<double>(infos.size() - 1) * spacing;
    double scale = 1.0;
    if (filled_up) {
        // stretch only the expandable ones into the remaining space
        double fixed = 0, expandable = 0;
        for (const auto& bi : infos)
            (bi.expand ? expandable : fixed) += bi.w;
        scale = expandable > 0 ? (rect.w - fixed - all_spacings) / expandable : 1.0;
    }
    else if (xend - all_spacings > 0) {
        scale = (rect.w - all_spacings) / (xend - all_spacings);  // fill the space with all of them
    }
    double x = 0.0;
    for (std::size_t i = 0; i < infos.size(); ++i) {
        double w = infos[i].w;
        if (!filled_up || infos[i].expand)
            w *= scale;
        Key* key = pool_key(panel, false, i);
        key->set_border_rect(Rect{rect.x + x, rect.y, w, rect.h});
        if (key->label != infos[i].label || key->font_size != font_size) {
            key->set_labels({{0u, infos[i].label}});
            key->configure_label(0);
            key->font_size = font_size;
            key->invalidate_label_extents();
            key->invalidate_key();
        }
        key->tooltip = choices[i] != infos[i].label ? std::optional<std::string>(choices[i]) : std::nullopt;
        key->visible = true;
        x += w + spacing;
    }
    return infos.size();
}

Rect WordSuggestions::place_corrections(LayoutPanel& panel, const Rect& rect, const Key& wordlist, int font_size,
                                        bool apply)
{
    Rect used = rect;
    used.w = 0;
    if (correction_choices_.empty())
        return used;
    const Rect wl = wordlist.get_rect();
    double section_spacing = 1.0;
    if (!corrections_expanded_)
        section_spacing = std::max(section_spacing + wordlist.fullsize_rect().w - wl.w, wl.h * 0.1);
    const bool show_button = correction_choices_.size() > 1;
    Key* button = child_key(panel, "expand-corrections");
    double button_w = 0.0;
    Rect choices_rect = rect;
    if (button && show_button) {
        button_w = button->context.initial_log_rect.w * key_size_factor(wordlist);
        choices_rect.w -= button_w + section_spacing;
    }
    const double spacing = WORDLIST_ENTRY_SPACING * 2 * (2.0 - key_size_factor(wordlist));

    auto place = [&](std::size_t first, std::size_t count, Rect r) {
        std::vector<std::string> choices(correction_choices_.begin() + static_cast<long>(first),
                                         correction_choices_.begin() + static_cast<long>(first + count));
        bool filled = false;
        double xend = 0.0;
        const auto infos = fit_choices(choices, r, wordlist, font_size, filled, xend);
        double x = 0.0;
        for (std::size_t i = 0; i < infos.size(); ++i) {
            if (apply) {
                Key* key = pool_key(panel, true, first + i);
                key->set_border_rect(Rect{r.x + x, r.y, infos[i].w, r.h});
                key->set_labels({{0u, infos[i].label}});
                key->configure_label(0);
                key->font_size = font_size;
                key->invalidate_label_extents();
                key->invalidate_key();
                key->visible = true;
            }
            x += infos[i].w + spacing;
        }
        if (!infos.empty())
            x -= spacing;
        return x;
    };

    used.w = place(0, 1, choices_rect);
    if (apply && button) {
        button->visible = show_button && used.w > 0;
        if (button->visible) {
            button->set_border_rect(Rect{used.x + used.w, rect.y, button_w, rect.h});
            used.w += button_w;
        }
    }
    if (used.w > 0) {
        const double x_split = corrections_expanded_ ? wl.x + wl.w : used.x + used.w;
        if (apply) {
            Key* cbg = pool_background(panel, true);
            cbg->set_border_rect(Rect{wl.x, wl.y, x_split - wl.x, wl.h});
            cbg->visible = true;
            Key* pbg = pool_background(panel, false);
            pbg->set_border_rect(Rect{x_split + section_spacing, wl.y, wl.x + wl.w - x_split - section_spacing, wl.h});
            pbg->visible = !corrections_expanded_;
        }
        used.w += section_spacing;
        if (corrections_expanded_ && correction_choices_.size() > 1) {
            Rect r = choices_rect;
            r.x += used.w;
            r.w -= used.w;
            used.w += place(1, correction_choices_.size() - 1, r);
        }
    }
    return used;
}

std::size_t WordSuggestions::place_keys(LayoutPanel& panel, const std::vector<std::string>& predictions,
                                        const std::vector<std::string>& visible_buttons, bool apply)
{
    Key* wordlist = child_key(panel, "wordlist");
    if (!wordlist || !text_extents)
        return 0;
    const Rect wl = wordlist->get_rect();
    Rect rect = wl;
    const double button_spacing = WORDLIST_BUTTON_SPACING * 2 * (2.0 - key_size_factor(*wordlist));
    std::vector<std::pair<Key*, double>> buttons;
    for (auto it = visible_buttons.rbegin(); it != visible_buttons.rend(); ++it)
        if (Key* b = child_key(panel, *it)) {
            const double w = b->context.initial_log_rect.w * key_size_factor(*wordlist);
            rect.w -= w + button_spacing;
            buttons.emplace_back(b, w);
        }

    // font size from the height of the word list (FixedFontMixin)
    const Point mg = text_extents("Mg");
    const double canvas_h = wordlist->context.scale_log_to_canvas_y(rect.h - wordlist->label_margin.y * 2);
    const int font_size = mg.y > 0 ? std::max(1, static_cast<int>(canvas_h / mg.y * 0.9)) : 1;

    if (apply) {
        KeyPool& pool = pools_[&panel];
        for (Key* k : pool.predictions)
            k->visible = false;
        for (Key* k : pool.corrections)
            k->visible = false;
        if (pool.corrections_bg)
            pool.corrections_bg->visible = false;
        if (pool.predictions_bg)
            pool.predictions_bg->visible = false;
        wordlist->visible = correction_choices_.empty();
        if (Key* expand = child_key(panel, "expand-corrections"))
            expand->visible = false;
    }
    const Rect used = place_corrections(panel, rect, *wordlist, font_size, apply);
    rect.x += used.w;
    rect.w -= used.w;
    std::size_t n = 0;
    if (!corrections_expanded_)
        n = place_predictions(panel, predictions, rect, *wordlist, font_size, apply);

    if (apply) {  // the buttons go to the end of the bar
        Rect rw = wl;
        for (auto [button, w] : buttons) {
            Rect r = rw;
            r.w = w;
            r.x = rw.x + rw.w - w;
            rw.w -= w + button_spacing;
            button->set_border_rect(r);
        }
    }
    return n;
}

void WordSuggestions::update_wordlist_keys(LayoutPanel& panel)
{
    const std::size_t first = std::min(first_prediction_, prediction_choices_.size());
    const std::size_t max_choices = first == 0 ? static_cast<std::size_t>(std::max(1, settings_.max_word_choices)) : 100;
    const std::vector<std::string> scrolled(
        prediction_choices_.begin() + static_cast<long>(first),
        prediction_choices_.begin() + static_cast<long>(std::min(prediction_choices_.size(), first + max_choices)));

    // Which buttons? Scrolling buttons only when not all choices fit.
    std::vector<std::string> visible = shown_button_ids();
    const bool has_prev = has(visible, "previous-predictions");
    const bool has_next = has(visible, "next-predictions");
    if (has_prev || has_next) {
        std::vector<std::string> without = visible;
        std::erase(without, std::string("previous-predictions"));
        std::erase(without, std::string("next-predictions"));
        const std::size_t fit = place_keys(panel, scrolled, without, false);
        const bool scrolling = fit + first != prediction_choices_.size() && !corrections_expanded_;
        if (has_prev && (previous_firsts_.empty() || !scrolling) && first == 0)
            std::erase(visible, std::string("previous-predictions"));
        if (has_next && !scrolling)
            std::erase(visible, std::string("next-predictions"));
    }
    for (const std::string& id : HIDEABLE_BUTTONS)
        if (Key* b = child_key(panel, id))
            b->visible = has(visible, id);

    const std::size_t n = place_keys(panel, scrolled, visible, true);
    can_goto_next_ = first + n < prediction_choices_.size();
    next_increment_ = n;

    if (!panel.canvas_border_rect().is_empty())
        panel.do_fit_inside_canvas(panel.canvas_border_rect());
}

void WordSuggestions::update_suggestions_ui()
{
    if (!is_enabled())
        return;
    update_choices();
    for (LayoutPanel* panel : wordlist_panels())
        update_wordlist_keys(*panel);
    if (LayoutRoot* layout = keyboard_.layout()) {
        layout->invalidate_caches();
    }
    for (LayoutPanel* panel : wordlist_panels())
        keyboard_.redraw_item(*panel);
}

}  // namespace onboard
