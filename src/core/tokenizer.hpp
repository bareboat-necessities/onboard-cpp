// Copyright © 2012-2014 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Word tokenizer of the word prediction, port of tokenize_text(),
// tokenize_context() and split_sentences() of Onboard's pypredict.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace onboard::lm {

struct Token {
    std::string text;       // the word, or <s>, <num>, <unk>
    std::size_t begin = 0;  // UTF-8 byte offsets into the input
    std::size_t end = 0;
};

/// Sentence spans (byte offsets), whitespace stripped.
std::vector<std::pair<std::size_t, std::size_t>> split_sentences(std::string_view text);

/// Split text into word tokens, ready for learning. Sentence begins are
/// marked with <s>, numbers become <num>, confusing tokens <unk>.
std::vector<Token> tokenize_text(std::string_view text, bool is_context = false);

/// Tokens of the text before the caret for predictions: the last token is
/// the word being typed, "" if a new word is about to start.
std::vector<Token> tokenize_context(std::string_view text);

/// The partially typed word at the end of text ("" if none).
std::string last_context_fragment(std::string_view text);

std::vector<std::string> token_texts(const std::vector<Token>& tokens);

}  // namespace onboard::lm
