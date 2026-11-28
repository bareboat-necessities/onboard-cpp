// Copyright © 2016-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Character palette data, port of Onboard's UnicodeData/emoji_data.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace onboard {

namespace unicode_data {

struct SymbolSubcategory {
    int level;              // 0 starts a category, 1 continues it
    const char* label;      // header label (shown for categories)
    const char* sequences;  // newline separated character sequences
};

extern const SymbolSubcategory EMOJI[];
extern const std::size_t EMOJI_COUNT;
extern const SymbolSubcategory SYMBOLS[];
extern const std::size_t SYMBOLS_COUNT;

}  // namespace unicode_data

/// A palette's contents: categories made of subcategories of sequences.
class SymbolData {
public:
    struct Subcategory {
        int level;
        std::string_view label;
        std::vector<std::string_view> sequences;
    };

    /// "emoji" or "symbols"; empty data for anything else.
    explicit SymbolData(std::string_view content_type);

    const std::vector<Subcategory>& subcategories() const { return subcategories_; }
    std::vector<std::string_view> category_labels() const;

private:
    std::vector<Subcategory> subcategories_;
};

/// File name of the emojione image for an emoji sequence, e.g. "1f600.svg".
std::string emoji_filename_from_sequence(std::string_view utf8);

}  // namespace onboard
