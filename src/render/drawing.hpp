// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Cairo drawing helpers, port of the drawing functions in Onboard/utils.py.

#pragma once

#include "core/color.hpp"
#include "core/geometry.hpp"

#include <cairo.h>

#include <array>
#include <memory>
#include <vector>

namespace onboard {

/// One vertex of a rounded polygon path. The first entry of a path is a plain
/// move-to point; after that line-to points and curve-to segments alternate.
struct RoundedPathPoint {
    double x = 0, y = 0;      // end point
    double c0x = 0, c0y = 0;  // control points (curve segments only)
    double c1x = 0, c1y = 0;
};
using RoundedPath = std::vector<RoundedPathPoint>;

void roundrect_arc(cairo_t* cr, const Rect& rect, double r = 15.0);
void roundrect_curve(cairo_t* cr, const Rect& rect, double r_pct = 100.0);
RoundedPath polygon_to_rounded_path(const std::vector<double>& coords, double r_pct, double chamfer_size);
void rounded_polygon_path_to_cairo_path(cairo_t* cr, const RoundedPath& path);
void rounded_polygon(cairo_t* cr, const std::vector<double>& coords, double r_pct, double chamfer_size);
void rounded_path(cairo_t* cr, const KeyPath& path, double r_pct, double chamfer_size);
std::array<double, 4> gradient_line(const Rect& rect, double alpha);
void drop_shadow(cairo_t* cr, cairo_pattern_t* pattern, const Rect& bounds, double blur_radius, Point offset,
                 double alpha, int steps);

inline void set_source(cairo_t* cr, const Rgba& c) { cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a); }
inline void rectangle(cairo_t* cr, const Rect& r) { cairo_rectangle(cr, r.x, r.y, r.w, r.h); }

// RAII helpers for cairo objects
struct CairoDeleter {
    void operator()(cairo_t* p) const { cairo_destroy(p); }
    void operator()(cairo_surface_t* p) const { cairo_surface_destroy(p); }
    void operator()(cairo_pattern_t* p) const { cairo_pattern_destroy(p); }
};
using CairoPtr = std::unique_ptr<cairo_t, CairoDeleter>;
using SurfacePtr = std::unique_ptr<cairo_surface_t, CairoDeleter>;
using PatternPtr = std::unique_ptr<cairo_pattern_t, CairoDeleter>;

/// Wrap a cairo surface in a type-erased shared_ptr for the key caches.
inline std::shared_ptr<void> share_surface(cairo_surface_t* s)
{
    return std::shared_ptr<void>(s, [](void* p) { cairo_surface_destroy(static_cast<cairo_surface_t*>(p)); });
}
inline cairo_surface_t* surface_of(const std::shared_ptr<void>& p) { return static_cast<cairo_surface_t*>(p.get()); }

}  // namespace onboard
