// Copyright © 2009-2014 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lm.hpp"

#include <glib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <unordered_map>
#include <numeric>

namespace onboard::lm {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view CONTROL_WORDS[NUM_CONTROL_WORDS] = {"<unk>", "<s>", "</s>", "<num>"};

/// Next code point of a NUL-terminated UTF-8 string; 0 at its end.
char32_t next_char(const char*& s)
{
    if (!*s)
        return 0;
    const auto c = static_cast<unsigned char>(*s);
    if (c < 0x80) {
        ++s;
        return c;
    }
    const gunichar u = g_utf8_get_char_validated(s, -1);
    if (u == static_cast<gunichar>(-1) || u == static_cast<gunichar>(-2)) {
        ++s;  // invalid byte, skip it
        return 0xfffd;
    }
    s = g_utf8_next_char(s);
    return u;
}

std::u32string decode(std::string_view s)
{
    const std::string tmp(s);
    std::u32string out;
    for (const char* p = tmp.c_str(); *p;)
        out.push_back(next_char(p));
    return out;
}

char32_t lower(char32_t c)
{
    if (c < 0x80)
        return (c >= 'A' && c <= 'Z') ? c + 32 : c;
    return g_unichar_tolower(c);
}

bool is_upper(char32_t c)
{
    if (c < 0x80)
        return c >= 'A' && c <= 'Z';
    return g_unichar_isupper(c);
}

/// Port of PrefixCmp: matching of a prefix with the prediction options.
class PrefixMatcher {
public:
    PrefixMatcher(std::string_view prefix, uint32_t options) : prefix_(decode(prefix)), options_(options)
    {
        using namespace Options;
        if (!(options & CASE_INSENSITIVE_SMART) && (options & CASE_INSENSITIVE))
            for (char32_t& c : prefix_)
                c = lower(c);
        if (!(options & ACCENT_INSENSITIVE_SMART) && (options & ACCENT_INSENSITIVE))
            for (char32_t& c : prefix_)
                c = remove_accent(c);
    }

    bool matches(const char* s) const
    {
        using namespace Options;
        const char* p = s;
        if (const char32_t first = next_char(p)) {
            if ((options_ & IGNORE_CAPITALIZED) && is_upper(first))
                return false;
            if ((options_ & IGNORE_NON_CAPITALIZED) && !is_upper(first))
                return false;
        }
        for (const char32_t c2 : prefix_) {
            char32_t c1 = next_char(s);
            if (options_ & CASE_INSENSITIVE_SMART) {
                if (!is_upper(c2))
                    c1 = lower(c1);
            }
            else if (options_ & CASE_INSENSITIVE) {
                c1 = lower(c1);
            }
            if (options_ & ACCENT_INSENSITIVE_SMART) {
                if (remove_accent(c2) == c2)
                    c1 = remove_accent(c1);
            }
            else if (options_ & ACCENT_INSENSITIVE) {
                c1 = remove_accent(c1);
            }
            if (c1 == 0 || c1 != c2)
                return false;
        }
        return true;
    }

private:
    std::u32string prefix_;
    uint32_t options_;
};

std::vector<std::string_view> split_ws(std::string_view line)
{
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r' || line[i] == '\n'))
            ++i;
        const std::size_t b = i;
        while (i < line.size() && !(line[i] == ' ' || line[i] == '\t' || line[i] == '\r' || line[i] == '\n'))
            ++i;
        if (i > b)
            out.push_back(line.substr(b, i - b));
    }
    return out;
}

long to_long(std::string_view s)
{
    long v = 0;
    bool neg = false;
    std::size_t i = 0;
    if (i < s.size() && (s[i] == '-' || s[i] == '+'))
        neg = s[i++] == '-';
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i)
        v = v * 10 + (s[i] - '0');
    return neg ? -v : v;
}

template <class T>
long binsearch(const std::vector<T>& v, T key)
{
    const auto it = std::lower_bound(v.begin(), v.end(), key);
    return (it != v.end() && *it == key) ? it - v.begin() : -1;
}

}  // namespace

