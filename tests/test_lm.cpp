// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Word prediction: tokenizer and language models. Cases follow the doctests
// of Onboard's pypredict.

#include "test.hpp"

#include "core/lm.hpp"
#include "core/tokenizer.hpp"

#include <glib.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include <unistd.h>

using namespace onboard::lm;
namespace fs = std::filesystem;

namespace {

std::vector<std::string> toks(std::string_view text) { return token_texts(tokenize_text(text)); }
std::vector<std::string> ctx(std::string_view text) { return token_texts(tokenize_context(text)); }
using V = std::vector<std::string>;

std::vector<std::string> words(const std::vector<Prediction>& ps)
{
    std::vector<std::string> out;
    for (const auto& p : ps)
        out.push_back(p.word);
    return out;
}

fs::path temp_file(const char* name)
{
    return fs::path(g_get_tmp_dir()) / (std::string("onboard-cpp-test-") + std::to_string(getpid()) + name);
}

}  // namespace

TEST(tokenize_text_basics)
{
    CHECK((toks("We saw whales") == V{"We", "saw", "whales"}));
    CHECK((toks("We saw whales ") == V{"We", "saw", "whales"}));
    CHECK((toks("Hello there! We saw 5 whales ") == V{"Hello", "there", "<s>", "We", "saw", "<num>", "whales"}));
    CHECK((toks("it's a well-known fact") == V{"it's", "a", "well-known", "fact"}));
    CHECK((toks("3.14 and -2,5 or .5") == V{"<num>", "and", "<num>", "or", "<num>"}));
    CHECK((toks("ls --all -l | grep") == V{"ls", "--all", "-l", "|", "grep"}));
    CHECK((toks("http://user:secret@host ---") == V{"http", "user", "<unk>", "host", "<unk>"}));
    CHECK((toks("Über größe Straße") == V{"Über", "größe", "Straße"}));
    CHECK((toks("one <s> two") == V{"one", "<s>", "two"}));
}

TEST(tokenize_spans_are_byte_offsets)
{
    const auto t = tokenize_text("ä bc");
    CHECK_EQ(t.size(), 2u);
    CHECK_EQ(t[0].begin, 0u);
    CHECK_EQ(t[0].end, 2u);
    CHECK_EQ(t[1].begin, 3u);
    CHECK_EQ(t[1].end, 5u);
}

TEST(split_sentences_like_onboard)
{
    const std::string text = "Hello there. How are you?  Fine";
    const auto s = split_sentences(text);
    CHECK_EQ(s.size(), 3u);
    CHECK_EQ(text.substr(s[0].first, s[0].second - s[0].first), std::string("Hello there."));
    CHECK_EQ(text.substr(s[1].first, s[1].second - s[1].first), std::string("How are you?"));
    CHECK_EQ(text.substr(s[2].first, s[2].second - s[2].first), std::string("Fine"));
    CHECK_EQ(split_sentences("Hello.").size(), 1u);  // no whitespace after the period
}

TEST(tokenize_context_prefix)
{
    CHECK((ctx("") == V{}));
    CHECK((ctx("We saw wha") == V{"We", "saw", "wha"}));
    CHECK((ctx("We saw ") == V{"We", "saw", ""}));
    CHECK((ctx("Hello. ") == V{"Hello", "<s>", ""}));
    CHECK((ctx("Hello.") == V{"Hello", ""}));
    CHECK((ctx("ls -") == V{"ls", "-"}));
    CHECK((ctx("well-") == V{"well-"}));
    CHECK_EQ(last_context_fragment("We saw wha"), std::string("wha"));
    CHECK_EQ(last_context_fragment("We saw "), std::string(""));
}

