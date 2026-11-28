// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
//
// This file is part of onboard-cpp, a C++ port of Onboard.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Geometry primitives: Point, Rect, KeyPath, KeyGeometry and KeyContext.
// Port of Onboard/utils.py (Rect), Onboard/KeyCommon.py (KeyPath,
// KeyGeometry) and Onboard/Layout.py (KeyContext).

#pragma once

#include <array>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace onboard {

struct Point {
    double x = 0.0;
    double y = 0.0;

    constexpr Point operator+(Point o) const { return {x + o.x, y + o.y}; }
    constexpr Point operator-(Point o) const { return {x - o.x, y - o.y}; }
    constexpr bool operator==(const Point&) const = default;
};

/// Axis-aligned rectangle. Left/top are inclusive, right/bottom exclusive.
struct Rect {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;

    static constexpr Rect from_extents(double x0, double y0, double x1, double y1)
    {
        return {x0, y0, x1 - x0, y1 - y0};
    }

    constexpr bool is_empty() const { return w <= 0.0 || h <= 0.0; }
    constexpr double left() const { return x; }
    constexpr double top() const { return y; }
    constexpr double right() const { return x + w; }
    constexpr double bottom() const { return y + h; }
    constexpr Point position() const { return {x, y}; }
    constexpr Point size() const { return {w, h}; }
    constexpr Point center() const { return {x + w / 2.0, y + h / 2.0}; }

    /// Position along an axis, 0 = x, 1 = y.
    constexpr double pos(int axis) const { return axis == 0 ? x : y; }
    /// Extent along an axis, 0 = w, 1 = h.
    constexpr double extent(int axis) const { return axis == 0 ? w : h; }
    constexpr void set_pos(int axis, double v) { (axis == 0 ? x : y) = v; }
    constexpr void set_extent(int axis, double v) { (axis == 0 ? w : h) = v; }

    constexpr bool contains(Point p) const
    {
        return x <= p.x && x + w > p.x && y <= p.y && y + h > p.y;
    }

    constexpr Rect offset(double dx, double dy) const { return {x + dx, y + dy, w, h}; }
    constexpr Rect inflate(double dx, double dy) const
    {
        return {x - dx, y - dy, w + 2 * dx, h + 2 * dy};
    }
    constexpr Rect inflate(double d) const { return inflate(d, d); }
    constexpr Rect inflate(Point d) const { return inflate(d.x, d.y); }
    constexpr Rect deflate(double dx, double dy) const
    {
        return {x + dx, y + dy, w - 2 * dx, h - 2 * dy};
    }
    constexpr Rect deflate(double d) const { return deflate(d, d); }
    constexpr Rect deflate(Point d) const { return deflate(d.x, d.y); }
    constexpr Rect scale(double kx, double ky) const { return {x * kx, y * ky, w * kx, h * ky}; }

    /// Truncate all components towards zero, like Python's int().
    Rect to_int() const;
    Rect rounded() const;

    constexpr bool intersects(const Rect& r) const
    {
        return !(x >= r.x + r.w || x + w <= r.x || y >= r.y + r.h || y + h <= r.y);
    }
    Rect intersection(const Rect& r) const;
    Rect united(const Rect& r) const;

    Rect inscribe_with_aspect(const Rect& r, double x_align = 0.5, double y_align = 0.5) const;
    Rect resize_to_aspect(const Rect& aspect_rect) const;
    Rect resize_to_aspect_range(const Rect& aspect_rect, std::pair<double, double> range) const;
    constexpr Rect align_rect(const Rect& r, double x_align = 0.5, double y_align = 0.5) const
    {
        return {x + (w - r.w) * x_align, y + (h - r.h) * y_align, r.w, r.h};
    }

    constexpr bool operator==(const Rect&) const = default;
};

/// Cairo-friendly description of polygonal key shapes.
/// Handles straight line loops only (no arcs or splines), like Onboard.
class KeyPath {
public:
    enum class Op { MoveTo, LineTo, ClosePath };
    struct Segment {
        Op op;
        std::vector<double> coords;  // flat list of absolute x, y pairs
        bool operator==(const Segment&) const = default;
    };

    /// Parse SVG path data. Throws std::invalid_argument on bad tokens.
    static KeyPath from_svg_path(std::string_view data);
    static KeyPath from_rect(const Rect& rect);

    void append_svg_path(std::string_view data);
    void append_command(char cmd, std::vector<double> coords);

