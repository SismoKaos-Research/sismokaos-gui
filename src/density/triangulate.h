// Delaunay triangulation of the filled cells' corners and linear
// (barycentric) interpolation, for density::interpolate(). Owned by the
// density library; see density.h.
//
// The points are lattice points (cell indices), so the orientation and
// in-circle tests are exact integer arithmetic; only the interpolation is in
// doubles. The triangulation is a sweep (points in (x, y) order, each joined
// to the hull edges it sees) made Delaunay by Lawson's edge flips. Where four
// or more points lie on one circle (every 2 x 2 block of filled cells) any
// choice is a Delaunay triangulation; Qhull, which SYAS's scipy uses, may
// choose the other diagonal there, and inside such a square the two linear
// interpolations differ. Elsewhere the triangulation is unique.
#pragma once

#include <array>
#include <vector>

namespace skg::density::tri {

struct IPoint {
  int x = 0, y = 0;
};

// Three indices into the points, counter-clockwise.
using Triangle = std::array<int, 3>;

// The Delaunay triangles of `points`. Duplicates are ignored (they get no
// triangle). Throws std::runtime_error when fewer than three distinct points
// are given or all lie on one line.
std::vector<Triangle> delaunay(const std::vector<IPoint> &points);

// Linear interpolation of `values` (one per point, at real coordinates
// xs[i], ys[i]) over `triangles`, onto the grid of nx x ny points
// x = i * dx + x0, y = j * dy + y0 (numpy.mgrid); out[j * nx + i]. A grid
// point outside every triangle keeps the value already in `out`. A point
// counts as inside when its barycentric coordinates are within
// 100 * DBL_EPSILON of [0, 1], as in scipy's find_simplex.
void rasterize(const std::vector<Triangle> &triangles,
               const std::vector<double> &xs, const std::vector<double> &ys,
               const std::vector<double> &values, double x0, double dx,
               int nx, double y0, double dy, int ny, std::vector<double> *out);

} // namespace skg::density::tri
