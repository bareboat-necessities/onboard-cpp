// Copyright © 2016-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "unicode_data.hpp"

#include <cstdio>

namespace onboard {

SymbolData::SymbolData(std::string_view content_type)
{
    const unicode_data::SymbolSubcategory* table = nullptr;
    std::size_t n = 0;
    if (content_type == "emoji") {
        table = unicode_data::EMOJI;
        n = unicode_data::EMOJI_COUNT;
    }
    else if (content_type == "symbols") {
        table = unicode_data::SYMBOLS;
        n = unicode_data::SYMBOLS_COUNT;
    }
    for (std::size_t i = 0; i < n; ++i) {
        Subcategory sc{table[i].level, table[i].label, {}};
        std::string_view rest = table[i].sequences;
        while (!rest.empty()) {
            const std::size_t nl = rest.find('\n');
            sc.sequences.push_back(rest.substr(0, nl));
            if (nl == std::string_view::npos)
                break;
            rest.remove_prefix(nl + 1);
        }
        subcategories_.push_back(std::move(sc));
    }
}

std::vector<std::string_view> SymbolData::category_labels() const
{
    std::vector<std::string_view> labels;
    for (const auto& sc : subcategories_)
        if (sc.level == 0)
            labels.push_back(sc.label);
    return labels;
}

std::string emoji_filename_from_sequence(std::string_view s)
{
    std::string fn;
    for (std::size_t i = 0; i < s.size();) {
        // decode one UTF-8 code point
        const auto c = static_cast<unsigned char>(s[i]);
        char32_t cp = c;
        std::size_t len = 1;
        if (c >= 0xF0) {
            cp = c & 0x07;
            len = 4;
        }
        else if (c >= 0xE0) {
            cp = c & 0x0F;
            len = 3;
        }
        else if (c >= 0xC0) {
            cp = c & 0x1F;
            len = 2;
        }
        for (std::size_t k = 1; k < len && i + k < s.size(); ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        i += len;
        if (cp == 0x200D || cp == 0xFE0F)  // joiners and variation selectors aren't in file names
            continue;
        char buf[16];
        std::snprintf(buf, sizeof buf, "%s%04x", fn.empty() ? "" : "-", static_cast<unsigned>(cp));
        fn += buf;
    }
    return fn + ".svg";
}

}  // namespace onboard
