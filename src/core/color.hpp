// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// RGBA colors and the HLS helpers Onboard uses to derive shades.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string_view>

namespace onboard {

struct Rgba {
    double r = 0.0, g = 0.0, b = 0.0, a = 1.0;
    constexpr bool operator==(const Rgba&) const = default;
};

struct Hls {
    double h = 0.0, l = 0.0, s = 0.0;
};

/// Port of Python's colorsys.rgb_to_hls().
inline Hls rgb_to_hls(double r, double g, double b)
{
    const double maxc = std::max({r, g, b});
    const double minc = std::min({r, g, b});
    const double sumc = maxc + minc;
    const double rangec = maxc - minc;
    const double l = sumc / 2.0;
    if (minc == maxc)
        return {0.0, l, 0.0};
    const double s = l <= 0.5 ? rangec / sumc : rangec / (2.0 - sumc);
    const double rc = (maxc - r) / rangec;
    const double gc = (maxc - g) / rangec;
    const double bc = (maxc - b) / rangec;
    double h;
    if (r == maxc)
        h = bc - gc;
    else if (g == maxc)
        h = 2.0 + rc - bc;
    else
        h = 4.0 + gc - rc;
    h = h / 6.0;
    h -= std::floor(h);
    return {h, l, s};
}

namespace detail {
inline double hls_v(double m1, double m2, double hue)
{
    hue -= std::floor(hue);
    if (hue < 1.0 / 6.0)
        return m1 + (m2 - m1) * hue * 6.0;
    if (hue < 0.5)
        return m2;
    if (hue < 2.0 / 3.0)
        return m1 + (m2 - m1) * (2.0 / 3.0 - hue) * 6.0;
    return m1;
}
}  // namespace detail

/// Port of Python's colorsys.hls_to_rgb().
inline std::array<double, 3> hls_to_rgb(double h, double l, double s)
{
    if (s == 0.0)
        return {l, l, l};
    const double m2 = l <= 0.5 ? l * (1.0 + s) : l + s - (l * s);
    const double m1 = 2.0 * l - m2;
    return {detail::hls_v(m1, m2, h + 1.0 / 3.0), detail::hls_v(m1, m2, h), detail::hls_v(m1, m2, h - 1.0 / 3.0)};
}

/// Make the color brighter by amount [-1.0..1.0], keeping alpha.
inline Rgba brighten(double amount, const Rgba& c)
{
    Hls hls = rgb_to_hls(c.r, c.g, c.b);
    hls.l = std::clamp(hls.l + amount, 0.0, 1.0);
    const auto rgb = hls_to_rgb(hls.h, hls.l, hls.s);
    return {rgb[0], rgb[1], rgb[2], c.a};
}

/// Parse "#rrggbb" (or "#rrggbbaa"). Returns nullopt on malformed input.
inline std::optional<Rgba> parse_hex_color(std::string_view s)
{
    if (s.size() < 7 || s[0] != '#')
        return std::nullopt;
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    auto byte = [&](size_t i) -> int {
        const int hi = hex(s[i]), lo = hex(s[i + 1]);
        return (hi < 0 || lo < 0) ? -1 : hi * 16 + lo;
    };
    const int r = byte(1), g = byte(3), b = byte(5);
    if (r < 0 || g < 0 || b < 0)
        return std::nullopt;
    Rgba c{r / 255.0, g / 255.0, b / 255.0, 1.0};
    if (s.size() >= 9) {
        const int a = byte(7);
        if (a >= 0)
            c.a = a / 255.0;
    }
    return c;
}

}  // namespace onboard