char32_t remove_accent(char32_t c)
{
    if (c < 0x80)
        return c;
    gunichar decomposed[G_UNICHAR_MAX_DECOMPOSITION_LENGTH];
    const gsize n = g_unichar_fully_decompose(c, FALSE, decomposed, G_N_ELEMENTS(decomposed));
    if (n > 1 && g_unichar_isalpha(decomposed[0]))
        return decomposed[0];
    // letters that don't decompose, as in Onboard's accent table
    switch (c) {
    case U'ß': return U's';
    case U'ø': return U'o';
    case U'Ø': return U'O';
    case U'đ': return U'd';
    case U'Đ': return U'D';
    case U'ł': return U'l';
    case U'Ł': return U'L';
    case U'ħ': return U'h';
    case U'Ħ': return U'H';
    default: return c;
    }
}

// ---------------------------------------------------------------------------
// Dictionary

void Dictionary::clear()
{
    std::string().swap(pool_);
    std::vector<uint32_t>().swap(offsets_);
    std::vector<WordId>().swap(sorted_);
    for (std::string_view w : CONTROL_WORDS) {
        offsets_.push_back(static_cast<uint32_t>(pool_.size()));
        pool_.append(w);
        pool_.push_back('\0');
    }
    sorted_.resize(NUM_CONTROL_WORDS);
    std::iota(sorted_.begin(), sorted_.end(), 0);
    std::sort(sorted_.begin(), sorted_.end(), [this](WordId a, WordId b) { return id_to_word(a) < id_to_word(b); });
}

std::string_view Dictionary::id_to_word(WordId wid) const
{
    if (wid >= offsets_.size())
        return {};
    return std::string_view(pool_.data() + offsets_[wid]);
}

std::size_t Dictionary::lower_bound(std::string_view word) const
{
    const auto it = std::lower_bound(sorted_.begin(), sorted_.end(), word,
                                     [this](WordId a, std::string_view w) { return id_to_word(a) < w; });
    return static_cast<std::size_t>(it - sorted_.begin());
}

WordId Dictionary::word_to_id(std::string_view word) const
{
    const std::size_t i = lower_bound(word);
    if (i < sorted_.size() && id_to_word(sorted_[i]) == word)
        return sorted_[i];
    return WID_NONE;
}

WordId Dictionary::add_word(std::string_view word)
{
    const std::size_t i = lower_bound(word);
    if (i < sorted_.size() && id_to_word(sorted_[i]) == word)
        return sorted_[i];
    const auto wid = static_cast<WordId>(offsets_.size());
    offsets_.push_back(static_cast<uint32_t>(pool_.size()));
    pool_.append(word);
    pool_.push_back('\0');
    sorted_.insert(sorted_.begin() + static_cast<long>(i), wid);
    return wid;
}

void Dictionary::add_words(std::span<const std::string_view> words)
{
    std::size_t bytes = pool_.size();
    for (std::string_view w : words)
        bytes += w.size() + 1;
    pool_.reserve(bytes);
    offsets_.reserve(offsets_.size() + words.size());
    for (std::string_view w : words) {
        if (std::find(std::begin(CONTROL_WORDS), std::end(CONTROL_WORDS), w) != std::end(CONTROL_WORDS))
            continue;  // always there
        offsets_.push_back(static_cast<uint32_t>(pool_.size()));
        pool_.append(w);
        pool_.push_back('\0');
    }
    sorted_.resize(offsets_.size());
    std::iota(sorted_.begin(), sorted_.end(), 0);
    std::stable_sort(sorted_.begin(), sorted_.end(),
                     [this](WordId a, WordId b) { return id_to_word(a) < id_to_word(b); });
    // duplicates stay unreachable, the first id wins
    sorted_.erase(std::unique(sorted_.begin(), sorted_.end(),
                              [this](WordId a, WordId b) { return id_to_word(a) == id_to_word(b); }),
                  sorted_.end());
    sorted_.shrink_to_fit();
}