TEST(dictionary_lookup_and_prefix)
{
    Dictionary d;
    const std::vector<std::string_view> ws{"apple", "Apfel", "apricot", "banana", "éclair"};
    d.add_words(ws);
    CHECK_EQ(d.size(), 9u);  // with the control words
    CHECK(d.word_to_id("apple") != WID_NONE);
    CHECK(d.word_to_id("pear") == WID_NONE);
    CHECK_EQ(d.id_to_word(d.word_to_id("banana")), std::string_view("banana"));
    CHECK_EQ(d.lookup_word("apple"), 1);
    CHECK_EQ(d.lookup_word("ap"), -2);  // apple, apricot
    CHECK_EQ(d.lookup_word("x"), 0);

    auto search = [&](std::string_view prefix, uint32_t options) {
        std::vector<WordId> out;
        d.prefix_search(prefix, nullptr, out, options);
        std::vector<std::string> r;
        for (WordId w : out)
            r.emplace_back(d.id_to_word(w));
        std::sort(r.begin(), r.end());
        return r;
    };
    CHECK((search("ap", 0) == V{"apple", "apricot"}));
    CHECK((search("ap", Options::CASE_INSENSITIVE_SMART) == V{"Apfel", "apple", "apricot"}));
    CHECK((search("Ap", Options::CASE_INSENSITIVE_SMART) == V{"Apfel"}));
    CHECK((search("ecl", Options::ACCENT_INSENSITIVE_SMART) == V{"éclair"}));
    CHECK((search("", Options::IGNORE_NON_CAPITALIZED) == V{"Apfel"}));

    const WordId added = d.add_word("cherry");
    CHECK_EQ(d.word_to_id("cherry"), added);
    CHECK_EQ(d.add_word("cherry"), added);
}

TEST(remove_accent_folds_letters)
{
    CHECK(remove_accent(U'é') == U'e');
    CHECK(remove_accent(U'Ü') == U'U');
    CHECK(remove_accent(U'ß') == U's');
    CHECK(remove_accent(U'x') == U'x');
}

TEST(dynamic_model_learn_and_predict)
{
    DynamicModel m(3);
    m.learn_tokens({"the", "quick", "brown", "fox", "<s>", "the", "quick", "red", "fox", "<s>", "the", "lazy",
                    "dog"});
    CHECK_EQ(m.ngram_count(std::vector<std::string_view>{"the"}), 3);
    CHECK_EQ(m.ngram_count(std::vector<std::string_view>{"the", "quick"}), 2);
    CHECK_EQ(m.ngram_count(std::vector<std::string_view>{"<s>", "the"}), 2);
    CHECK_EQ(m.ngram_count(std::vector<std::string_view>{"fox", "<s>"}), 0);  // not across sentences

    // completion of a prefix: frequent words first
    auto p = m.predict({"q"}, 5);
    CHECK((words(p) == V{"quick"}));
    // prediction after a known word: its followers, the more frequent first
    p = m.predict({"the", ""}, 5);
    CHECK((words(p) == V{"quick", "lazy"}));
    p = m.predict({"quick", ""}, 5);
    CHECK_EQ(p.size(), 2u);
    CHECK(p[0].p == p[1].p);  // brown and red, equally likely
    // probabilities of a full distribution sum up to one
    double sum = 0;
    for (const auto& r : m.predict({"the", "q"}, -1, Options::INCLUDE_CONTROL_WORDS))
        sum += r.p;
    CHECK(sum > 0.0 && sum <= 1.0 + 1e-9);
}

TEST(dynamic_model_case_options)
{
    DynamicModel m(2);
    m.learn_tokens({"Hello", "hello", "help", "Helsinki"});
    CHECK((words(m.predict({"hel"}, -1, Options::CASE_INSENSITIVE_SMART)).size() == 4u));
    CHECK((words(m.predict({"Hel"}, -1, Options::CASE_INSENSITIVE_SMART)).size() == 2u));
    const auto caps = words(m.predict({""}, -1, Options::IGNORE_NON_CAPITALIZED));
    CHECK_EQ(caps.size(), 2u);
}