    const std::vector<Segment>& segments() const { return segments_; }
    Rect bounds() const;

    /// Scale and translate the path so that rect becomes its bounding box.
    KeyPath fit_in_rect(const Rect& rect) const;
    KeyPath inflate(double dx, double dy) const;

    /// Linear interpolation between *this (pos 0) and other (pos 1).
    KeyPath linint(const KeyPath& other, double pos_x = 1.0, double pos_y = 1.0,
                   double offset_x = 0.0, double offset_y = 0.0) const;

    /// Apply a point transformation to all coordinates.
    template <typename F>
    KeyPath transformed(F&& f) const
    {
        KeyPath result = *this;
        result.bounds_.reset();
        for (auto& seg : result.segments_) {
            for (size_t i = 0; i + 1 < seg.coords.size(); i += 2) {
                Point p = f(Point{seg.coords[i], seg.coords[i + 1]});
                seg.coords[i] = p.x;
                seg.coords[i + 1] = p.y;
            }
        }
        return result;
    }

    /// All closed polygons as flat coordinate lists.
    std::vector<std::vector<double>> polygons() const;
    bool contains(Point p) const;
    static bool is_point_in_polygon(const std::vector<double>& vertices, double x, double y);

    bool operator==(const KeyPath& o) const { return segments_ == o.segments_; }

private:
    std::vector<Segment> segments_;
    Point last_abs_pos_;
    mutable std::optional<Rect> bounds_;
};

/// Full description of a key's shape. Generates path variants for a given
/// key size by interpolating between the 100% path and the optional 50% path.
class KeyGeometry {
public:
    /// Throws std::invalid_argument if the paths can't be interpolated.
    static KeyGeometry from_paths(std::vector<KeyPath> paths);
    static KeyGeometry from_rect(const Rect& rect);

    KeyPath transformed_path(double offset_x = 0.0, double offset_y = 0.0,
                             double size_x = 1.0, double size_y = 1.0) const;
    const KeyPath& full_size_path() const { return path0_; }
    Rect full_size_bounds() const { return path0_.bounds(); }
    Rect half_size_bounds() const;
    /// Scale logical distances to key-size units (note: x/y swapped as in Onboard).
    Point scale_log_to_size(Point v) const;

private:
    KeyPath path0_;
    std::optional<KeyPath> path1_;
};

/// Transforms logical layout coordinates to canvas coordinates and back.
struct KeyContext {
    Rect initial_log_rect{0, 0, 1, 1};  // never changed after loading
    Rect log_rect{0, 0, 1, 1};          // includes border
    Rect canvas_rect{0, 0, 1, 1};       // drawing units

    double log_to_canvas_x(double x) const
    {
        return canvas_rect.x + (x - log_rect.x) * canvas_rect.w / log_rect.w;
    }
    double log_to_canvas_y(double y) const
    {
        return canvas_rect.y + (y - log_rect.y) * canvas_rect.h / log_rect.h;
    }
    Point log_to_canvas(Point p) const { return {log_to_canvas_x(p.x), log_to_canvas_y(p.y)}; }
    Rect log_to_canvas_rect(const Rect& r) const;

    double scale_log_to_canvas_x(double x) const { return x * canvas_rect.w / log_rect.w; }
    double scale_log_to_canvas_y(double y) const { return y * canvas_rect.h / log_rect.h; }
    Point scale_log_to_canvas(Point p) const
    {
        return {scale_log_to_canvas_x(p.x), scale_log_to_canvas_y(p.y)};
    }

    double canvas_to_log_x(double x) const
    {
        return (x - canvas_rect.x) * log_rect.w / canvas_rect.w + log_rect.x;
    }
    double canvas_to_log_y(double y) const
    {
        return (y - canvas_rect.y) * log_rect.h / canvas_rect.h + log_rect.y;
    }
    Point canvas_to_log(Point p) const { return {canvas_to_log_x(p.x), canvas_to_log_y(p.y)}; }
    Rect canvas_to_log_rect(const Rect& r) const;
    double scale_canvas_to_log_x(double x) const { return x * log_rect.w / canvas_rect.w; }
    double scale_canvas_to_log_y(double y) const { return y * log_rect.h / canvas_rect.h; }

    KeyPath log_to_canvas_path(const KeyPath& path) const
    {
        return path.transformed([this](Point p) { return log_to_canvas(p); });
    }
};

}  // namespace onboard