void Dictionary::prefix_search(std::string_view prefix, const std::vector<WordId>* wids_in, std::vector<WordId>& out,
                               uint32_t options) const
{
    using namespace Options;
    const WordId min_wid = (options & INCLUDE_CONTROL_WORDS) ? WordId{0} : WordId{NUM_CONTROL_WORDS};
    if (wids_in) {
        const PrefixMatcher m(prefix, options);
        for (WordId wid : *wids_in)
            if (wid >= min_wid && wid < offsets_.size() && m.matches(pool_.data() + offsets_[wid]))
                out.push_back(wid);
        return;
    }
    constexpr uint32_t transforming = CASE_INSENSITIVE | CASE_INSENSITIVE_SMART | ACCENT_INSENSITIVE |
                                      ACCENT_INSENSITIVE_SMART | IGNORE_CAPITALIZED | IGNORE_NON_CAPITALIZED;
    if (!(options & transforming)) {  // exact prefix: a range of the sorted index
        for (std::size_t i = lower_bound(prefix); i < sorted_.size(); ++i) {
            const WordId wid = sorted_[i];
            if (!id_to_word(wid).starts_with(prefix))
                break;
            if (wid >= min_wid)
                out.push_back(wid);
        }
        return;
    }
    const PrefixMatcher m(prefix, options);
    for (WordId wid = min_wid; wid < offsets_.size(); ++wid)
        if (m.matches(pool_.data() + offsets_[wid]))
            out.push_back(wid);
}

int Dictionary::lookup_word(std::string_view word) const
{
    std::size_t i = lower_bound(word);
    if (i < sorted_.size() && id_to_word(sorted_[i]) == word)
        return 1;
    int count = 0;
    for (; i < sorted_.size() && id_to_word(sorted_[i]).starts_with(word); ++i)
        ++count;
    return -count;
}

std::size_t Dictionary::memory_size() const
{
    return sizeof(*this) + pool_.capacity() + offsets_.capacity() * sizeof(uint32_t) +
           sorted_.capacity() * sizeof(WordId);
}

// ---------------------------------------------------------------------------
// DynamicModel

const DynamicModel::Node* DynamicModel::Node::child(WordId w) const
{
    const auto it = std::lower_bound(children.begin(), children.end(), w,
                                     [](const Node& n, WordId id) { return n.wid < id; });
    return (it != children.end() && it->wid == w) ? &*it : nullptr;
}

DynamicModel::Node& DynamicModel::Node::add_child(WordId w)
{
    auto it = std::lower_bound(children.begin(), children.end(), w,
                               [](const Node& n, WordId id) { return n.wid < id; });
    if (it != children.end() && it->wid == w)
        return *it;
    Node n;
    n.wid = w;
    return *children.insert(it, std::move(n));
}

DynamicModel::DynamicModel(int order)
{
    set_order(order);
}

void DynamicModel::set_order(int order)
{
    order_ = std::max(order, 2);  // order 1 is a degenerated bigram model
    recency_lambdas.resize(static_cast<std::size_t>(order_), 0.3);
    clear();
}

void DynamicModel::clear()
{
    dictionary_.clear();
    root_ = Node{};
    current_time_ = 0;
    num_ngrams_.assign(static_cast<std::size_t>(order_), 0);
    n1s_.assign(static_cast<std::size_t>(order_), 0);
    n2s_.assign(static_cast<std::size_t>(order_), 0);
    ds_.assign(static_cast<std::size_t>(order_), 0.1);
    assure_control_words();
    modified = false;
}

void DynamicModel::assure_control_words()
{
    for (WordId wid = 0; wid < NUM_CONTROL_WORDS; ++wid) {
        const Node* n = root_.child(wid);
        if (!n || n->count == 0) {
            const WordId w[1] = {wid};
            count_ngram(std::span<const WordId>(w, 1), 1);
        }
    }
}

