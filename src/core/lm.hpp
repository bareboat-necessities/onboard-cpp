// Copyright © 2009-2014 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// N-gram language models for word prediction. Port of Onboard's pypredict
// (lm.cpp, lm_dynamic*, lm_merged.cpp): dynamically updatable models with
// absolute discounting, an optional recency cache (CachedDynamicModel) and
// the overlay merge. Files are Onboard's ARPA-like count format, so system
// models and learned user models of Onboard load unchanged.

#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace onboard::lm {

using WordId = uint32_t;
inline constexpr WordId WID_NONE = ~WordId{0};

/// Control words, always at the start of the dictionary.
enum ControlWord : WordId {
    UNKNOWN_WORD_ID = 0,  // <unk>
    BEGIN_OF_SENTENCE_ID,  // <s>
    END_OF_SENTENCE_ID,    // </s>
    NUMBER_ID,             // <num>
    NUM_CONTROL_WORDS
};

namespace Options {
inline constexpr uint32_t CASE_INSENSITIVE = 1 << 0;          // all characters
inline constexpr uint32_t CASE_INSENSITIVE_SMART = 1 << 1;    // only lower case prefix characters
inline constexpr uint32_t ACCENT_INSENSITIVE = 1 << 2;        // all characters
inline constexpr uint32_t ACCENT_INSENSITIVE_SMART = 1 << 3;  // only prefix characters without accent
inline constexpr uint32_t IGNORE_CAPITALIZED = 1 << 4;        // drop words starting upper case
inline constexpr uint32_t IGNORE_NON_CAPITALIZED = 1 << 5;    // drop words not starting upper case
inline constexpr uint32_t INCLUDE_CONTROL_WORDS = 1 << 6;
inline constexpr uint32_t NO_SORT = 1 << 7;
inline constexpr uint32_t FILTER_OPTIONS =
    CASE_INSENSITIVE | ACCENT_INSENSITIVE | ACCENT_INSENSITIVE_SMART | IGNORE_CAPITALIZED | IGNORE_NON_CAPITALIZED;
}  // namespace Options

struct Prediction {
    std::string word;
    double p = 0.0;
    bool operator==(const Prediction&) const = default;
};

/// Base character without accents ("é" -> "e"); c itself if it has none.
char32_t remove_accent(char32_t c);

/// The vocabulary: UTF-8 words in one string pool, plus an index sorted by
/// spelling for lookups. Word ids are stable.
class Dictionary {
public:
    Dictionary() { clear(); }
    void clear();  // back to just the control words

    WordId word_to_id(std::string_view word) const;  // WID_NONE if unknown
    std::string_view id_to_word(WordId wid) const;   // "" if unknown
    WordId add_word(std::string_view word);
    /// Bulk add (file loading): one sort instead of an insertion per word.
    void add_words(std::span<const std::string_view> words);
    std::size_t size() const { return offsets_.size(); }

    /// Ids of words starting with prefix under the prediction options, taken
    /// from wids_in if given, else from all words.
    void prefix_search(std::string_view prefix, const std::vector<WordId>* wids_in, std::vector<WordId>& out,
                       uint32_t options) const;
    /// 1 for an exact match, -n for n words starting with word, 0 for none.
    int lookup_word(std::string_view word) const;
    std::size_t memory_size() const;

private:
    std::size_t lower_bound(std::string_view word) const;  // index into sorted_

    std::string pool_;               // NUL-terminated words
    std::vector<uint32_t> offsets_;  // word id -> offset into pool_
    std::vector<WordId> sorted_;     // word ids ordered by spelling
};

/// Dynamically updatable n-gram model (Onboard's DynamicModel), with the
/// recency cache of CachedDynamicModel when enabled.
class DynamicModel {
public:
    explicit DynamicModel(int order = 3);

    int order() const { return order_; }
    void set_order(int order);  // clears the model
    void clear();

    /// Recency caching (user models): mixes in a distribution favoring
    /// recently used n-grams.
    bool recency_enabled = false;
    double recency_ratio = 0.811;
    double recency_halflife = 96;  // n-grams counted until the weight halves
    std::vector<double> recency_lambdas{0.404, 0.831, 0.444};

    /// Changed since loading or saving.
    bool modified = false;
    /// The file failed to load; don't overwrite it with a partial model.
    bool load_error = false;

    // --- learning -------------------------------------------------------------
    /// Add increment to the count of ngram, adding words as needed (or
    /// mapping unknown ones to <unk> without allow_new_words).
    bool count_ngram(std::span<const std::string_view> ngram, int increment = 1, bool allow_new_words = true);
    bool count_ngram(std::span<const WordId> wids, int increment = 1);
    /// Count all n-grams of the tokens; <unk> and <s> split the stream.
    void learn_tokens(const std::vector<std::string>& tokens, bool allow_new_words = true);
    int ngram_count(std::span<const std::string_view> ngram) const;

    // --- queries ----------------------------------------------------------------
    /// Predictions for context (history words + the prefix being typed).
    std::vector<Prediction> predict(const std::vector<std::string>& context, int limit = -1,
                                    uint32_t options = 0) const;
    int lookup_word(std::string_view word) const { return dictionary_.lookup_word(word); }
    /// Number of n-gram types of a level (0 = unigrams), removed ones excluded.
    int num_ngrams(int level) const;
    int num_word_types() const { return num_ngrams(0); }
    const Dictionary& dictionary() const { return dictionary_; }
    std::size_t memory_size() const;

    // --- files --------------------------------------------------------------------
    bool load(const std::filesystem::path& file, std::string* error = nullptr);
    bool save(const std::filesystem::path& file) const;

private:
    struct Node {
        WordId wid = 0;
        uint32_t count = 0;
        uint32_t time = 0;           // recency: time of last use
        std::vector<Node> children;  // sorted by word id

        const Node* child(WordId w) const;
        Node& add_child(WordId w);
    };

    const Node* node(std::span<const WordId> wids) const;
    Node* add_node(std::span<const WordId> wids);
    void update_discounts();
    void candidates(const std::vector<WordId>& history, std::string_view prefix, uint32_t options,
                    std::vector<WordId>& out) const;
    void probs_abs_disc(const std::vector<WordId>& history, const std::vector<WordId>& words,
                        std::vector<double>& vp) const;
    void probs_recency(const std::vector<WordId>& history, const std::vector<WordId>& words,
                       std::vector<double>& vp) const;
    void assure_control_words();

    template <class F>
    void for_each_ngram(const Node& n, std::vector<WordId>& path, F&& f) const;

    int order_ = 3;
    Dictionary dictionary_;
    Node root_;
    uint32_t current_time_ = 0;
    std::vector<int> num_ngrams_;  // per level, count > 0
    std::vector<int> n1s_, n2s_;   // n-grams with count 1 and 2 per level
    std::vector<double> ds_;       // absolute discounting parameters
};

/// Onboard's overlay merge: later models override the probabilities of
/// earlier ones for the words they share.
std::vector<Prediction> overlay_predict(std::span<const DynamicModel* const> models,
                                        const std::vector<std::string>& context, int limit, uint32_t options);

/// Order given in a model file's header, 0 if unreadable.
int read_order(const std::filesystem::path& file);

}  // namespace onboard::lm
