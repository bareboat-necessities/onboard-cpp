// Copyright © 2012-2014 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Python original works with regular expressions; this is a hand-written
// scanner over code points that matches the same alternatives in the same
// order (leftmost match, first alternative wins).

#include "tokenizer.hpp"

#include <glib.h>

namespace onboard::lm {

namespace {

/// Code points of a UTF-8 string with their byte offsets (plus one entry
/// for the end of the string).
struct Text {
    std::u32string cps;
    std::vector<std::size_t> offsets;

    explicit Text(std::string_view s)
    {
        std::size_t i = 0;
        while (i < s.size()) {
            offsets.push_back(i);
            const auto c = static_cast<unsigned char>(s[i]);
            if (c < 0x80) {
                cps.push_back(c);
                ++i;
                continue;
            }
            const gunichar u = g_utf8_get_char_validated(s.data() + i, static_cast<gssize>(s.size() - i));
            if (u == static_cast<gunichar>(-1) || u == static_cast<gunichar>(-2)) {
                cps.push_back(0xfffd);
                ++i;
                continue;
            }
            cps.push_back(u);
            i = static_cast<std::size_t>(g_utf8_next_char(s.data() + i) - s.data());
        }
        offsets.push_back(s.size());
    }
    std::size_t size() const { return cps.size(); }
};

bool is_space(char32_t c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v' ||
           (c >= 0x80 && g_unichar_isspace(c));
}
bool is_digit(char32_t c)
{
    return (c >= '0' && c <= '9') || (c >= 0x80 && g_unichar_isdigit(c));
}
bool is_word(char32_t c)  // Python's \w
{
    if (c < 0x80)
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    return g_unichar_isalnum(c);
}
bool is_joiner(char32_t c)
{
    return c == '-' || c == '\'' || c == U'´' || c == U'΄';
}

bool starts_with(const std::u32string& s, std::size_t i, std::u32string_view what)
{
    return s.size() >= i + what.size() && std::u32string_view(s).substr(i, what.size()) == what;
}

/// Length of the <unk> alternatives at i, 0 if none.
std::size_t match_unk(const std::u32string& s, std::size_t i, std::size_t end)
{
    // "---" followed by whitespace or the end
    if (i + 3 <= end && s[i] == '-' && s[i + 1] == '-' && s[i + 2] == '-' && (i + 3 == end || is_space(s[i + 3])))
        return 3;
    // password in an URL, ":secret@"
    if (s[i] == ':') {
        std::size_t j = i + 1;
        while (j < end && !is_space(s[j]) && s[j] != ':' && s[j] != '@')
            ++j;
        if (j > i + 1 && j < end && s[j] == '@')
            return j + 1 - i;
    }
    return 0;
}

std::size_t match_num(const std::u32string& s, std::size_t i, std::size_t end)
{
    std::size_t j = i;
    if (j < end && (s[j] == '-' || s[j] == '+'))
        ++j;
    if (j < end && is_digit(s[j])) {
        while (j < end && is_digit(s[j]))
            ++j;
        while (j + 1 < end && (s[j] == '.' || s[j] == ',') && is_digit(s[j + 1])) {
            j += 1;
            while (j < end && is_digit(s[j]))
                ++j;
        }
        return j - i;
    }
    if (i + 1 < end && (s[i] == '.' || s[i] == ',') && is_digit(s[i + 1])) {
        j = i + 1;
        while (j < end && is_digit(s[j]))
            ++j;
        return j - i;
    }
    return 0;
}

std::size_t match_word(const std::u32string& s, std::size_t i, std::size_t end, std::size_t begin, bool is_context)
{
    // [-]{0,2}[^\W\d]\w*(?:[-'´΄]\w+)*[trailing'´΄]?
    std::size_t dashes = 0;
    while (dashes < 2 && i + dashes < end && s[i + dashes] == '-')
        ++dashes;
    for (std::size_t k = dashes + 1; k-- > 0;) {
        std::size_t j = i + k;
        if (j < end && is_word(s[j]) && !is_digit(s[j])) {
            ++j;
            while (j < end && is_word(s[j]))
                ++j;
            while (j + 1 < end && is_joiner(s[j]) && is_word(s[j + 1])) {
                j += 1;
                while (j < end && is_word(s[j]))
                    ++j;
            }
            if (j < end && (s[j] == '\'' || s[j] == U'´' || s[j] == U'΄' || (is_context && s[j] == '-')))
                ++j;
            return j - i;
        }
    }
    // control words and begin of text markers pass through
    for (std::u32string_view cw : {U"<unk>", U"<s>", U"</s>", U"<num>"})
        if (i + cw.size() <= end && starts_with(s, i, cw))
            return cw.size();
    if (starts_with(s, i, U"<bot:")) {
        std::size_t j = i + 5;
        while (j < end && s[j] >= 'a' && s[j] <= 'z')
            ++j;
        if (j < end && s[j] == '>')
            return j + 1 - i;
    }
    // standalone operators: "|", in contexts also "-" and "--"
    if (i == begin || is_space(s[i - 1])) {
        auto standalone = [&](std::size_t n) { return i + n == end || is_space(s[i + n]); };
        if (s[i] == '|' && standalone(1))
            return 1;
        if (is_context && s[i] == '-') {
            if (i + 1 < end && s[i + 1] == '-' && standalone(2))
                return 2;
            if (standalone(1))
                return 1;
        }
    }
    return 0;
}

void tokenize_sentence(const Text& t, std::size_t begin, std::size_t end, bool is_context, std::vector<Token>& out,
                       std::string_view source)
{
    const std::u32string& s = t.cps;
    std::size_t i = begin;
    while (i < end) {
        std::size_t n = match_unk(s, i, end);
        const char* kind = "<unk>";
        if (!n) {
            n = match_num(s, i, end);
            kind = "<num>";
        }
        if (!n) {
            n = match_word(s, i, end, begin, is_context);
            kind = nullptr;
        }
        if (!n) {
            ++i;
            continue;
        }
        const std::size_t b = t.offsets[i], e = t.offsets[i + n];
        out.push_back({kind ? std::string(kind) : std::string(source.substr(b, e - b)), b, e});
        i += n;
    }
}

std::vector<std::pair<std::size_t, std::size_t>> sentence_ranges(const Text& t)
{
    // ".*?(?:[.;:!?](?:(?=\s)|\")|<s>)|.+$", then stripped
    const std::u32string& s = t.cps;
    std::vector<std::pair<std::size_t, std::size_t>> out;
    std::size_t pos = 0;
    const std::size_t n = s.size();
    while (pos < n) {
        std::size_t end = n;
        for (std::size_t i = pos; i < n; ++i) {
            const char32_t c = s[i];
            if (c == '.' || c == ';' || c == ':' || c == '!' || c == '?') {
                if (i + 1 < n && is_space(s[i + 1])) {
                    end = i + 1;
                    break;
                }
                if (i + 1 < n && s[i + 1] == '"') {
                    end = i + 2;
                    break;
                }
            }
            if (starts_with(s, i, U"<s>")) {
                end = i + 3;
                break;
            }
        }
        // strip whitespace and <s> marks
        std::size_t b = pos, e = end;
        auto strip = [&] {
            while (b < e && is_space(s[b]))
                ++b;
            while (e > b && is_space(s[e - 1]))
                --e;
        };
        strip();
        if (e - b >= 3 && starts_with(s, e - 3, U"<s>")) {
            e -= 3;
            strip();
        }
        if (e - b >= 3 && starts_with(s, b, U"<s>")) {
            b += 3;
            strip();
        }
        out.emplace_back(b, e);
        pos = end;
    }
    return out;
}

}  // namespace

std::vector<std::pair<std::size_t, std::size_t>> split_sentences(std::string_view text)
{
    const Text t(text);
    auto ranges = sentence_ranges(t);
    for (auto& [b, e] : ranges) {
        b = t.offsets[b];
        e = t.offsets[e];
    }
    return ranges;
}

std::vector<Token> tokenize_text(std::string_view text, bool is_context)
{
    const Text t(text);
    std::vector<Token> tokens;
    const auto sentences = sentence_ranges(t);
    for (std::size_t i = 0; i < sentences.size(); ++i) {
        const auto [b, e] = sentences[i];
        if (i > 0)
            tokens.push_back({"<s>", t.offsets[b], t.offsets[b]});  // sentence begin, empty span
        tokenize_sentence(t, b, e, is_context, tokens, text);
    }
    return tokens;
}

std::vector<Token> tokenize_context(std::string_view text)
{
    std::vector<Token> tokens = tokenize_text(text, true);
    const Text t(text);
    bool ends_in_word = t.size() == 0;  // empty: no prefix either
    if (!ends_in_word) {
        const char32_t last = t.cps.back();
        ends_in_word = is_word(last) || is_joiner(last);
        // recognized operator "|" or "|=" at the end
        const std::size_t n = t.size();
        if (!ends_in_word && last == '|')
            ends_in_word = n == 1 || is_space(t.cps[n - 2]);
        if (!ends_in_word && last == '=' && n >= 2 && t.cps[n - 2] == '|')
            ends_in_word = n == 2 || is_space(t.cps[n - 3]);
    }
    if (!ends_in_word)
        tokens.push_back({"", text.size(), text.size()});
    return tokens;
}

std::string last_context_fragment(std::string_view text)
{
    // only the last kilobyte matters, cut at a character boundary
    std::size_t start = text.size() > 1024 ? text.size() - 1024 : 0;
    while (start < text.size() && (static_cast<unsigned char>(text[start]) & 0xc0) == 0x80)
        ++start;
    const std::string_view tail = text.substr(start);
    const auto tokens = tokenize_context(tail);
    if (tokens.empty())
        return {};
    return std::string(tail.substr(tokens.back().begin));
}

std::vector<std::string> token_texts(const std::vector<Token>& tokens)
{
    std::vector<std::string> out;
    out.reserve(tokens.size());
    for (const Token& t : tokens)
        out.push_back(t.text);
    return out;
}

}  // namespace onboard::lm