const DynamicModel::Node* DynamicModel::node(std::span<const WordId> wids) const
{
    const Node* n = &root_;
    for (WordId w : wids) {
        n = n->child(w);
        if (!n)
            return nullptr;
    }
    return n;
}

DynamicModel::Node* DynamicModel::add_node(std::span<const WordId> wids)
{
    Node* n = &root_;
    for (WordId w : wids)
        n = &n->add_child(w);
    return n;
}

bool DynamicModel::count_ngram(std::span<const WordId> wids, int increment)
{
    if (wids.empty() || wids.size() > static_cast<std::size_t>(order_))
        return false;
    Node* n = add_node(wids);
    const std::size_t level = wids.size() - 1;
    const uint32_t old = n->count;
    const long updated = std::max(0L, static_cast<long>(old) + increment);
    n->count = static_cast<uint32_t>(updated);

    if (old == 1)
        --n1s_[level];
    if (old == 2)
        --n2s_[level];
    if (n->count == 1)
        ++n1s_[level];
    if (n->count == 2)
        ++n2s_[level];
    if (old == 0 && n->count > 0)
        ++num_ngrams_[level];
    else if (old > 0 && n->count == 0)
        --num_ngrams_[level];

    n->time = ++current_time_;  // recency: an ever increasing integer
    update_discounts();
    modified = true;
    return true;
}

bool DynamicModel::count_ngram(std::span<const std::string_view> ngram, int increment, bool allow_new_words)
{
    std::vector<WordId> wids;
    wids.reserve(ngram.size());
    for (std::string_view w : ngram) {
        WordId wid = dictionary_.word_to_id(w);
        if (wid == WID_NONE)
            wid = allow_new_words ? dictionary_.add_word(w) : UNKNOWN_WORD_ID;
        wids.push_back(wid);
    }
    return count_ngram(wids, increment);
}

int DynamicModel::ngram_count(std::span<const std::string_view> ngram) const
{
    std::vector<WordId> wids;
    for (std::string_view w : ngram) {
        const WordId wid = dictionary_.word_to_id(w);
        if (wid == WID_NONE)
            return 0;
        wids.push_back(wid);
    }
    const Node* n = node(wids);
    return n ? static_cast<int>(n->count) : 0;
}

void DynamicModel::update_discounts()
{
    for (std::size_t i = 0; i < ds_.size(); ++i) {
        const int n1 = n1s_[i];
        const int n2 = n2s_[i];
        // deleted estimation, Ney, Essen and Kneser 1994; guess for tiny corpora
        ds_[i] = (n1 == 0 || n2 == 0) ? 0.1 : n1 / (n1 + 2.0 * n2);
    }
}

void DynamicModel::learn_tokens(const std::vector<std::string>& tokens, bool allow_new_words)
{
    // Don't let <unk> into the model and don't learn across sentence marks.
    std::vector<std::vector<std::string_view>> sections(1);
    for (const std::string& t : tokens) {
        if (t == "<unk>") {
            sections.emplace_back();
        }
        else if (t == "<s>") {
            sections.emplace_back();
            sections.back().push_back(t);  // <s> starts the next section
        }
        else {
            sections.back().push_back(t);
        }
    }
    for (const auto& section : sections)
        for (std::size_t i = 0; i < section.size(); ++i)
            for (std::size_t n = 1; n <= static_cast<std::size_t>(order_) && i + n <= section.size(); ++n)
                count_ngram(std::span<const std::string_view>(section.data() + i, n), 1, allow_new_words);
}

int DynamicModel::num_ngrams(int level) const
{
    return level >= 0 && level < order_ ? num_ngrams_[static_cast<std::size_t>(level)] : 0;
}

std::size_t DynamicModel::memory_size() const
{
    std::size_t sum = sizeof(*this) + dictionary_.memory_size();
    std::vector<const Node*> stack{&root_};
    while (!stack.empty()) {
        const Node* n = stack.back();
        stack.pop_back();
        sum += n->children.capacity() * sizeof(Node);
        for (const Node& c : n->children)
            stack.push_back(&c);
    }
    return sum;
}

