// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "drawing.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace onboard {

using std::numbers::pi;

void roundrect_arc(cairo_t* cr, const Rect& rect, double r)
{
    const double x0 = rect.x, y0 = rect.y;
    const double x1 = x0 + rect.w, y1 = y0 + rect.h;
    cairo_move_to(cr, x0 + r, y0);
    cairo_line_to(cr, x1 - r, y0);
    cairo_arc(cr, x1 - r, y0 + r, r, -pi / 2, 0);
    cairo_line_to(cr, x1, y1 - r);
    cairo_arc(cr, x1 - r, y1 - r, r, 0, pi / 2);
    cairo_line_to(cr, x0 + r, y1);
    cairo_arc(cr, x0 + r, y1 - r, r, pi / 2, pi);
    cairo_line_to(cr, x0, y0 + r);
    cairo_arc(cr, x0 + r, y0 + r, r, pi, pi * 1.5);
    cairo_close_path(cr);
}

void roundrect_curve(cairo_t* cr, const Rect& rect, double r_pct)
{
    // B-splines look less even than arcs, but still give approximate
    // circles at r_pct = 100.
    const double x0 = rect.x, y0 = rect.y, w = rect.w, h = rect.h;
    const double x1 = x0 + w, y1 = y0 + h;
    const double r = std::min(w, h) * std::min(r_pct / 100.0, 0.5);  // full range at 50%
    const double k = (r - 1) * r_pct / 200.0;                         // control points

    cairo_move_to(cr, x0 + r, y0);
    cairo_line_to(cr, x1 - r, y0);
    cairo_curve_to(cr, x1 - k, y0, x1, y0 + k, x1, y0 + r);
    cairo_line_to(cr, x1, y1 - r);
    cairo_curve_to(cr, x1, y1 - k, x1 - k, y1, x1 - r, y1);
    cairo_line_to(cr, x0 + r, y1);
    cairo_curve_to(cr, x0 + k, y1, x0, y1 - k, x0, y1 - r);
    cairo_line_to(cr, x0, y0 + r);
    cairo_curve_to(cr, x0, y0 + k, x0 + k, y0, x0 + r, y0);
    cairo_close_path(cr);
}

RoundedPath polygon_to_rounded_path(const std::vector<double>& coords, double r_pct, double chamfer_size)
{
    RoundedPath path;
    const double r = chamfer_size * 2.0 * std::min(r_pct / 100.0, 0.5);  // full range at 50%
    const size_t n = coords.size();
    if (n < 4)
        return path;

    for (size_t i = 0; i + 1 < n; i += 2) {
        size_t i1 = i + 2;
        if (i1 >= n)
            i1 -= n;
        size_t i2 = i + 4;
        if (i2 >= n)
            i2 -= n;
        const double x0 = coords[i], y0 = coords[i + 1];
        const double x1 = coords[i1], y1 = coords[i1 + 1];
        const double x2 = coords[i2], y2 = coords[i2 + 1];

        const double vax = x1 - x0, vay = y1 - y0;
        const double la = std::sqrt(vax * vax + vay * vay);
        const double uax = la != 0.0 ? vax / la : 0.0, uay = la != 0.0 ? vay / la : 0.0;

        const double vbx = x2 - x1, vby = y2 - y1;
        const double lb = std::sqrt(vbx * vbx + vby * vby);
        const double ubx = lb != 0.0 ? vbx / lb : 0.0, uby = lb != 0.0 ? vby / lb : 0.0;

        const double ra = std::min(r, la * 0.5);  // offset of curve begin and end
        const double rb = std::min(r, lb * 0.5);
        const double ka = (ra - 1) * r_pct / 200.0;  // offset of control points
        const double kb = (rb - 1) * r_pct / 200.0;

        if (i == 0)
            path.push_back({x0 + ra * uax, y0 + ra * uay});

        path.push_back({x1 - ra * uax, y1 - ra * uay});
        path.push_back({x1 + rb * ubx, y1 + rb * uby, x1 - ka * uax, y1 - ka * uay, x1 + kb * ubx, y1 + kb * uby});
    }
    return path;
}

void rounded_polygon_path_to_cairo_path(cairo_t* cr, const RoundedPath& path)
{
    if (path.empty())
        return;
    cairo_move_to(cr, path[0].x, path[0].y);
    for (size_t i = 1; i + 1 < path.size(); i += 2) {
        const auto& p = path[i];
        cairo_line_to(cr, p.x, p.y);
        const auto& c = path[i + 1];
        cairo_curve_to(cr, c.c0x, c.c0y, c.c1x, c.c1y, c.x, c.y);
    }
    cairo_close_path(cr);
}

void rounded_polygon(cairo_t* cr, const std::vector<double>& coords, double r_pct, double chamfer_size)
{
    rounded_polygon_path_to_cairo_path(cr, polygon_to_rounded_path(coords, r_pct, chamfer_size));
}

void rounded_path(cairo_t* cr, const KeyPath& path, double r_pct, double chamfer_size)
{
    for (const auto& polygon : path.polygons())
        rounded_polygon(cr, polygon, r_pct, chamfer_size);
}

std::array<double, 4> gradient_line(const Rect& rect, double alpha)
{
    // Rotated gradient start and end points; line end points follow the
    // largest extent of the rotated rectangle.
    const double a = rect.w / 2.0, b = rect.h / 2.0;
    const double coords[4][2] = {{-a, -b}, {a, -b}, {a, b}, {-a, b}};
    double vmin = 0, vmax = 0;
    for (int i = 0; i < 4; ++i) {
        const double v = coords[i][0] * std::cos(alpha) - coords[i][1] * std::sin(alpha);
        if (i == 0 || v < vmin)
            vmin = v;
        if (i == 0 || v > vmax)
            vmax = v;
    }
    const double r = (vmax - vmin) / 2.0;
    return {r * std::cos(alpha) + rect.x + a, r * std::sin(alpha) + rect.y + b, -r * std::cos(alpha) + rect.x + a,
            -r * std::sin(alpha) + rect.y + b};
}

void drop_shadow(cairo_t* cr, cairo_pattern_t* pattern, const Rect& bounds, double blur_radius, Point offset,
                 double alpha, int steps)
{
    const Point origin = bounds.center();
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, alpha);
    for (int i = 0; i < steps; ++i) {
        const double x = (i ? i : 0.5) / static_cast<double>(steps);
        const double k = std::sqrt(std::abs(std::log(1 - x))) * 0.7 * blur_radius;  // gaussian
        const double x_scale = (bounds.w + k) / bounds.w;
        const double y_scale = (bounds.h + k) / bounds.h;
        cairo_save(cr);
        cairo_translate(cr, origin.x, origin.y);
        cairo_scale(cr, x_scale, y_scale);
        cairo_translate(cr, -origin.x + offset.x, -origin.y + offset.y);
        cairo_mask(cr, pattern);
        cairo_restore(cr);
    }
}

}  // namespace onboard
