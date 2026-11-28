// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "geometry.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>

namespace onboard {

// ---------------------------------------------------------------------------
// Rect
// ---------------------------------------------------------------------------

Rect Rect::to_int() const
{
    return {std::trunc(x), std::trunc(y), std::trunc(w), std::trunc(h)};
}

Rect Rect::rounded() const
{
    return {std::round(x), std::round(y), std::round(w), std::round(h)};
}

Rect Rect::intersection(const Rect& r) const
{
    const double x0 = std::max(x, r.x);
    const double y0 = std::max(y, r.y);
    const double x1 = std::min(x + w, r.x + r.w);
    const double y1 = std::min(y + h, r.y + r.h);
    if (x0 > x1 || y0 > y1)
        return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

Rect Rect::united(const Rect& r) const
{
    const double x0 = std::min(x, r.x);
    const double y0 = std::min(y, r.y);
    const double x1 = std::max(x + w, r.x + r.w);
    const double y1 = std::max(y + h, r.y + r.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

Rect Rect::inscribe_with_aspect(const Rect& r, double x_align, double y_align) const
{
    if (is_empty() || r.is_empty())
        return {};
    const double src_aspect = w / h;
    const double dst_aspect = r.w / r.h;
    Rect result = r;
    if (dst_aspect > src_aspect) {
        result.w = r.h * src_aspect;
        result.x += x_align * (r.w - result.w);
    }
    else {
        result.h = r.w / src_aspect;
        result.y += y_align * (r.h - result.h);
    }
    return result;
}

Rect Rect::resize_to_aspect(const Rect& aspect_rect) const
{
    if (is_empty() || aspect_rect.is_empty())
        return {};
    const double src_aspect = aspect_rect.w / aspect_rect.h;
    const double dst_aspect = w / h;
    Rect result = *this;
    if (dst_aspect > src_aspect)
        result.w = h * src_aspect;
    else
        result.h = w / src_aspect;
    return result;
}

Rect Rect::resize_to_aspect_range(const Rect& aspect_rect, std::pair<double, double> range) const
{
    if (is_empty() || aspect_rect.is_empty())
        return {};
    Rect r = aspect_rect;
    if (r.h != 0.0) {
        const double a0 = r.w / r.h;
        const double a0_max = a0 * range.second;
        const double a1 = w / h;
        r = Rect{0, 0, std::min(a1, a0_max), 1.0};
    }
    return resize_to_aspect(r);
}

// ---------------------------------------------------------------------------
// KeyPath
// ---------------------------------------------------------------------------

namespace {

enum class TokenKind { Number, Command };
struct Token {
    TokenKind kind;
    double value = 0.0;
    char cmd = 0;
};

// Tokenizer for SVG path data following the SVG number grammar
// (signs, decimals, exponents; commas and whitespace as separators).
std::vector<Token> tokenize_svg_path(std::string_view s)
{
    std::vector<Token> tokens;
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        const char c = s[i];
        if (std::isspace(static_cast<unsigned char>(c)) || c == ',') {
            ++i;
            continue;
        }
        if (std::isalpha(static_cast<unsigned char>(c)) && c != 'e' && c != 'E') {
            tokens.push_back({TokenKind::Command, 0.0, c});
            ++i;
            continue;
        }
        // number
        const size_t start = i;
        if (s[i] == '+' || s[i] == '-')
            ++i;
        bool digits = false;
        bool dot = false;
        while (i < n) {
            if (std::isdigit(static_cast<unsigned char>(s[i]))) {
                digits = true;
                ++i;
            }
            else if (s[i] == '.' && !dot) {
                dot = true;
                ++i;
            }
            else
                break;
        }
        if (digits && i < n && (s[i] == 'e' || s[i] == 'E')) {
            size_t j = i + 1;
            if (j < n && (s[j] == '+' || s[j] == '-'))
                ++j;
            if (j < n && std::isdigit(static_cast<unsigned char>(s[j]))) {
                i = j;
                while (i < n && std::isdigit(static_cast<unsigned char>(s[i])))
                    ++i;
            }
        }
        if (!digits)
            throw std::invalid_argument("unexpected token '" + std::string(s.substr(start, i - start + 1)) +
                                        "' in svg path data");
        std::string_view num = s.substr(start, i - start);
        if (!num.empty() && num.front() == '+')
            num.remove_prefix(1);
        double value = 0.0;
        // from_chars is locale independent (strtod isn't, e.g. de_DE).
        std::from_chars(num.data(), num.data() + num.size(), value);
        tokens.push_back({TokenKind::Number, value, 0});
    }
    return tokens;
}

}  // namespace

KeyPath KeyPath::from_svg_path(std::string_view data)
{
    KeyPath path;
    path.append_svg_path(data);
    return path;
}

KeyPath KeyPath::from_rect(const Rect& rect)
{
    const double x0 = rect.x, y0 = rect.y, x1 = rect.right(), y1 = rect.bottom();
    KeyPath path;
    path.segments_ = {{Op::MoveTo, {x0, y0}}, {Op::LineTo, {x1, y0, x1, y1, x0, y1}}, {Op::ClosePath, {}}};
    path.bounds_ = rect;
    return path;
}

void KeyPath::append_svg_path(std::string_view data)
{
    char cmd = 0;
    std::vector<double> coords;
    for (const Token& t : tokenize_svg_path(data)) {
        if (t.kind == TokenKind::Number) {
            coords.push_back(t.value);
        }
        else {
            if (cmd)
                append_command(cmd, std::move(coords));
            cmd = t.cmd;
            coords.clear();
        }
    }
    if (cmd)
        append_command(cmd, std::move(coords));
}

void KeyPath::append_command(char cmd, std::vector<double> coords)
{
    bounds_.reset();

    // Convert lowercase move/line segments from relative to absolute.
    if ((cmd == 'm' || cmd == 'l') && coords.size() >= 2) {
        size_t start;
        double x, y;
        if (!segments_.empty()) {
            start = 0;
            x = last_abs_pos_.x;
            y = last_abs_pos_.y;
        }
        else {  // very first coordinate is already absolute
            start = 2;
            x = coords[0];
            y = coords[1];
        }
        for (size_t i = start; i + 1 < coords.size(); i += 2) {
            x += coords[i];
            y += coords[i + 1];
            coords[i] = x;
            coords[i + 1] = y;
        }
    }

    auto set_last = [this](const std::vector<double>& c) {
        if (c.size() >= 2)
            last_abs_pos_ = {c[c.size() - 2], c[c.size() - 1]};
    };

    switch (cmd) {
    case 'm':
    case 'M':
        if (coords.size() < 2)
            return;
        segments_.push_back({Op::MoveTo, {coords[0], coords[1]}});
        if (coords.size() > 2)
            segments_.push_back({Op::LineTo, std::vector<double>(coords.begin() + 2, coords.end())});
        set_last(coords);
        break;
    case 'l':
    case 'L':
        if (coords.size() < 2)
            return;
        set_last(coords);
        segments_.push_back({Op::LineTo, std::move(coords)});
        break;
    case 'h':
    case 'H':
    case 'v':
    case 'V':
        for (double c : coords) {
            Point p = last_abs_pos_;
            if (cmd == 'h')
                p.x += c;
            else if (cmd == 'H')
                p.x = c;
            else if (cmd == 'v')
                p.y += c;
            else
                p.y = c;
            segments_.push_back({Op::LineTo, {p.x, p.y}});
            last_abs_pos_ = p;
        }
        break;
    case 'z':
    case 'Z':
        segments_.push_back({Op::ClosePath, {}});
        break;
    default:
        // Arcs and splines aren't supported, same as Onboard.
        break;
    }
}

Rect KeyPath::bounds() const
{
    if (bounds_)
        return *bounds_;

    bool first = true;
    double xmin = 0, xmax = 0, ymin = 0, ymax = 0;
    for (const auto& seg : segments_) {
        for (size_t i = 0; i + 1 < seg.coords.size(); i += 2) {
            const double x = seg.coords[i], y = seg.coords[i + 1];
            if (first) {
                xmin = xmax = x;
                ymin = ymax = y;
                first = false;
            }
            xmin = std::min(xmin, x);
            xmax = std::max(xmax, x);
            ymin = std::min(ymin, y);
            ymax = std::max(ymax, y);
        }
    }
    bounds_ = first ? Rect{} : Rect{xmin, ymin, xmax - xmin, ymax - ymin};
    return *bounds_;
}

KeyPath KeyPath::inflate(double dx, double dy) const
{
    return fit_in_rect(bounds().inflate(dx, dy));
}

KeyPath KeyPath::fit_in_rect(const Rect& rect) const
{
    const Rect b = bounds();
    const double scalex = b.w != 0.0 ? rect.w / b.w : 1.0;
    const double scaley = b.h != 0.0 ? rect.h / b.h : 1.0;
    const Point org = b.center();
    const double dx = rect.x - (org.x + (b.x - org.x) * scalex);
    const double dy = rect.y - (org.y + (b.y - org.y) * scaley);

    KeyPath result = transformed([&](Point p) {
        return Point{dx + org.x + (p.x - org.x) * scalex, dy + org.y + (p.y - org.y) * scaley};
    });
    return result;
}

KeyPath KeyPath::linint(const KeyPath& other, double pos_x, double pos_y, double offset_x,
                        double offset_y) const
{
    KeyPath result = *this;
    result.bounds_.reset();
    for (size_t i = 0; i < result.segments_.size() && i < other.segments_.size(); ++i) {
        auto& coords = result.segments_[i].coords;
        const auto& coords1 = other.segments_[i].coords;
        for (size_t j = 0; j + 1 < coords.size() && j + 1 < coords1.size(); j += 2) {
            const double x = coords[j], y = coords[j + 1];
            coords[j] = x + pos_x * (coords1[j] - x) + offset_x;
            coords[j + 1] = y + pos_y * (coords1[j + 1] - y) + offset_y;
        }
    }
    return result;
}

std::vector<std::vector<double>> KeyPath::polygons() const
{
    std::vector<std::vector<double>> result;
    std::vector<double> polygon;
    for (const auto& seg : segments_) {
        switch (seg.op) {
        case Op::LineTo:
            polygon.insert(polygon.end(), seg.coords.begin(), seg.coords.end());
            break;
        case Op::MoveTo:
            polygon.assign(seg.coords.begin(), seg.coords.end());
            break;
        case Op::ClosePath:
            result.push_back(polygon);
            break;
        }
    }
    return result;
}

bool KeyPath::contains(Point p) const
{
    for (const auto& polygon : polygons())
        if (is_point_in_polygon(polygon, p.x, p.y))
            return true;
    return false;
}

bool KeyPath::is_point_in_polygon(const std::vector<double>& v, double x, double y)
{
    const size_t n = v.size();
    if (n < 2)
        return false;
    bool c = false;
    double x0 = v[n - 2];
    double y0 = v[n - 1];
    for (size_t i = 0; i + 1 < n; i += 2) {
        const double x1 = v[i];
        const double y1 = v[i + 1];
        if (((y1 <= y && y < y0) || (y0 <= y && y < y1)) && (x < (x0 - x1) * (y - y1) / (y0 - y1) + x1))
            c = !c;
        x0 = x1;
        y0 = y1;
    }
    return c;
}

// ---------------------------------------------------------------------------
// KeyGeometry
// ---------------------------------------------------------------------------

KeyGeometry KeyGeometry::from_paths(std::vector<KeyPath> paths)
{
    if (paths.empty())
        throw std::invalid_argument("KeyGeometry needs at least one path");

    KeyGeometry g;
    g.path0_ = std::move(paths[0]);
    if (paths.size() >= 2) {
        const auto& s0 = g.path0_.segments();
        const auto& s1 = paths[1].segments();
        if (s0.size() != s1.size())
            throw std::invalid_argument("paths to interpolate differ in number of segments (" +
                                        std::to_string(s0.size()) + " vs. " + std::to_string(s1.size()) + ")");
        for (size_t i = 0; i < s0.size(); ++i) {
            if (s0[i].op != s1[i].op || s0[i].coords.size() != s1[i].coords.size())
                throw std::invalid_argument("paths to interpolate have different operations at segment " +
                                            std::to_string(i));
        }
        g.path1_ = std::move(paths[1]);
    }
    return g;
}

KeyGeometry KeyGeometry::from_rect(const Rect& rect)
{
    KeyGeometry g;
    g.path0_ = KeyPath::from_rect(rect);
    return g;
}

KeyPath KeyGeometry::transformed_path(double offset_x, double offset_y, double size_x, double size_y) const
{
    if (path1_) {
        const double pos_x = (1.0 - size_x) * 2.0;
        const double pos_y = (1.0 - size_y) * 2.0;
        return path0_.linint(*path1_, pos_x, pos_y, offset_x, offset_y);
    }
    const Rect r0 = full_size_bounds();
    const Rect r1 = half_size_bounds();
    Rect rect = r1.inflate((size_x - 0.5) * (r0.w - r1.w), (size_y - 0.5) * (r0.h - r1.h));
    rect.x += offset_x;
    rect.y += offset_y;
    return path0_.fit_in_rect(rect);
}

Rect KeyGeometry::half_size_bounds() const
{
    if (path1_)
        return path1_->bounds();
    const Rect r = path0_.bounds();
    const double d = (r.h < r.w ? r.h : r.w) * 0.25;
    return r.deflate(d, d);
}

Point KeyGeometry::scale_log_to_size(Point v) const
{
    const Rect r0 = full_size_bounds();
    const Rect r1 = half_size_bounds();
    const double log_h = (r0.h - r1.h) * 2.0;
    const double log_w = (r0.w - r1.w) * 2.0;
    return {log_h != 0.0 ? v.x / log_h : 0.0, log_w != 0.0 ? v.y / log_w : 0.0};
}

// ---------------------------------------------------------------------------
// KeyContext
// ---------------------------------------------------------------------------

Rect KeyContext::log_to_canvas_rect(const Rect& r) const
{
    if (r.w <= 0 || r.h <= 0)
        return {};
    const double sw = canvas_rect.w / log_rect.w;
    const double sh = canvas_rect.h / log_rect.h;
    return {canvas_rect.x + (r.x - log_rect.x) * sw, canvas_rect.y + (r.y - log_rect.y) * sh, r.w * sw, r.h * sh};
}

Rect KeyContext::canvas_to_log_rect(const Rect& r) const
{
    return {canvas_to_log_x(r.x), canvas_to_log_y(r.y), scale_canvas_to_log_x(r.w), scale_canvas_to_log_y(r.h)};
}

}  // namespace onboard