void DynamicModel::candidates(const std::vector<WordId>& history, std::string_view prefix, uint32_t options,
                              std::vector<WordId>& out) const
{
    using namespace Options;
    auto has_unigram = [this](WordId wid) {
        const Node* n = root_.child(wid);
        return n && n->count > 0;
    };
    const bool has_prefix = !prefix.empty();
    const bool only_predictions = !has_prefix && !history.empty() && !(options & INCLUDE_CONTROL_WORDS);
    if (has_prefix || only_predictions || (options & FILTER_OPTIONS)) {
        if (only_predictions) {
            // words following the last word (bigrams)
            std::vector<WordId> followers;
            const WordId h[1] = {history.back()};
            if (const Node* n = node(std::span<const WordId>(h, 1)))
                for (const Node& c : n->children)
                    if (c.count > 0)
                        followers.push_back(c.wid);
            dictionary_.prefix_search({}, &followers, out, options);
        }
        else {
            std::vector<WordId> found;
            dictionary_.prefix_search(prefix, nullptr, found, options);
            for (WordId wid : found)
                if (has_unigram(wid))
                    out.push_back(wid);
        }
        std::sort(out.begin(), out.end());
    }
    else {
        const WordId min_wid = (options & INCLUDE_CONTROL_WORDS) ? WordId{0} : WordId{NUM_CONTROL_WORDS};
        for (const Node& c : root_.children)
            if (c.wid >= min_wid && c.count > 0)
                out.push_back(c.wid);
    }
}

void DynamicModel::probs_abs_disc(const std::vector<WordId>& history, const std::vector<WordId>& words,
                                  std::vector<double>& vp) const
{
    const std::size_t size = words.size();
    vp.assign(size, 1.0 / std::max(1, num_word_types()));  // order 0: uniform distribution
    std::vector<uint32_t> vc(size);

    for (int j = 0; j < order_; ++j) {
        const std::span<const WordId> h(history.data() + history.size() - static_cast<std::size_t>(j),
                                        static_cast<std::size_t>(j));
        const Node* hnode = node(h);
        if (!hnode)
            continue;
        int n1prx = 0;  // number of word types following the history
        double cs = 0;  // total occurrences of the history
        for (const Node& c : hnode->children)
            if (c.count) {
                ++n1prx;
                cs += c.count;
            }
        if (!n1prx)
            break;  // don't reset the probabilities of unknown histories
        std::fill(vc.begin(), vc.end(), 0);
        if (hnode->children.size() < size) {
            for (const Node& c : hnode->children)
                if (const long i = binsearch(words, c.wid); i >= 0)
                    vc[static_cast<std::size_t>(i)] = c.count;
        }
        else {
            for (std::size_t i = 0; i < size; ++i)
                if (const Node* c = hnode->child(words[i]))
                    vc[i] = c->count;
        }
        const double d = ds_[static_cast<std::size_t>(j)];
        const double l1 = d / cs * n1prx;  // 1 - lambda
        for (std::size_t i = 0; i < size; ++i)
            vp[i] = std::max(0.0, vc[i] - d) / cs + l1 * vp[i];
    }
}

