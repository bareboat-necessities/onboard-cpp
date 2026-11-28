// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A fixed US (pc105) keymap, for tests and tools that run without a display.

#pragma once

#include "core/keymap.hpp"

#include <map>
#include <string>

namespace onboard {

class UsKeymap final : public Keymap {
public:
    UsKeymap()
    {
        const char* rows[] = {"`1234567890-=", "qwertyuiop[]", "asdfghjkl;'", "zxcvbnm,./"};
        const char* shifted[] = {"~!@#$%^&*()_+", "QWERTYUIOP{}", "ASDFGHJKL:\"", "ZXCVBNM<>?"};
        const int first[] = {49, 24, 38, 52};
        for (int r = 0; r < 4; ++r) {
            for (int i = 0; rows[r][i]; ++i) {
                const int kc = (r == 0 && i == 0) ? 49 : (r == 0 ? 9 + i : first[r] + i);
                normal_[kc] = rows[r][i];
                shift_[kc] = shifted[r][i];
            }
        }
        normal_[51] = '\\';
        shift_[51] = '|';
        normal_[94] = '<';
        shift_[94] = '>';
        normal_[65] = ' ';
        shift_[65] = ' ';
    }

    std::string label_from_keycode(int keycode, uint32_t mod_mask) const override
    {
        const auto& table = (mod_mask & 1u) ? shift_ : normal_;
        const auto it = table.find(keycode);
        if (it == table.end())
            return {};
        char c = it->second;
        if ((mod_mask & 2u) && c >= 'a' && c <= 'z' && !(mod_mask & 1u))
            c = static_cast<char>(c - 32);
        return std::string(1, c);
    }

    uint32_t keysym_from_keycode(int keycode, uint32_t mod_mask) const override
    {
        const std::string l = label_from_keycode(keycode, mod_mask);
        return l.empty() ? 0u : static_cast<uint32_t>(static_cast<unsigned char>(l[0]));
    }

    SystemKeyboardLayout system_layout() const override { return {"us", "", "pc105"}; }

private:
    std::map<int, char> normal_;
    std::map<int, char> shift_;
};

}  // namespace onboard
