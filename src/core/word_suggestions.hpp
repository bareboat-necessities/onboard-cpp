// Copyright © 2012-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Typing assistance: word prediction and completion, spelling suggestions,
// auto-capitalization/correction and punctuation assistance. Port of
// Onboard/WordSuggestions.py and Onboard/WPEngine.py.
//
// Text before the caret comes from AT-SPI when the focused entry exposes it
// (TextContext, provided by the UI). Without it, what was typed with the
// keyboard since the last navigation serves as context.

#pragma once

#include "geometry.hpp"
#include "lm.hpp"
#include "timer.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace onboard {

class Keyboard;
class Key;
class LayoutPanel;
class LayoutItem;
struct Settings;

/// Source of the text around the caret of the focused text entry.
class TextContext {
public:
    struct State {
        std::string before;          // text before the caret (or selection), up to 256 characters
        std::string after;           // a little text after it
        std::string selection;       // selected text, if any
        bool begin_of_text = false;  // 'before' starts at the beginning of the text
    };
    virtual ~TextContext() = default;
    /// nullopt: no accessible text entry focused (or a password entry).
    virtual std::optional<State> read() = 0;
    /// Text around the caret to learn the words of the document from.
    virtual std::string read_document(std::size_t max_bytes) = 0;
    /// The entry exposing text is a password entry: never predict or learn.
    virtual bool is_password() const = 0;

    std::function<void()> on_text_changed;   // text or caret changed
    std::function<void()> on_focus_changed;  // another entry got the focus
};

/// Spell checker backend (hunspell/aspell pipe in the UI).
class SpellChecker {
public:
    virtual ~SpellChecker() = default;
    virtual bool set_language(const std::string& lang_id) = 0;
    /// Suggestions for a misspelled word; nullopt if the word is correct
    /// (or nothing is known about it).
    virtual std::optional<std::vector<std::string>> check(const std::string& word) = 0;
};

/// "en_US" -> "en"
std::string language_code(std::string_view lang_id);
/// "en_US" -> "English (USA)"
std::string language_display_name(std::string_view lang_id);
/// Language of the user's locale, e.g. "de_DE"; "en_US" as fallback.
std::string system_default_language();

/// Language models for one language: the system model, the learned user
/// model and a scratch model with the words of the current document.
class WordPredictor {
public:
    /// import_dir: user models of the original Onboard, read when there is
    /// no model of our own yet.
    WordPredictor(std::filesystem::path system_dir, std::filesystem::path user_dir,
                  std::filesystem::path import_dir = {});
    ~WordPredictor();
    WordPredictor(const WordPredictor&) = delete;
    WordPredictor& operator=(const WordPredictor&) = delete;

    void set_language(const std::string& lang_id);
    const std::string& language() const { return lang_id_; }
    /// The system model used for the language, e.g. "en_US" for "en".
    std::string system_model_language(const std::string& lang_id) const;
    std::vector<std::string> available_languages() const;

    /// Completions/predictions for the text before the caret.
    std::vector<std::string> predict(std::string_view context, int limit, uint32_t options);
    /// Count the n-grams ending at the last token into the user model (and
    /// always into the scratch model).
    void learn_last_ngrams(const std::vector<std::string>& tokens, bool to_user_model, bool allow_new_words);
    /// Replace the scratch model's contents with the words of text.
    void set_document_text(std::string_view text);
    bool word_exists(std::string_view word);
    bool save();
    std::size_t memory_size() const;
    /// Models are loaded on first use; this loads them now.
    void load_models();

private:
    void ensure_loaded();
    std::filesystem::path user_model_file() const;

    std::filesystem::path system_dir_, user_dir_, import_dir_;
    std::string lang_id_;
    bool loaded_ = false;
    std::unique_ptr<lm::DynamicModel> system_;
    std::unique_ptr<lm::DynamicModel> user_;
    std::unique_ptr<lm::DynamicModel> scratch_;
    Timer autosave_timer_;
};

class WordSuggestions {
public:
    explicit WordSuggestions(Keyboard& keyboard);
    ~WordSuggestions();
    WordSuggestions(const WordSuggestions&) = delete;
    WordSuggestions& operator=(const WordSuggestions&) = delete;

    // --- setup ----------------------------------------------------------------
    void set_model_dirs(std::filesystem::path system_dir, std::filesystem::path user_dir,
                        std::filesystem::path import_dir = {});
    void set_text_context(TextContext* context);
    void set_spell_checker(SpellChecker* checker);
    /// Size of text in canvas units per font size unit (Pango), from the
    /// renderer. Needed to lay out the suggestions.
    std::function<Point(const std::string&)> text_extents;

    bool is_enabled() const;
    /// Settings changed: enable/disable, switch language, ...
    void apply_settings();