void DynamicModel::probs_recency(const std::vector<WordId>& history, const std::vector<WordId>& words,
                                 std::vector<double>& vp) const
{
    const std::size_t size = words.size();
    vp.assign(size, 1.0 / std::max(1, num_word_types()));
    std::vector<double> vt(size);
    auto weight = [this](const Node& n) {
        return std::pow(2.0, -(static_cast<double>(current_time_) - n.time) / recency_halflife);
    };

    for (int j = 0; j < order_; ++j) {
        const std::span<const WordId> h(history.data() + history.size() - static_cast<std::size_t>(j),
                                        static_cast<std::size_t>(j));
        const Node* hnode = node(h);
        if (!hnode)
            continue;
        bool any = false;
        double cs = 0;
        for (const Node& c : hnode->children)
            if (c.count) {
                any = true;
                cs += weight(c);
            }
        if (!any)
            break;
        if (cs <= 0)
            continue;
        std::fill(vt.begin(), vt.end(), 0.0);
        for (const Node& c : hnode->children)
            if (c.count)
                if (const long i = binsearch(words, c.wid); i >= 0)
                    vt[static_cast<std::size_t>(i)] = weight(c);
        const double lambda = recency_lambdas[static_cast<std::size_t>(j)];
        for (std::size_t i = 0; i < size; ++i)
            vp[i] = lambda * (vt[i] / cs) + (1.0 - lambda) * vp[i];
    }
}

std::vector<Prediction> DynamicModel::predict(const std::vector<std::string>& context, int limit,
                                              uint32_t options) const
{
    std::vector<Prediction> results;
    if (context.empty() || num_word_types() == 0)
        return results;

    // history padded/cut to order-1 words, unknown words map to <unk>
    std::vector<WordId> history(static_cast<std::size_t>(order_ - 1), UNKNOWN_WORD_ID);
    const std::size_t n = std::min(context.size() - 1, history.size());
    for (std::size_t i = 0; i < n; ++i) {
        const WordId wid = dictionary_.word_to_id(context[context.size() - 1 - n + i]);
        history[history.size() - n + i] = wid == WID_NONE ? UNKNOWN_WORD_ID : wid;
    }
    const std::vector<WordId> real_history(history.end() - static_cast<long>(n), history.end());

    std::vector<WordId> wids;
    candidates(real_history, context.back(), options, wids);
    if (wids.empty())
        return results;

    std::vector<double> probs;
    probs_abs_disc(history, wids, probs);
    if (recency_enabled && recency_ratio > 0) {
        std::vector<double> pr;
        probs_recency(history, wids, pr);
        for (std::size_t i = 0; i < probs.size(); ++i)
            probs[i] = probs[i] * (1.0 - recency_ratio) + pr[i] * recency_ratio;
    }

    std::vector<std::size_t> order(wids.size());
    std::iota(order.begin(), order.end(), 0);
    if (!(options & Options::NO_SORT))
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return probs[a] > probs[b]; });
    std::size_t count = order.size();
    if (limit >= 0)
        count = std::min(count, static_cast<std::size_t>(limit));
    results.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        results.push_back({std::string(dictionary_.id_to_word(wids[order[i]])), probs[order[i]]});
    return results;
}

// --- files --------------------------------------------------------------------