TEST(dynamic_model_save_load_roundtrip)
{
    const fs::path file = temp_file("-model.lm");
    DynamicModel m(3);
    m.recency_enabled = true;
    m.learn_tokens({"alpha", "beta", "gamma", "<s>", "alpha", "beta", "delta"});
    CHECK(m.save(file));

    DynamicModel l(3);
    l.recency_enabled = true;
    std::string error;
    CHECK(l.load(file, &error));
    CHECK_EQ(error, std::string());
    CHECK_EQ(l.order(), 3);
    CHECK_EQ(l.ngram_count(std::vector<std::string_view>{"alpha", "beta"}), 2);
    CHECK_EQ(l.ngram_count(std::vector<std::string_view>{"alpha", "beta", "delta"}), 1);
    CHECK_EQ(l.num_ngrams(0), m.num_ngrams(0));
    CHECK_EQ(l.num_ngrams(2), m.num_ngrams(2));
    CHECK((words(l.predict({"alpha", "beta", ""}, 2)) == words(m.predict({"alpha", "beta", ""}, 2))));
    CHECK(!l.modified);
    CHECK_EQ(read_order(file), 3);
    fs::remove(file);

    // truncated file: an error, and the model stays empty
    std::ofstream(file) << "\\data\\\nngram 1=5\n\n\\1-grams:\n3 a\n";
    DynamicModel bad;
    CHECK(!bad.load(file, &error));
    CHECK(bad.load_error);
    CHECK(!error.empty());

    // a declared section that isn't there
    std::ofstream(file) << "\\data\\\nngram 1=1\nngram 2=1\n\n\\1-grams:\n3 a\n\n\\end\\\n";
    DynamicModel partial(2);
    error.clear();
    CHECK(!partial.load(file, &error));
    CHECK(partial.load_error);
    CHECK(error.find("2-grams") != std::string::npos);
    fs::remove(file);
}

TEST(system_model_loads_and_predicts)
{
    const fs::path file = fs::path(ONBOARD_SOURCE_DATA_DIR) / "models" / "en_US.lm";
    if (!fs::exists(file))
        return;  // models not in this checkout
    DynamicModel m;
    std::string error;
    CHECK(m.load(file, &error));
    CHECK_EQ(m.order(), 2);
    CHECK(m.num_word_types() > 40000);
    const auto p = words(m.predict({"<s>", "th"}, 3, Options::CASE_INSENSITIVE_SMART));
    CHECK_EQ(p.size(), 3u);
    CHECK(!p.empty() && (p[0] == "the" || p[0] == "The"));
    CHECK(m.memory_size() < 4u * 1024 * 1024);
}

TEST(overlay_prefers_later_models)
{
    DynamicModel system(2), user(2);
    system.learn_tokens({"house", "house", "horse"});
    user.learn_tokens({"horse", "horse", "horse", "hovercraft"});
    const DynamicModel* models[] = {&system, &user};
    const auto p = overlay_predict(models, {"ho"}, -1, 0);
    CHECK_EQ(p.size(), 3u);
    CHECK_EQ(p[0].word, std::string("horse"));  // the user's probability wins
}

TEST(overlay_limit_applies_after_the_overrides)
{
    // the user model knows "apple" but doesn't rank it among its best
    DynamicModel system(1), user(1);
    for (int i = 0; i < 1000; ++i)
        system.count_ngram(std::vector<std::string_view>{"apple"});
    system.count_ngram(std::vector<std::string_view>{"apricot"});
    user.count_ngram(std::vector<std::string_view>{"apple"});
    for (int i = 0; i < 10; ++i) {
        user.count_ngram(std::vector<std::string_view>{"apricot"});
        user.count_ngram(std::vector<std::string_view>{"avocado"});
    }
    const DynamicModel* models[] = {&system, &user};
    const auto best = overlay_predict(models, {"a"}, 1, 0);
    CHECK_EQ(best.size(), 1u);
    CHECK(!best.empty() && best[0].word != "apple");
    const auto all = overlay_predict(models, {"a"}, -1, 0);
    CHECK_EQ(all.size(), 3u);
    CHECK_EQ(all.back().word, std::string("apple"));
}
