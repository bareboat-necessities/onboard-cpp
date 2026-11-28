// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "util.hpp"

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include <glib.h>

#include <algorithm>
#include <cctype>
#include <charconv>

namespace onboard {

std::string_view trim(std::string_view s)
{
    const auto is_space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
    while (!s.empty() && is_space(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && is_space(s.back()))
        s.remove_suffix(1);
    return s;
}

std::vector<std::string> split(std::string_view s, char sep)
{
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        const size_t pos = s.find(sep, start);
        out.emplace_back(s.substr(start, pos == std::string_view::npos ? std::string_view::npos : pos - start));
        if (pos == std::string_view::npos)
            break;
        start = pos + 1;
    }
    return out;
}

std::optional<double> parse_double(std::string_view s)
{
    s = trim(s);
    if (!s.empty() && s.front() == '+')
        s.remove_prefix(1);
    if (s.empty())
        return std::nullopt;
    // std::from_chars is locale independent, unlike strtod.
    double v = 0.0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc() || ptr == s.data())
        return std::nullopt;
    return v;
}

std::optional<long long> parse_int(std::string_view s, int base)
{
    s = trim(s);
    if (!s.empty() && s.front() == '+')
        s.remove_prefix(1);
    if (base == 16 && s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        s.remove_prefix(2);
    long long v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v, base);
    if (ec != std::errc() || ptr == s.data())
        return std::nullopt;
    return v;
}

std::string to_lower(std::string_view s)
{
    std::string r(s);
    std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return r;
}

char32_t utf8_first_codepoint(std::string_view s, size_t* length)
{
    if (s.empty()) {
        if (length)
            *length = 0;
        return 0;
    }
    const gchar* p = s.data();
    const gunichar c = g_utf8_get_char_validated(p, static_cast<gssize>(s.size()));
    if (c == static_cast<gunichar>(-1) || c == static_cast<gunichar>(-2)) {
        if (length)
            *length = 1;
        return 0;
    }
    if (length)
        *length = static_cast<size_t>(g_utf8_next_char(p) - p);
    return static_cast<char32_t>(c);
}

size_t utf8_length(std::string_view s)
{
    return static_cast<size_t>(g_utf8_strlen(s.data(), static_cast<gssize>(s.size())));
}

std::string utf8_encode(char32_t cp)
{
    char buf[8] = {};
    const int n = g_unichar_to_utf8(static_cast<gunichar>(cp), buf);
    return std::string(buf, static_cast<size_t>(n));
}

std::vector<char32_t> utf8_decode(std::string_view s)
{
    std::vector<char32_t> out;
    while (!s.empty()) {
        size_t len = 0;
        const char32_t c = utf8_first_codepoint(s, &len);
        if (len == 0)
            break;
        if (c)
            out.push_back(c);
        s.remove_prefix(len);
    }
    return out;
}

std::string utf8_upper(std::string_view s)
{
    gchar* up = g_utf8_strup(s.data(), static_cast<gssize>(s.size()));
    std::string r = up ? up : "";
    g_free(up);
    return r;
}

Version Version::from_string(std::string_view s)
{
    Version v;
    const auto parts = split(trim(s), '.');
    if (!parts.empty())
        v.major = static_cast<int>(parse_int(parts[0]).value_or(0));
    if (parts.size() > 1)
        v.minor = static_cast<int>(parse_int(parts[1]).value_or(0));
    return v;
}

std::string Version::to_string() const { return std::to_string(major) + "." + std::to_string(minor); }

void trim_memory()
{
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

}  // namespace onboard