bool DynamicModel::load(const fs::path& file, std::string* error)
{
    auto fail = [&](std::string msg) {
        clear();
        load_error = true;
        if (error)
            *error = std::move(msg);
        return false;
    };

    std::ifstream in(file, std::ios::binary);
    if (!in)
        return fail("can't open " + file.string());

    enum class State { Begin, Counts, NGramsHead, NGrams, Done } state = State::Begin;
    std::vector<int> counts;
    std::vector<bool> levels_read;  // sections that were there, with their declared counts
    int level = 0;
    int new_order = 0;
    std::vector<std::string> unigram_words;
    std::vector<std::pair<uint32_t, uint32_t>> unigram_values;  // count, time
    std::vector<std::string_view> word_views;
    std::vector<WordId> wids;
    std::string line;
    int read_at_level = 0;

    auto finish_level = [&]() -> bool {
        if (level == 1) {
            std::vector<std::string_view> views(unigram_words.begin(), unigram_words.end());
            dictionary_.add_words(views);
            root_.children.reserve(root_.children.size() + unigram_words.size());
            for (std::size_t i = 0; i < unigram_words.size(); ++i) {
                const WordId wid = dictionary_.word_to_id(unigram_words[i]);
                const WordId w[1] = {wid};
                Node* n = add_node(std::span<const WordId>(w, 1));
                if (n->count == 0)
                    count_ngram(std::span<const WordId>(w, 1), static_cast<int>(unigram_values[i].first));
                else
                    count_ngram(std::span<const WordId>(w, 1),
                                static_cast<int>(unigram_values[i].first) - static_cast<int>(n->count));
                add_node(std::span<const WordId>(w, 1))->time = unigram_values[i].second;
            }
            std::vector<std::string>().swap(unigram_words);
            std::vector<std::pair<uint32_t, uint32_t>>().swap(unigram_values);
        }
        return true;
    };

    while (std::getline(in, line)) {
        const auto toks = split_ws(line);
        if (toks.empty())
            continue;
        if (state == State::NGrams) {
            if (toks[0].starts_with('\\')) {  // end of section
                finish_level();
                const int expected = counts[static_cast<std::size_t>(level - 1)];
                if (read_at_level != expected)
                    return fail("unexpected n-gram count for level " + std::to_string(level) + ": expected " +
                                std::to_string(expected) + ", read " + std::to_string(read_at_level));
                levels_read.resize(counts.size());
                levels_read[static_cast<std::size_t>(level - 1)] = true;
                state = State::NGramsHead;
            }
            else {
                if (static_cast<int>(toks.size()) < level + 1)
                    return fail("too few tokens for n-gram level " + std::to_string(level));
                std::size_t t = 0;
                const long count = to_long(toks[t++]);
                uint32_t time = 0;
                if (static_cast<int>(toks.size()) >= level + 2)
                    time = static_cast<uint32_t>(to_long(toks[t++]));
                ++read_at_level;
                if (count <= 0)
                    continue;  // removed n-gram
                if (level == 1) {
                    unigram_words.emplace_back(toks[t]);
                    unigram_values.emplace_back(static_cast<uint32_t>(count), time);
                }
                else {
                    word_views.assign(toks.begin() + static_cast<long>(t),
                                      toks.begin() + static_cast<long>(t) + level);
                    wids.clear();
                    for (std::string_view w : word_views) {
                        WordId wid = dictionary_.word_to_id(w);
                        if (wid == WID_NONE)
                            wid = dictionary_.add_word(w);
                        wids.push_back(wid);
                    }
                    count_ngram(wids, static_cast<int>(count));
                    add_node(wids)->time = time;
                }
                continue;
            }
        }
        else if (state == State::Begin) {
            if (toks[0].starts_with("\\data\\"))
                state = State::Counts;
            continue;
        }
        else if (state == State::Counts) {
            if (toks[0] == "ngram" && toks.size() >= 2) {
                const std::string_view spec = toks[1];
                const auto eq = spec.find('=');
                if (eq != std::string_view::npos) {
                    const int lvl = static_cast<int>(to_long(spec.substr(0, eq)));
                    const int cnt = static_cast<int>(to_long(spec.substr(eq + 1)));
                    if (lvl >= 1 && lvl <= 16) {
                        new_order = std::max(new_order, lvl);
                        counts.resize(static_cast<std::size_t>(new_order));
                        counts[static_cast<std::size_t>(lvl - 1)] = cnt;
                    }
                }
                continue;
            }
            const bool recency = recency_enabled;
            const double ratio = recency_ratio, halflife = recency_halflife;
            const auto lambdas = recency_lambdas;
            set_order(new_order);
            recency_enabled = recency;
            recency_ratio = ratio;
            recency_halflife = halflife;
            if (!lambdas.empty())
                for (std::size_t i = 0; i < recency_lambdas.size() && i < lambdas.size(); ++i)
                    recency_lambdas[i] = lambdas[i];
            state = State::NGramsHead;
        }
        if (state == State::NGramsHead) {
            if (toks[0].starts_with("\\end\\")) {
                levels_read.resize(counts.size());
                for (std::size_t i = 0; i < counts.size(); ++i)
                    if (counts[i] > 0 && !levels_read[i])
                        return fail("missing section of " + std::to_string(i + 1) + "-grams");
                state = State::Done;
                break;
            }
            int lvl = 0;
            if (toks[0].starts_with('\\') && toks[0].ends_with("-grams:"))
                lvl = static_cast<int>(to_long(toks[0].substr(1)));
            if (lvl < 1 || lvl > new_order)
                return fail("unexpected n-gram level in " + std::string(toks[0]));
            level = lvl;
            read_at_level = 0;
            state = State::NGrams;
        }
    }
    if (state != State::Done)
        return fail("unexpected end of file");

    // Removed n-grams in the file don't count.
    assure_control_words();
    uint32_t max_time = 0;
    std::vector<Node*> stack{&root_};
    while (!stack.empty()) {
        Node* n = stack.back();
        stack.pop_back();
        n->children.shrink_to_fit();
        for (Node& c : n->children) {
            max_time = std::max(max_time, c.time);
            stack.push_back(&c);
        }
    }
    current_time_ = max_time;
    modified = false;
    load_error = false;
    return true;
}

