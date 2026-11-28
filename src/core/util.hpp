// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Small string and version helpers.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace onboard {

std::string_view trim(std::string_view s);
std::vector<std::string> split(std::string_view s, char sep);
std::optional<double> parse_double(std::string_view s);
std::optional<long long> parse_int(std::string_view s, int base = 10);
std::string to_lower(std::string_view s);

/// Decode the first UTF-8 code point of s. Returns 0 for empty/invalid input.
char32_t utf8_first_codepoint(std::string_view s, size_t* length = nullptr);
/// Number of code points in a UTF-8 string.
size_t utf8_length(std::string_view s);
std::string utf8_encode(char32_t cp);
std::vector<char32_t> utf8_decode(std::string_view s);
/// Unicode-aware uppercase compare used for secondary labels.
std::string utf8_upper(std::string_view s);

struct Version {
    int major = 0;
    int minor = 0;

    static Version from_string(std::string_view s);
    std::string to_string() const;
    auto operator<=>(const Version&) const = default;
};

/// Return freed heap memory to the system (glibc); call after dropping
/// large temporary structures such as a parsed layout tree.
void trim_memory();

}  // namespace onboard
