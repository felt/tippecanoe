#pragma once

#ifdef DEBUG
#include <iostream>
// Example debug print for backtrace - only works on IOS
#include <execinfo.h>
#include <stdio.h>
//
// void* callstack[128];
// int i, frames = backtrace(callstack, 128);
// char** strs = backtrace_symbols(callstack, frames);
// for (i = 0; i < frames; ++i) {
//     printf("%s\n", strs[i]);
// }
// free(strs);
#endif

#include <algorithm>
#include <cstdint>
#include <functional>
#include <tuple>
#include <vector>

#include <mapbox/geometry/wagyu/active_bound_list.hpp>
#include <mapbox/geometry/wagyu/config.hpp>
#include <mapbox/geometry/wagyu/edge.hpp>
#include <mapbox/geometry/wagyu/ring.hpp>
#include <mapbox/geometry/wagyu/util.hpp>

namespace mapbox {
namespace geometry {
namespace wagyu {

template <typename T>
void set_hole_state(bound<T>& bnd, active_bound_list<T> const& active_bounds, ring_manager<T>& rings) {
    auto bnd_itr = std::find(active_bounds.rbegin(), active_bounds.rend(), &bnd);
    ++bnd_itr;
    bound_ptr<T> bndTmp = nullptr;
    // Find first non line ring to the left of current bound.
    while (bnd_itr != active_bounds.rend()) {
        if (*bnd_itr == nullptr) {
            ++bnd_itr;
            continue;
        }
        if ((*bnd_itr)->ring) {
            if (!bndTmp) {
                bndTmp = (*bnd_itr);
            } else if (bndTmp->ring == (*bnd_itr)->ring) {
                bndTmp = nullptr;
            }
        }
        ++bnd_itr;
    }
    if (!bndTmp) {
        bnd.ring->parent = nullptr;
        rings.children.push_back(bnd.ring);
    } else {
        bnd.ring->parent = bndTmp->ring;
        bndTmp->ring->children.push_back(bnd.ring);
    }
}

template <typename T>
void update_current_hp_itr(T scanline_y, ring_manager<T>& rings) {
    while (rings.current_hp_itr->y > scanline_y) {
        ++rings.current_hp_itr;
    }
}

template <typename T>
struct hot_pixel_sorter {
    inline bool operator()(mapbox::geometry::point<T> const& pt1, mapbox::geometry::point<T> const& pt2) {
        if (pt1.y == pt2.y) {
            return pt1.x < pt2.x;
        } else {
            return pt1.y > pt2.y;
        }
    }
};

// Round to the nearest integer, and a value exactly halfway between two integers
// down (round_towards_min) or up (round_towards_max). The two-argument versions
// also report whether the value was halfway. The x range of the hot pixels that
// an edge passes through within a row is found by rounding the x range that the
// edge covers within the row outward this way. At an end that is halfway, the
// edge only touches the corner of the pixel there, without passing through it.
template <typename T>
T round_towards_min(double val, bool& corner_touch) {
    // 0.5 rounds to 0
    // 0.0 rounds to 0
    // -0.5 rounds to -1
    double half = std::floor(val) + 0.5;
    if (values_are_equal(val, half)) {
        T const rounded = static_cast<T>(std::floor(val));
        corner_touch = rounded != static_cast<T>(std::ceil(val));
        return rounded;
    } else {
        corner_touch = false;
        return static_cast<T>(std::llround(val));
    }
}

template <typename T>
T round_towards_max(double val, bool& corner_touch) {
    // 0.5 rounds to 1
    // 0.0 rounds to 0
    // -0.5 rounds to 0
    double half = std::floor(val) + 0.5;
    if (values_are_equal(val, half)) {
        T const rounded = static_cast<T>(std::ceil(val));
        corner_touch = rounded != static_cast<T>(std::floor(val));
        return rounded;
    } else {
        corner_touch = false;
        return static_cast<T>(std::llround(val));
    }
}

template <typename T>
T round_towards_min(double val) {
    bool corner_touch;
    return round_towards_min<T>(val, corner_touch);
}

template <typename T>
T round_towards_max(double val) {
    bool corner_touch;
    return round_towards_max<T>(val, corner_touch);
}

template <typename T>
struct edge_x_range {
    T min;
    T max;
    // Whether the edge only touches the corner of the pixel at min or max
    bool min_corner_touch;
    bool max_corner_touch;
};

// The range of columns of hot pixels that an edge passes through within a row,
// treating each pixel as closed, [x - 0.5, x + 0.5] by [y - 0.5, y + 0.5].
template <typename T>
inline edge_x_range<T> get_edge_x_range(edge<T> const& edge, const T current_y) {
    edge_x_range<T> range{ edge.bot.x, edge.bot.x, false, false };
    if (is_horizontal(edge)) {
        range.min = std::min(edge.bot.x, edge.top.x);
        range.max = std::max(edge.bot.x, edge.top.x);
        return range;
    }
    // The x where the edge crosses the top (y - 0.5) and the bottom (y + 0.5)
    // of the row. edge.top has the smaller y and edge.bot the larger.
    double const row_y = static_cast<double>(current_y - edge.bot.y);
    double const x_at_row_top = static_cast<double>(edge.bot.x) + edge.dx * (row_y - 0.5);
    double const x_at_row_bot = static_cast<double>(edge.bot.x) + edge.dx * (row_y + 0.5);
    if (edge.dx > 0.0) {
        range.min = current_y == edge.top.y ? edge.top.x : round_towards_min<T>(x_at_row_top, range.min_corner_touch);
    } else {
        range.min = current_y == edge.bot.y ? edge.bot.x : round_towards_min<T>(x_at_row_bot, range.min_corner_touch);
    }
    if (edge.dx < 0.0) {
        range.max = current_y == edge.top.y ? edge.top.x : round_towards_max<T>(x_at_row_top, range.max_corner_touch);
    } else {
        range.max = current_y == edge.bot.y ? edge.bot.x : round_towards_max<T>(x_at_row_bot, range.max_corner_touch);
    }
    return range;
}

// The range of columns of hot pixels that an edge passes through within a row,
// treating each pixel as half-open, [x - 0.5, x + 0.5) by [y - 0.5, y + 0.5),
// which is consistent with the rounding of intersection points. Unlike the
// closed pixels used by get_edge_x_range, a point on the boundary between two
// pixels belongs to only one of them, so an edge passing diagonally through a
// corner is not snapped to both of the pixels on either side of the corner.
// When several geometries are snapped to a common set of hot pixels, snapping
// to both made edges from different geometries zigzag through the same pixels
// in different orders and cross each other.
template <typename T>
inline void get_edge_half_open_x_range(edge<T> const& edge, const T current_y, T& x_min, T& x_max) {
    if (is_horizontal(edge)) {
        x_min = std::min(edge.bot.x, edge.top.x);
        x_max = std::max(edge.bot.x, edge.top.x);
        return;
    }

    // edge.top has the smaller y and edge.bot the larger
    double y_lo = static_cast<double>(current_y) - 0.5;
    double y_hi = static_cast<double>(current_y) + 0.5;
    bool hi_included = false;
    if (y_lo < static_cast<double>(edge.top.y)) {
        y_lo = static_cast<double>(edge.top.y);
    }
    if (y_hi >= static_cast<double>(edge.bot.y)) {
        y_hi = static_cast<double>(edge.bot.y);
        hi_included = true;
    }

    double x_lo = static_cast<double>(edge.bot.x) + edge.dx * (y_lo - static_cast<double>(edge.bot.y));
    double x_hi = static_cast<double>(edge.bot.x) + edge.dx * (y_hi - static_cast<double>(edge.bot.y));

    if (x_lo <= x_hi) {
        x_min = static_cast<T>(std::floor(x_lo + 0.5));
        if (hi_included) {
            x_max = static_cast<T>(std::floor(x_hi + 0.5));
        } else {
            x_max = static_cast<T>(std::ceil(x_hi + 0.5)) - 1;
        }
    } else {
        x_max = static_cast<T>(std::floor(x_lo + 0.5));
        if (hi_included) {
            x_min = static_cast<T>(std::floor(x_hi + 0.5));
        } else {
            x_min = static_cast<T>(std::floor(x_hi - 0.5)) + 1;
        }
    }
}

// Whether an edge passes exactly through pixel corners, i.e. points whose
// coordinates are both halfway between two integers. These are the points
// halfway between consecutive integer points on the edge, when dx and dy
// divided by their greatest common divisor are both odd, i.e. when dx and dy
// have the same number of trailing zero bits.
template <typename T>
bool edge_touches_pixel_corners(edge<T> const& e) {
    auto const dx = static_cast<std::uint64_t>(static_cast<std::int64_t>(e.top.x) - static_cast<std::int64_t>(e.bot.x));
    auto const dy = static_cast<std::uint64_t>(static_cast<std::int64_t>(e.top.y) - static_cast<std::int64_t>(e.bot.y));
    if (dx == 0 || dy == 0) {
        return false;
    }
    return (dx & (~dx + 1)) == (dy & (~dy + 1));
}

// Whether all coordinates of an edge are within LOW_RANGE, so that the integer
// arithmetic below can't overflow.
template <typename T>
bool edge_within_low_range(edge<T> const& e) {
    auto const within = [](T v) {
        return static_cast<std::int64_t>(v) >= -LOW_RANGE && static_cast<std::int64_t>(v) <= LOW_RANGE;
    };
    return within(e.bot.x) && within(e.bot.y) && within(e.top.x) && within(e.top.y);
}

// Whether an edge that passes through pixel corners touches a corner of any of
// the given hot pixels, which are sorted with hot_pixel_sorter. The edge's
// coordinates must be within LOW_RANGE.
template <typename T>
bool edge_touches_corner_of_any(edge<T> const& e, hot_pixel_vector<T> const& pixels) {
    T const y_min = std::min(e.bot.y, e.top.y);
    T const y_max = std::max(e.bot.y, e.top.y);
    auto first = std::partition_point(pixels.begin(), pixels.end(),
                                      [&](mapbox::geometry::point<T> const& p) { return p.y > y_max; });
    auto last =
        std::partition_point(first, pixels.end(), [&](mapbox::geometry::point<T> const& p) { return p.y >= y_min; });
    if (first == last) {
        return false;
    }
    // In units of half a pixel, the edge passes through the corners at
    // 2 * bot + m * step for odd m with 0 < m < 2 * corners.
    std::int64_t const bot_x = 2 * static_cast<std::int64_t>(e.bot.x);
    std::int64_t const bot_y = 2 * static_cast<std::int64_t>(e.bot.y);
    std::int64_t const top_y = 2 * static_cast<std::int64_t>(e.top.y);
    std::int64_t const dx = static_cast<std::int64_t>(e.top.x) - static_cast<std::int64_t>(e.bot.x);
    std::int64_t const dy = static_cast<std::int64_t>(e.top.y) - static_cast<std::int64_t>(e.bot.y);
    std::int64_t const corners = greatest_common_divisor(dx, dy);
    std::int64_t const step_x = dx / corners;
    std::int64_t const step_y = dy / corners;
    // Of the four pixels around a corner, the edge passes through the two that
    // lie along its direction, and only touches the other two.
    std::int64_t const sx = dx > 0 ? 1 : -1;
    std::int64_t const sy = dy > 0 ? 1 : -1;
    if (std::distance(first, last) <= 2 * corners) {
        // Check the hot pixels in the rows of the edge
        return std::any_of(first, last, [&](mapbox::geometry::point<T> const& p) {
            for (std::int64_t const side : { 1, -1 }) {
                std::int64_t const corner_x = 2 * static_cast<std::int64_t>(p.x) - side * sx;
                std::int64_t const corner_y = 2 * static_cast<std::int64_t>(p.y) + side * sy;
                // Strictly between the edge's end points, and on the edge
                if (corner_y > std::min(bot_y, top_y) && corner_y < std::max(bot_y, top_y) &&
                    (corner_y - bot_y) % step_y == 0 && corner_x - bot_x == (corner_y - bot_y) / step_y * step_x) {
                    return true;
                }
            }
            return false;
        });
    }
    // Check the two pixels at each of the edge's corners
    for (std::int64_t m = 1; m < 2 * corners; m += 2) {
        std::int64_t const corner_x = bot_x + m * step_x;
        std::int64_t const corner_y = bot_y + m * step_y;
        for (std::int64_t const side : { 1, -1 }) {
            mapbox::geometry::point<T> const pixel(static_cast<T>((corner_x + side * sx) / 2),
                                                   static_cast<T>((corner_y - side * sy) / 2));
            if (std::binary_search(first, last, pixel, hot_pixel_sorter<T>())) {
                return true;
            }
        }
    }
    return false;
}

template <typename T>
struct corner_edge {
    edge<T> const* e;
    // The line through the edge is a * y - b * x == c, with (a, b) its direction
    // divided by their greatest common divisor and pointing towards positive x.
    std::int64_t a;
    std::int64_t b;
    std::int64_t c;
    T y_min;
    T y_max;
    bool snapped;
};

// mapbox/wagyu#113 doesn't snap an edge to the hot pixels whose corners it only
// touches, unless the edge intersects another edge or the hot pixel is the
// rounded location of an intersection. However, an edge that is snapped to one
// such hot pixel is moved onto the line through the centers of the others, and
// two edges that overlap on the same line no longer overlap if only one of them
// is snapped. Either can produce spikes, self-intersections and rings that
// can't be nested. So an edge must be snapped either to all of the hot pixels
// whose corners it touches or to none of them: add the edges that touch a
// corner of an intersection's hot pixel to edges_snapped_at_corners, together
// with the edges that overlap any of these on the same line.
template <typename T>
void add_edges_snapped_at_corners(local_minimum_list<T> const& minima_list, ring_manager<T>& manager) {
    // Without intersections, no edge is snapped to a hot pixel whose corner it
    // only touches
    if (manager.intersection_hot_pixels.empty()) {
        return;
    }
    std::sort(manager.intersection_hot_pixels.begin(), manager.intersection_hot_pixels.end(), hot_pixel_sorter<T>());
    std::sort(manager.edges_snapped_at_corners.begin(), manager.edges_snapped_at_corners.end(),
              std::less<edge<T> const*>());

    std::vector<corner_edge<T>> edges;
    bool any_snapped = false;
    // With any coordinate beyond LOW_RANGE, the integer arithmetic could
    // overflow, so all edges are snapped to all hot pixels whose corners they
    // touch, which is what happened before mapbox/wagyu#113.
    bool snap_all = false;
    for (auto const& lm : minima_list) {
        for (auto const* bnd : { &lm.left_bound, &lm.right_bound }) {
            for (auto const& e : bnd->edges) {
                if (!edge_touches_pixel_corners(e)) {
                    continue;
                }
                snap_all = snap_all || !edge_within_low_range(e);
                if (snap_all) {
                    edges.push_back({ &e, 0, 0, 0, std::min(e.bot.y, e.top.y), std::max(e.bot.y, e.top.y), true });
                    any_snapped = true;
                    continue;
                }
                bool const snapped =
                    std::binary_search(manager.edges_snapped_at_corners.begin(), manager.edges_snapped_at_corners.end(),
                                       &e, std::less<edge<T> const*>()) ||
                    edge_touches_corner_of_any(e, manager.intersection_hot_pixels);
                any_snapped = any_snapped || snapped;
                std::int64_t const dx = static_cast<std::int64_t>(e.top.x) - static_cast<std::int64_t>(e.bot.x);
                std::int64_t const dy = static_cast<std::int64_t>(e.top.y) - static_cast<std::int64_t>(e.bot.y);
                std::int64_t const divisor = greatest_common_divisor(dx, dy);
                std::int64_t const a = (dx > 0 ? dx : -dx) / divisor;
                std::int64_t const b = (dx > 0 ? dy : -dy) / divisor;
                std::int64_t const c = a * static_cast<std::int64_t>(e.bot.y) - b * static_cast<std::int64_t>(e.bot.x);
                edges.push_back({ &e, a, b, c, std::min(e.bot.y, e.top.y), std::max(e.bot.y, e.top.y), snapped });
            }
        }
    }
    if (!any_snapped) {
        return;
    }
    if (snap_all) {
        for (auto& ce : edges) {
            ce.snapped = true;
        }
    }

    // Edges that overlap on the same line have overlapping y ranges, since
    // none of them is horizontal
    std::sort(edges.begin(), edges.end(), [](corner_edge<T> const& e1, corner_edge<T> const& e2) {
        return std::tie(e1.a, e1.b, e1.c, e1.y_min) < std::tie(e2.a, e2.b, e2.c, e2.y_min);
    });
    auto const intersected = static_cast<std::ptrdiff_t>(manager.edges_snapped_at_corners.size());
    for (auto first = edges.begin(); first != edges.end();) {
        // Find a group of edges on the same line that overlap each other
        auto last = std::next(first);
        T y_max = first->y_max;
        bool snapped = first->snapped;
        while (last != edges.end() && last->a == first->a && last->b == first->b && last->c == first->c &&
               last->y_min < y_max) {
            y_max = std::max(y_max, last->y_max);
            snapped = snapped || last->snapped;
            ++last;
        }
        for (auto itr = first; itr != last; ++itr) {
            if (snapped && !std::binary_search(manager.edges_snapped_at_corners.begin(),
                                               manager.edges_snapped_at_corners.begin() + intersected, itr->e,
                                               std::less<edge<T> const*>())) {
                manager.edges_snapped_at_corners.push_back(itr->e);
            }
        }
        first = last;
    }
    std::sort(manager.edges_snapped_at_corners.begin(), manager.edges_snapped_at_corners.end(),
              std::less<edge<T> const*>());
}

// Whether an edge must still be snapped to a hot pixel whose corner it only
// touches: when the edge is one of edges_snapped_at_corners, or when the hot
// pixel is the rounded location of an intersection.
template <typename T>
bool snap_to_corner_touch(ring_manager<T>& rings, edge<T> const& e, mapbox::geometry::point<T> const& pt) {
    if (!rings.corner_edges_found) {
        // Set by build_hot_pixels
        assert(rings.minima_list);
        add_edges_snapped_at_corners(*rings.minima_list, rings);
        rings.corner_edges_found = true;
    }
    return std::binary_search(rings.edges_snapped_at_corners.begin(), rings.edges_snapped_at_corners.end(), &e,
                              std::less<edge<T> const*>()) ||
           std::binary_search(rings.intersection_hot_pixels.begin(), rings.intersection_hot_pixels.end(), pt,
                              hot_pixel_sorter<T>());
}

template <typename T>
void hot_pixel_set_left_to_right(T y,
                                 T start_x,
                                 T end_x,
                                 bound<T>& bnd,
                                 ring_manager<T>& rings,
                                 hot_pixel_itr<T>& itr,
                                 hot_pixel_itr<T>& end,
                                 bool add_end_point) {
    // An edge that only touches the corner of a hot pixel is not snapped to it,
    // unless the edge intersects some other edge or the hot pixel is the rounded
    // location of an intersection, where snapping is needed to keep the result
    // consistent. Otherwise two parallel diagonal edges one unit apart would
    // each be snapped to the other's vertices, and a valid polygon one unit
    // wide would collapse to nothing. Only the pixels at either end of the
    // outward rounded range can be ones whose corners the edge only touches.
    edge_x_range<T> const range = get_edge_x_range(*(bnd.current_edge), y);
    bool const skip_min = !rings.snap_all_corners && range.min_corner_touch;
    bool const skip_max = !rings.snap_all_corners && range.max_corner_touch;
    T x_min = range.min;
    T x_max = range.max;
    if (rings.snap_all_corners) {
        get_edge_half_open_x_range(*(bnd.current_edge), y, x_min, x_max);
    }
    x_min = std::max(x_min, start_x);
    x_max = std::min(x_max, end_x);
    for (; itr != end; ++itr) {
        if (itr->x < x_min) {
            continue;
        }
        if (itr->x > x_max) {
            break;
        }
        if (!add_end_point && itr->x == end_x) {
            continue;
        }
        if (((skip_min && itr->x == range.min) || (skip_max && itr->x == range.max)) &&
            !snap_to_corner_touch(rings, *(bnd.current_edge), *itr)) {
            continue;
        }
        point_ptr<T> op = bnd.ring->points;
        bool to_front = (bnd.side == edge_left);
        if (to_front && (*itr == *op)) {
            continue;
        } else if (!to_front && (*itr == *op->prev)) {
            continue;
        }
        point_ptr<T> new_point = create_new_point(bnd.ring, *itr, op, rings);
        if (to_front) {
            bnd.ring->points = new_point;
        }
    }
}

template <typename T>
void hot_pixel_set_right_to_left(T y,
                                 T start_x,
                                 T end_x,
                                 bound<T>& bnd,
                                 ring_manager<T>& rings,
                                 hot_pixel_rev_itr<T>& itr,
                                 hot_pixel_rev_itr<T>& end,
                                 bool add_end_point) {
    // An edge that only touches the corner of a hot pixel is not snapped to it,
    // unless the edge intersects some other edge or the hot pixel is the rounded
    // location of an intersection, where snapping is needed to keep the result
    // consistent. Otherwise two parallel diagonal edges one unit apart would
    // each be snapped to the other's vertices, and a valid polygon one unit
    // wide would collapse to nothing. Only the pixels at either end of the
    // outward rounded range can be ones whose corners the edge only touches.
    edge_x_range<T> const range = get_edge_x_range(*(bnd.current_edge), y);
    bool const skip_min = !rings.snap_all_corners && range.min_corner_touch;
    bool const skip_max = !rings.snap_all_corners && range.max_corner_touch;
    T x_min = range.min;
    T x_max = range.max;
    if (rings.snap_all_corners) {
        get_edge_half_open_x_range(*(bnd.current_edge), y, x_min, x_max);
    }
    x_min = std::max(x_min, end_x);
    x_max = std::min(x_max, start_x);
    for (; itr != end; ++itr) {
        if (itr->x > x_max) {
            continue;
        }
        if (itr->x < x_min) {
            break;
        }
        if (!add_end_point && itr->x == end_x) {
            continue;
        }
        if (((skip_min && itr->x == range.min) || (skip_max && itr->x == range.max)) &&
            !snap_to_corner_touch(rings, *(bnd.current_edge), *itr)) {
            continue;
        }
        point_ptr<T> op = bnd.ring->points;
        bool to_front = (bnd.side == edge_left);
        if (to_front && (*itr == *op)) {
            continue;
        } else if (!to_front && (*itr == *op->prev)) {
            continue;
        }
        point_ptr<T> new_point = create_new_point(bnd.ring, *itr, op, rings);
        if (to_front) {
            bnd.ring->points = new_point;
        }
    }
}

template <typename T>
void sort_hot_pixels(ring_manager<T>& rings) {
    std::sort(rings.hot_pixels.begin(), rings.hot_pixels.end(), hot_pixel_sorter<T>());
    auto last = std::unique(rings.hot_pixels.begin(), rings.hot_pixels.end());
    rings.hot_pixels.erase(last, rings.hot_pixels.end());
}

template <typename T>
void insert_hot_pixels_in_path(bound<T>& bnd,
                               mapbox::geometry::point<T> const& end_pt,
                               ring_manager<T>& rings,
                               bool add_end_point) {
    if (end_pt == bnd.last_point) {
        return;
    }

    T start_y = bnd.last_point.y;
    T start_x = bnd.last_point.x;
    T end_y = end_pt.y;
    T end_x = end_pt.x;

    auto itr = rings.current_hp_itr;
    while (itr->y <= start_y && itr != rings.hot_pixels.begin()) {
        --itr;
    }
    if (start_x > end_x) {
        for (; itr != rings.hot_pixels.end();) {
            if (itr->y > start_y) {
                ++itr;
                continue;
            }
            if (itr->y < end_y) {
                break;
            }
            T y = itr->y;
            auto last_itr = hot_pixel_rev_itr<T>(itr);
            while (itr != rings.hot_pixels.end() && itr->y == y) {
                ++itr;
            }
            auto first_itr = hot_pixel_rev_itr<T>(itr);
            bool add_end_point_itr = (y != end_pt.y || add_end_point);
            hot_pixel_set_right_to_left(y, start_x, end_x, bnd, rings, first_itr, last_itr, add_end_point_itr);
        }
    } else {
        for (; itr != rings.hot_pixels.end();) {
            if (itr->y > start_y) {
                ++itr;
                continue;
            }
            if (itr->y < end_y) {
                break;
            }
            T y = itr->y;
            auto first_itr = itr;
            while (itr != rings.hot_pixels.end() && itr->y == y) {
                ++itr;
            }
            auto last_itr = itr;
            bool add_end_point_itr = (y != end_pt.y || add_end_point);
            hot_pixel_set_left_to_right(y, start_x, end_x, bnd, rings, first_itr, last_itr, add_end_point_itr);
        }
    }
    bnd.last_point = end_pt;
}

template <typename T>
void add_to_hot_pixels(mapbox::geometry::point<T> const& pt, ring_manager<T>& rings) {
    rings.hot_pixels.push_back(pt);
}

template <typename T>
void add_intersection_to_hot_pixels(mapbox::geometry::point<T> const& pt,
                                    edge<T> const& e1,
                                    edge<T> const& e2,
                                    ring_manager<T>& rings) {
    rings.hot_pixels.push_back(pt);
    rings.intersection_hot_pixels.push_back(pt);
    rings.edges_snapped_at_corners.push_back(&e1);
    rings.edges_snapped_at_corners.push_back(&e2);
}

template <typename T>
void add_first_point(bound<T>& bnd,
                     active_bound_list<T>& active_bounds,
                     mapbox::geometry::point<T> const& pt,
                     ring_manager<T>& rings) {

    ring_ptr<T> r = create_new_ring(rings);
    bnd.ring = r;
    r->points = create_new_point(r, pt, rings);
    set_hole_state(bnd, active_bounds, rings);
    bnd.last_point = pt;
}

template <typename T>
void add_point_to_ring(bound<T>& bnd, mapbox::geometry::point<T> const& pt, ring_manager<T>& rings) {
    assert(bnd.ring);
    // Handle hot pixels
    insert_hot_pixels_in_path(bnd, pt, rings, false);

    // bnd.ring->points is the 'Left-most' point & bnd.ring->points->prev is the
    // 'Right-most'
    point_ptr<T> op = bnd.ring->points;
    bool to_front = (bnd.side == edge_left);
    if (to_front && (pt == *op)) {
        return;
    } else if (!to_front && (pt == *op->prev)) {
        return;
    }
    point_ptr<T> new_point = create_new_point(bnd.ring, pt, bnd.ring->points, rings);
    if (to_front) {
        bnd.ring->points = new_point;
    }
}

template <typename T>
void add_point(bound<T>& bnd,
               active_bound_list<T>& active_bounds,
               mapbox::geometry::point<T> const& pt,
               ring_manager<T>& rings) {
    if (bnd.ring == nullptr) {
        add_first_point(bnd, active_bounds, pt, rings);
    } else {
        add_point_to_ring(bnd, pt, rings);
    }
}

template <typename T>
void add_local_minimum_point(bound<T>& b1,
                             bound<T>& b2,
                             active_bound_list<T>& active_bounds,
                             mapbox::geometry::point<T> const& pt,
                             ring_manager<T>& rings) {
    if (is_horizontal(*b2.current_edge) || (b1.current_edge->dx > b2.current_edge->dx)) {
        add_point(b1, active_bounds, pt, rings);
        b2.last_point = pt;
        b2.ring = b1.ring;
        b1.side = edge_left;
        b2.side = edge_right;
    } else {
        add_point(b2, active_bounds, pt, rings);
        b1.last_point = pt;
        b1.ring = b2.ring;
        b1.side = edge_right;
        b2.side = edge_left;
    }
}

template <typename T>
inline double get_dx(point<T> const& pt1, point<T> const& pt2) {
    if (pt1.y == pt2.y) {
        return std::numeric_limits<double>::infinity();
    } else {
        return static_cast<double>(pt2.x - pt1.x) / static_cast<double>(pt2.y - pt1.y);
    }
}

template <typename T>
bool first_is_bottom_point(const_point_ptr<T> btmPt1, const_point_ptr<T> btmPt2) {
    point_ptr<T> p = btmPt1->prev;
    while ((*p == *btmPt1) && (p != btmPt1)) {
        p = p->prev;
    }
    double dx1p = std::fabs(get_dx(*btmPt1, *p));

    p = btmPt1->next;
    while ((*p == *btmPt1) && (p != btmPt1)) {
        p = p->next;
    }
    double dx1n = std::fabs(get_dx(*btmPt1, *p));

    p = btmPt2->prev;
    while ((*p == *btmPt2) && (p != btmPt2)) {
        p = p->prev;
    }
    double dx2p = std::fabs(get_dx(*btmPt2, *p));

    p = btmPt2->next;
    while ((*p == *btmPt2) && (p != btmPt2)) {
        p = p->next;
    }
    double dx2n = std::fabs(get_dx(*btmPt2, *p));

    if (values_are_equal(std::max(dx1p, dx1n), std::max(dx2p, dx2n)) &&
        values_are_equal(std::min(dx1p, dx1n), std::min(dx2p, dx2n))) {
        std::size_t s = 0;
        mapbox::geometry::box<T> bbox({ 0, 0 }, { 0, 0 });
        return area_from_point(btmPt1, s, bbox) > 0.0; // if otherwise identical use orientation
    } else {
        return (greater_than_or_equal(dx1p, dx2p) && greater_than_or_equal(dx1p, dx2n)) ||
               (greater_than_or_equal(dx1n, dx2p) && greater_than_or_equal(dx1n, dx2n));
    }
}

template <typename T>
point_ptr<T> get_bottom_point(point_ptr<T> pp) {
    point_ptr<T> dups = nullptr;
    point_ptr<T> p = pp->next;
    while (p != pp) {
        if (p->y > pp->y) {
            pp = p;
            dups = nullptr;
        } else if (p->y == pp->y && p->x <= pp->x) {
            if (p->x < pp->x) {
                dups = nullptr;
                pp = p;
            } else {
                if (p->next != pp && p->prev != pp) {
                    dups = p;
                }
            }
        }
        p = p->next;
    }
    if (dups) {
        // there appears to be at least 2 vertices at bottom_point so ...
        while (dups != p) {
            if (!first_is_bottom_point(p, dups)) {
                pp = dups;
            }
            dups = dups->next;
            while (*dups != *pp) {
                dups = dups->next;
            }
        }
    }
    return pp;
}

template <typename T>
ring_ptr<T> get_lower_most_ring(ring_ptr<T> ring1, ring_ptr<T> ring2) {
    // work out which polygon fragment has the correct hole state ...
    if (!ring1->bottom_point) {
        ring1->bottom_point = get_bottom_point(ring1->points);
    }
    if (!ring2->bottom_point) {
        ring2->bottom_point = get_bottom_point(ring2->points);
    }
    point_ptr<T> pt1 = ring1->bottom_point;
    point_ptr<T> pt2 = ring2->bottom_point;
    if (pt1->y > pt2->y) {
        return ring1;
    } else if (pt1->y < pt2->y) {
        return ring2;
    } else if (pt1->x < pt2->x) {
        return ring1;
    } else if (pt1->x > pt2->x) {
        return ring2;
    } else if (pt1->next == pt1) {
        return ring2;
    } else if (pt2->next == pt2) {
        return ring1;
    } else if (first_is_bottom_point(pt1, pt2)) {
        return ring1;
    } else {
        return ring2;
    }
}

template <typename T>
bool ring1_child_below_ring2(ring_ptr<T> ring1, ring_ptr<T> ring2) {
    do {
        ring1 = ring1->parent;
        if (ring1 == ring2) {
            return true;
        }
    } while (ring1);
    return false;
}

template <typename T>
void update_points_ring(ring_ptr<T> ring) {
    point_ptr<T> op = ring->points;
    do {
        op->ring = ring;
        op = op->prev;
    } while (op != ring->points);
}

template <typename T>
void append_ring(bound<T>& b1, bound<T>& b2, active_bound_list<T>& active_bounds, ring_manager<T>& manager) {
    // get the start and ends of both output polygons ...
    ring_ptr<T> outRec1 = b1.ring;
    ring_ptr<T> outRec2 = b2.ring;

    ring_ptr<T> keep_ring;
    bound_ptr<T> keep_bound;
    ring_ptr<T> remove_ring;
    bound_ptr<T> remove_bound;
    if (ring1_child_below_ring2(outRec1, outRec2)) {
        keep_ring = outRec2;
        keep_bound = &b2;
        remove_ring = outRec1;
        remove_bound = &b1;
    } else if (ring1_child_below_ring2(outRec2, outRec1)) {
        keep_ring = outRec1;
        keep_bound = &b1;
        remove_ring = outRec2;
        remove_bound = &b2;
    } else if (outRec1 == get_lower_most_ring(outRec1, outRec2)) {
        keep_ring = outRec1;
        keep_bound = &b1;
        remove_ring = outRec2;
        remove_bound = &b2;
    } else {
        keep_ring = outRec2;
        keep_bound = &b2;
        remove_ring = outRec1;
        remove_bound = &b1;
    }

    // get the start and ends of both output polygons and
    // join b2 poly onto b1 poly and delete pointers to b2 ...

    point_ptr<T> p1_lft = keep_ring->points;
    point_ptr<T> p1_rt = p1_lft->prev;
    point_ptr<T> p2_lft = remove_ring->points;
    point_ptr<T> p2_rt = p2_lft->prev;

    // join b2 poly onto b1 poly and delete pointers to b2 ...
    if (keep_bound->side == edge_left) {
        if (remove_bound->side == edge_left) {
            // z y x a b c
            reverse_ring(p2_lft);
            p2_lft->next = p1_lft;
            p1_lft->prev = p2_lft;
            p1_rt->next = p2_rt;
            p2_rt->prev = p1_rt;
            keep_ring->points = p2_rt;
        } else {
            // x y z a b c
            p2_rt->next = p1_lft;
            p1_lft->prev = p2_rt;
            p2_lft->prev = p1_rt;
            p1_rt->next = p2_lft;
            keep_ring->points = p2_lft;
        }
    } else {
        if (remove_bound->side == edge_right) {
            // a b c z y x
            reverse_ring(p2_lft);
            p1_rt->next = p2_rt;
            p2_rt->prev = p1_rt;
            p2_lft->next = p1_lft;
            p1_lft->prev = p2_lft;
        } else {
            // a b c x y z
            p1_rt->next = p2_lft;
            p2_lft->prev = p1_rt;
            p1_lft->prev = p2_rt;
            p2_rt->next = p1_lft;
        }
    }

    keep_ring->bottom_point = nullptr;
    bool keep_is_hole = ring_is_hole(keep_ring);
    bool remove_is_hole = ring_is_hole(remove_ring);

    remove_ring->points = nullptr;
    remove_ring->bottom_point = nullptr;
    if (keep_is_hole != remove_is_hole) {
        ring1_replaces_ring2(keep_ring->parent, remove_ring, manager);
    } else {
        ring1_replaces_ring2(keep_ring, remove_ring, manager);
    }

    update_points_ring(keep_ring);

    // nb: safe because we only get here via AddLocalMaxPoly
    keep_bound->ring = nullptr;
    remove_bound->ring = nullptr;

    for (auto& b : active_bounds) {
        if (b == nullptr) {
            continue;
        }
        if (b->ring == remove_ring) {
            b->ring = keep_ring;
            b->side = keep_bound->side;
            break; // Not sure why there is a break here but was transfered logic from angus
        }
    }
}

template <typename T>
void add_local_maximum_point(bound<T>& b1,
                             bound<T>& b2,
                             mapbox::geometry::point<T> const& pt,
                             ring_manager<T>& rings,
                             active_bound_list<T>& active_bounds) {
    insert_hot_pixels_in_path(b2, pt, rings, false);
    add_point(b1, active_bounds, pt, rings);
    if (b1.ring == b2.ring) {
        b1.ring = nullptr;
        b2.ring = nullptr;
        // I am not certain that order is important here?
    } else if (b1.ring->ring_index < b2.ring->ring_index) {
        append_ring(b1, b2, active_bounds, rings);
    } else {
        append_ring(b2, b1, active_bounds, rings);
    }
}

enum point_in_polygon_result : std::int8_t {
    point_on_polygon = -1,
    point_inside_polygon = 0,
    point_outside_polygon = 1
};

template <typename T>
point_in_polygon_result point_in_polygon(point<T> const& pt, point_ptr<T> op) {
    // returns 0 if false, +1 if true, -1 if pt ON polygon boundary
    point_in_polygon_result result = point_outside_polygon;
    point_ptr<T> startOp = op;
    do {
        if (op->next->y == pt.y) {
            if ((op->next->x == pt.x) || (op->y == pt.y && ((op->next->x > pt.x) == (op->x < pt.x)))) {
                return point_on_polygon;
            }
        }
        if ((op->y < pt.y) != (op->next->y < pt.y)) {
            if (op->x >= pt.x) {
                if (op->next->x > pt.x) {
                    // Switch between point outside polygon and point inside
                    // polygon
                    if (result == point_outside_polygon) {
                        result = point_inside_polygon;
                    } else {
                        result = point_outside_polygon;
                    }
                } else {
                    double d = static_cast<double>(op->x - pt.x) * static_cast<double>(op->next->y - pt.y) -
                               static_cast<double>(op->next->x - pt.x) * static_cast<double>(op->y - pt.y);
                    if (value_is_zero(d)) {
                        return point_on_polygon;
                    }
                    if ((d > 0) == (op->next->y > op->y)) {
                        // Switch between point outside polygon and point inside
                        // polygon
                        if (result == point_outside_polygon) {
                            result = point_inside_polygon;
                        } else {
                            result = point_outside_polygon;
                        }
                    }
                }
            } else {
                if (op->next->x > pt.x) {
                    double d = static_cast<double>(op->x - pt.x) * static_cast<double>(op->next->y - pt.y) -
                               static_cast<double>(op->next->x - pt.x) * static_cast<double>(op->y - pt.y);
                    if (value_is_zero(d)) {
                        return point_on_polygon;
                    }
                    if ((d > 0) == (op->next->y > op->y)) {
                        // Switch between point outside polygon and point inside
                        // polygon
                        if (result == point_outside_polygon) {
                            result = point_inside_polygon;
                        } else {
                            result = point_outside_polygon;
                        }
                    }
                }
            }
        }
        op = op->next;
    } while (startOp != op);
    return result;
}

template <typename T>
point_in_polygon_result point_in_polygon(mapbox::geometry::point<double> const& pt, point_ptr<T> op) {
    // returns 0 if false, +1 if true, -1 if pt ON polygon boundary
    point_in_polygon_result result = point_outside_polygon;
    point_ptr<T> startOp = op;
    do {
        double op_x = static_cast<double>(op->x);
        double op_y = static_cast<double>(op->y);
        double op_next_x = static_cast<double>(op->next->x);
        double op_next_y = static_cast<double>(op->next->y);
        if (values_are_equal(op_next_y, pt.y)) {
            if (values_are_equal(op_next_x, pt.x) ||
                (values_are_equal(op_y, pt.y) && ((op_next_x > pt.x) == (op_x < pt.x)))) {
                return point_on_polygon;
            }
        }
        if ((op_y < pt.y) != (op_next_y < pt.y)) {
            if (greater_than_or_equal(op_x, pt.x)) {
                if (op_next_x > pt.x) {
                    // Switch between point outside polygon and point inside
                    // polygon
                    if (result == point_outside_polygon) {
                        result = point_inside_polygon;
                    } else {
                        result = point_outside_polygon;
                    }
                } else {
                    double d = (op_x - pt.x) * (op_next_y - pt.y) - (op_next_x - pt.x) * (op_y - pt.y);
                    if (value_is_zero(d)) {
                        return point_on_polygon;
                    }
                    if ((d > 0.0) == (op_next_y > op_y)) {
                        // Switch between point outside polygon and point inside
                        // polygon
                        if (result == point_outside_polygon) {
                            result = point_inside_polygon;
                        } else {
                            result = point_outside_polygon;
                        }
                    }
                }
            } else {
                if (op_next_x > pt.x) {
                    double d = (op_x - pt.x) * (op_next_y - pt.y) - (op_next_x - pt.x) * (op_y - pt.y);
                    if (value_is_zero(d)) {
                        return point_on_polygon;
                    }
                    if ((d > 0.0) == (op_next_y > op_y)) {
                        // Switch between point outside polygon and point inside
                        // polygon
                        if (result == point_outside_polygon) {
                            result = point_inside_polygon;
                        } else {
                            result = point_outside_polygon;
                        }
                    }
                }
            }
        }
        op = op->next;
    } while (startOp != op);
    return result;
}

template <typename T>
bool is_convex(point_ptr<T> edge) {
    point_ptr<T> prev = edge->prev;
    point_ptr<T> next = edge->next;
    T v1x = edge->x - prev->x;
    T v1y = edge->y - prev->y;
    T v2x = next->x - edge->x;
    T v2y = next->y - edge->y;
    T cross = v1x * v2y - v2x * v1y;
    if (cross < 0 && edge->ring->area() > 0) {
        return true;
    } else if (cross > 0 && edge->ring->area() < 0) {
        return true;
    } else {
        return false;
    }
}

template <typename T>
mapbox::geometry::point<double> centroid_of_points(point_ptr<T> edge) {
    point_ptr<T> prev = edge->prev;
    point_ptr<T> next = edge->next;
    return { static_cast<double>(prev->x + edge->x + next->x) / 3.0,
             static_cast<double>(prev->y + edge->y + next->y) / 3.0 };
}

template <typename T>
point_in_polygon_result inside_or_outside_special(point_ptr<T> first_pt, point_ptr<T> other_poly) {

    // We are going to loop through all the points
    // of the original triangle. The goal is to find a convex edge
    // that with its next and previous forms a triangle with its centroid
    // that is within the first ring. Then we will check the other polygon
    // to see if it is within this polygon.
    point_ptr<T> itr = first_pt;
    do {
        if (is_convex(itr)) {
            auto pt = centroid_of_points(itr);
            if (point_inside_polygon == point_in_polygon(pt, first_pt)) {
                return point_in_polygon(pt, other_poly);
            }
        }
        itr = itr->next;
    } while (itr != first_pt);

    throw std::runtime_error("Could not find a point within the polygon to test");
}

template <typename T>
bool box2_contains_box1(mapbox::geometry::box<T> const& box1, mapbox::geometry::box<T> const& box2) {
    return (box2.max.x >= box1.max.x && box2.max.y >= box1.max.y && box2.min.x <= box1.min.x &&
            box2.min.y <= box1.min.y);
}

template <typename T>
bool poly2_contains_poly1(ring_ptr<T> ring1, ring_ptr<T> ring2) {
    if (!box2_contains_box1(ring1->bbox, ring2->bbox)) {
        return false;
    }
    if (std::fabs(ring2->area()) < std::fabs(ring1->area())) {
        return false;
    }
    point_ptr<T> outpt1 = ring1->points->next;
    point_ptr<T> outpt2 = ring2->points->next;
    point_ptr<T> op = outpt1;
    do {
        // nb: PointInPolygon returns 0 if false, +1 if true, -1 if pt on polygon
        point_in_polygon_result res = point_in_polygon(*op, outpt2);
        if (res != point_on_polygon) {
            return res == point_inside_polygon;
        }
        op = op->next;
    } while (op != outpt1);
    point_in_polygon_result res = inside_or_outside_special(outpt1, outpt2);
    return res == point_inside_polygon;
}
} // namespace wagyu
} // namespace geometry
} // namespace mapbox