    // --- keyboard hooks ---------------------------------------------------------
    void on_layout_loaded();
    void on_layout_fitted();
    /// Before a key's text goes out: punctuation assistance and auto-correction.
    void on_before_key_press(Key& key);
    /// After a key release: track typing, learn, refresh the suggestions.
    void on_after_key_release(Key& key);
    /// Text sent by the keyboard outside of key presses (snippets, popups).
    void on_text_inserted(const std::string& text);
    void on_outside_click();
    /// Prediction or correction key released.
    void insert_choice(const Key& key);
    /// Recompute the choices and rebuild the suggestion keys.
    void update_suggestions_ui();

    // --- word list buttons --------------------------------------------------------
    bool can_goto_previous_predictions() const { return first_prediction_ > 0; }
    bool can_goto_next_predictions() const { return can_goto_next_; }
    void goto_next_predictions();
    void goto_previous_predictions();
    void expand_corrections(bool expand);
    bool corrections_expanded() const { return corrections_expanded_; }
    /// 0: learning, 1: paused, 2: paused (locked)
    int pause_learning() const { return pause_learning_; }
    void set_pause_learning(int value);

    std::string language() const;  // never empty
    std::vector<std::string> languages() const;
    void set_language(const std::string& lang_id);  // "" = system default

    const std::vector<std::string>& prediction_choices() const { return prediction_choices_; }
    const std::vector<std::string>& correction_choices() const { return correction_choices_; }
    WordPredictor* predictor() { return predictor_.get(); }

    /// Typed text tracked without AT-SPI (exposed for tests).
    const std::string& typed_context() const { return typed_; }

private:
    struct Context {
        std::string before;
        bool begin_of_text = false;
        bool from_atspi = false;
        bool has_selection = false;  // text is selected after 'before'
    };
    std::optional<Context> current_context();
    std::vector<LayoutPanel*> wordlist_panels() const;
    void update_predictor();
    void update_choices();
    void update_wordlist_keys(LayoutPanel& panel);
    void schedule_update(double delay);
    void reset_typed();
    void type_text(const std::string& text);
    void delete_chars(std::size_t count);
    void replace_word_before_caret(std::size_t delete_chars, const std::string& insertion);
    void learn_completed_word(const std::string& context_with_word, bool from_atspi);
    bool can_learn(bool from_atspi) const;
    void auto_correct_before_separator();
    void on_context_focus_changed();
    void on_context_text_changed();

    Keyboard& keyboard_;
    Settings& settings_;
    std::filesystem::path system_dir_, user_dir_, import_dir_;
    std::unique_ptr<WordPredictor> predictor_;
    TextContext* text_context_ = nullptr;
    SpellChecker* spell_checker_ = nullptr;
    std::string spell_checker_language_;

    std::vector<std::string> prediction_choices_;
    std::vector<std::string> correction_choices_;
    std::string correction_word_;     // the misspelled word, ending at the caret
    std::size_t correction_offset_ = 0;  // bytes from its end to the caret

    std::string typed_;       // fallback context
    bool typed_valid_ = true;  // typed_ is known to be the text before the caret

    std::size_t first_prediction_ = 0;
    std::vector<std::size_t> previous_firsts_;
    std::size_t next_increment_ = 0;
    bool can_goto_next_ = false;
    bool corrections_expanded_ = false;
    int pause_learning_ = 0;

    // punctuation assistance: a separator was added after a word
    bool separator_added_ = false;
    bool separator_removed_ = false;

    // Pooled keys of each word list panel. They live as long as the layout,
    // so no view or touch sequence is ever left with a destroyed key.
    struct KeyPool {
        std::vector<Key*> predictions;
        std::vector<Key*> corrections;
        Key* corrections_bg = nullptr;
        Key* predictions_bg = nullptr;
    };
    struct ChoiceInfo {
        std::string label;
        double w = 0.0;
        bool expand = false;
    };
    std::vector<ChoiceInfo> fit_choices(const std::vector<std::string>& choices, const Rect& rect,
                                        const Key& wordlist, int font_size, bool& filled_up, double& xend) const;
    std::size_t place_predictions(LayoutPanel& panel, const std::vector<std::string>& choices, const Rect& rect,
                                  const Key& wordlist, int font_size, bool apply);
    Rect place_corrections(LayoutPanel& panel, const Rect& rect, const Key& wordlist, int font_size, bool apply);
    std::size_t place_keys(LayoutPanel& panel, const std::vector<std::string>& predictions,
                           const std::vector<std::string>& visible_buttons, bool apply);
    Key* pool_key(LayoutPanel& panel, bool correction, std::size_t index);
    Key* pool_background(LayoutPanel& panel, bool corrections);
    std::vector<std::string> shown_button_ids() const;
    std::map<LayoutPanel*, KeyPool> pools_;
    bool caps_requested_ = false;
    Timer caps_timer_;

    Timer update_timer_;
    Timer load_timer_;
};

}  // namespace onboard