template <class F>
void DynamicModel::for_each_ngram(const Node& n, std::vector<WordId>& path, F&& f) const
{
    for (const Node& c : n.children) {
        path.push_back(c.wid);
        f(path, c);
        for_each_ngram(c, path, f);
        path.pop_back();
    }
}

bool DynamicModel::save(const fs::path& file) const
{
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out << "\n\\data\\\n";
    for (int i = 0; i < order_; ++i)
        out << "ngram " << i + 1 << '=' << num_ngrams(i) << '\n';
    for (int level = 1; level <= order_; ++level) {
        out << "\n\\" << level << "-grams:\n";
        std::vector<WordId> path;
        for_each_ngram(root_, path, [&](const std::vector<WordId>& wids, const Node& n) {
            if (static_cast<int>(wids.size()) != level || n.count == 0)
                return;
            out << n.count;
            if (recency_enabled)
                out << ' ' << n.time;
            for (WordId w : wids)
                out << ' ' << dictionary_.id_to_word(w);
            out << '\n';
        });
    }
    out << "\n\\end\\\n";
    out.flush();
    return static_cast<bool>(out);
}

int read_order(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::string line;
    bool data = false;
    int order = 0;
    while (std::getline(in, line)) {
        const auto toks = split_ws(line);
        if (toks.empty())
            continue;
        if (!data) {
            data = toks[0].starts_with("\\data\\");
            continue;
        }
        if (toks[0] != "ngram" || toks.size() < 2)
            break;
        order = std::max(order, static_cast<int>(to_long(toks[1])));
    }
    return order;
}

// ---------------------------------------------------------------------------

std::vector<Prediction> overlay_predict(std::span<const DynamicModel* const> models,
                                        const std::vector<std::string>& context, int limit, uint32_t options)
{
    // A later model overrides the probability of every word it knows, also
    // of words outside its own best ones: each model returns all of its
    // candidates, the limit applies to the merged result.
    std::unordered_map<std::string, double> merged;
    for (const DynamicModel* m : models)
        if (m)
            for (Prediction& p : m->predict(context, -1, options | Options::NO_SORT))
                merged.insert_or_assign(std::move(p.word), p.p);
    std::vector<Prediction> results;
    results.reserve(merged.size());
    for (auto& [word, p] : merged)
        results.push_back({word, p});
    // by probability, equal ones alphabetically: independent of the hash order
    auto better = [](const Prediction& a, const Prediction& b) { return a.p != b.p ? a.p > b.p : a.word < b.word; };
    const bool sort = !(options & Options::NO_SORT);
    if (limit >= 0 && static_cast<std::size_t>(limit) < results.size()) {
        if (sort)
            std::partial_sort(results.begin(), results.begin() + limit, results.end(), better);
        results.resize(static_cast<std::size_t>(limit));
    }
    else if (sort) {
        std::sort(results.begin(), results.end(), better);
    }
    return results;
}

}  // namespace onboard::lm
