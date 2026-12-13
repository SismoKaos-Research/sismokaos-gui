#include "density/triangulate.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <utility>

namespace skg::density::tri {

namespace {

// The sign of a 64-bit or wider determinant. In-circle terms grow with the
// fourth power of the coordinate range: 12 * R^4 fits in int64 for R below
// ~29000, so wider ranges use __int128 where the compiler has it, else long
// double (exact enough for any realistic grid).
#if defined(__SIZEOF_INT128__)
__extension__ typedef __int128 Wide; // __extension__: no -Wpedantic warning
#else
using Wide = long double;
#endif

template <typename T> int sign(T v) { return (v > 0) - (v < 0); }

struct Pred {
  const std::vector<IPoint> &p;
  bool wide = false;

  int orient(int a, int b, int c) const {
    const std::int64_t abx = p[b].x - p[a].x, aby = p[b].y - p[a].y;
    const std::int64_t acx = p[c].x - p[a].x, acy = p[c].y - p[a].y;
    return sign(abx * acy - aby * acx);
  }

  template <typename T> int inCircleT(int a, int b, int c, int d) const {
    const T adx = T(p[a].x) - p[d].x, ady = T(p[a].y) - p[d].y;
    const T bdx = T(p[b].x) - p[d].x, bdy = T(p[b].y) - p[d].y;
    const T cdx = T(p[c].x) - p[d].x, cdy = T(p[c].y) - p[d].y;
    const T det = (adx * adx + ady * ady) * (bdx * cdy - cdx * bdy) +
                  (bdx * bdx + bdy * bdy) * (cdx * ady - adx * cdy) +
                  (cdx * cdx + cdy * cdy) * (adx * bdy - bdx * ady);
    return sign(det);
  }
  // > 0: d strictly inside the circle through a, b, c (counter-clockwise).
  int inCircle(int a, int b, int c, int d) const {
    return wide ? inCircleT<Wide>(a, b, c, d)
                : inCircleT<std::int64_t>(a, b, c, d);
  }
};

struct Tri {
  int v[3];
  int n[3]; // n[i]: the triangle across the edge opposite v[i], -1 = hull
};

int indexOf(const Tri &t, int vertex) {
  for (int i = 0; i < 3; ++i)
    if (t.v[i] == vertex)
      return i;
  return -1;
}

// In triangle t, point the neighbour across the edge (a, b) at `to`.
void relink(std::vector<Tri> &ts, int t, int a, int b, int to) {
  if (t < 0)
    return;
  Tri &x = ts[t];
  for (int i = 0; i < 3; ++i)
    if (x.v[i] != a && x.v[i] != b) {
      x.n[i] = to;
      return;
    }
}

} // namespace

std::vector<Triangle> delaunay(const std::vector<IPoint> &input) {
  // Distinct points in (x, y) order.
  std::vector<int> order(input.size());
  for (size_t i = 0; i < order.size(); ++i)
    order[i] = int(i);
  std::sort(order.begin(), order.end(), [&](int a, int b) {
    return input[a].x != input[b].x ? input[a].x < input[b].x
                                    : input[a].y < input[b].y;
  });
  order.erase(std::unique(order.begin(), order.end(),
                          [&](int a, int b) {
                            return input[a].x == input[b].x &&
                                   input[a].y == input[b].y;
                          }),
              order.end());
  const int n = int(order.size());
  if (n < 3)
    throw std::runtime_error("fewer than three points");

  std::int64_t minX = input[order[0]].x, maxX = minX, minY = input[order[0]].y,
               maxY = minY;
  for (int i : order) {
    minX = std::min<std::int64_t>(minX, input[i].x);
    maxX = std::max<std::int64_t>(maxX, input[i].x);
    minY = std::min<std::int64_t>(minY, input[i].y);
    maxY = std::max<std::int64_t>(maxY, input[i].y);
  }
  const Pred pr{input, std::max(maxX - minX, maxY - minY) > 20000};

  // The first point off the line of the first two.
  int k = 2;
  while (k < n && pr.orient(order[0], order[1], order[k]) == 0)
    ++k;
  if (k == n)
    throw std::runtime_error("all points on one line");

  std::vector<Tri> ts;
  ts.reserve(size_t(2 * n));
  // Hull: a counter-clockwise ring over the point indices; hullTri[v] is the
  // triangle inside the hull edge v -> next[v].
  std::vector<int> next(input.size(), -1), prev(input.size(), -1),
      hullTri(input.size(), -1);

  const int apex = order[k];
  const bool left = pr.orient(order[0], order[1], apex) > 0;
  for (int i = 0; i + 1 < k; ++i) {
    Tri t;
    const int a = order[i], b = order[i + 1];
    if (left) { // a -> b is a hull edge, apex on its left
      t = {{a, b, apex}, {-1, -1, -1}};
    } else {
      t = {{b, a, apex}, {-1, -1, -1}};
    }
    ts.push_back(t);
  }
  // Link the fan: triangle i and i+1 share the edge (order[i+1], apex).
  for (int i = 0; i + 2 < k; ++i) {
    Tri &t = ts[size_t(i)], &u = ts[size_t(i) + 1];
    // In t the vertex opposite (shared, apex) is order[i]; in u it is order[i+2].
    t.n[indexOf(t, order[i])] = i + 1;
    u.n[indexOf(u, order[i + 2])] = i;
  }
  if (left) {
    for (int i = 0; i + 1 < k; ++i) {
      next[order[i]] = order[i + 1];
      prev[order[i + 1]] = order[i];
      hullTri[order[i]] = i;
    }
    next[order[k - 1]] = apex;
    prev[apex] = order[k - 1];
    hullTri[order[k - 1]] = k - 2;
    next[apex] = order[0];
    prev[order[0]] = apex;
    hullTri[apex] = 0;
  } else {
    for (int i = k - 1; i > 0; --i) {
      next[order[i]] = order[i - 1];
      prev[order[i - 1]] = order[i];
      hullTri[order[i]] = i - 1;
    }
    next[order[0]] = apex;
    prev[apex] = order[0];
    hullTri[order[0]] = 0;
    next[apex] = order[k - 1];
    prev[order[k - 1]] = apex;
    hullTri[apex] = k - 2;
  }

  // Sweep the rest: each point lies beyond every earlier one in (x, y)
  // order, so outside the hull, and sees the hull around the last point.
  int last = apex;
  for (int s = k + 1; s < n; ++s) {
    const int p = order[s];
    auto visible = [&](int a) { return pr.orient(a, next[a], p) < 0; };
    int from = -1; // the start of a visible edge
    if (visible(last))
      from = last;
    else if (visible(prev[last]))
      from = prev[last];
    else { // not expected; search the ring
      int v = last;
      do {
        if (visible(v)) {
          from = v;
          break;
        }
        v = next[v];
      } while (v != last);
      if (from < 0)
        throw std::runtime_error("triangulation sweep lost the hull");
    }
    int lo = from, hi = next[from];
    while (visible(prev[lo]) && prev[lo] != hi)
      lo = prev[lo];
    while (visible(hi) && next[hi] != lo)
      hi = next[hi];

    int prevNew = -1;
    int firstNew = -1;
    for (int a = lo; a != hi; a = next[a]) {
      const int b = next[a];
      const int id = int(ts.size());
      Tri t{{a, p, b}, {-1, hullTri[a], prevNew}};
      ts.push_back(t);
      relink(ts, hullTri[a], a, b, id);
      if (prevNew >= 0)
        ts[size_t(prevNew)].n[0] = id; // edge (p, b) of the previous = (a, p)
      else
        firstNew = id;
      prevNew = id;
    }
    // Drop the hull vertices between lo and hi, put p in.
    for (int v = next[lo]; v != hi;) {
      const int w = next[v];
      next[v] = prev[v] = -1;
      v = w;
    }
    next[lo] = p;
    prev[p] = lo;
    next[p] = hi;
    prev[hi] = p;
    hullTri[lo] = firstNew;
    hullTri[p] = prevNew;
    last = p;
  }

  // Lawson's flips until every edge is locally Delaunay.
  std::vector<std::pair<int, int>> stack;
  stack.reserve(ts.size() * 3);
  for (int t = 0; t < int(ts.size()); ++t)
    for (int i = 0; i < 3; ++i)
      if (ts[size_t(t)].n[i] > t)
        stack.emplace_back(t, i);
  while (!stack.empty()) {
    const auto [t, i] = stack.back();
    stack.pop_back();
    const int u = ts[size_t(t)].n[i];
    if (u < 0)
      continue;
    const int i1 = (i + 1) % 3, i2 = (i + 2) % 3;
    const int a = ts[size_t(t)].v[i], b = ts[size_t(t)].v[i1],
              c = ts[size_t(t)].v[i2];
    int j = 0;
    while (j < 3 && ts[size_t(u)].n[j] != t)
      ++j;
    if (j == 3)
      continue; // not expected
    const int d = ts[size_t(u)].v[j];
    if (pr.inCircle(a, b, c, d) <= 0)
      continue;
    const int j1 = (j + 1) % 3, j2 = (j + 2) % 3;
    const int tCA = ts[size_t(t)].n[i1], tAB = ts[size_t(t)].n[i2];
    const int uBD = ts[size_t(u)].n[j1], uDC = ts[size_t(u)].n[j2];
    ts[size_t(t)] = Tri{{a, b, d}, {uBD, u, tAB}};
    ts[size_t(u)] = Tri{{a, d, c}, {uDC, tCA, t}};
    relink(ts, uBD, b, d, t);
    relink(ts, tCA, c, a, u);
    stack.emplace_back(t, 0);
    stack.emplace_back(t, 2);
    stack.emplace_back(u, 0);
    stack.emplace_back(u, 1);
  }

  std::vector<Triangle> out;
  out.reserve(ts.size());
  for (const Tri &t : ts)
    out.push_back({t.v[0], t.v[1], t.v[2]});
  return out;
}

void rasterize(const std::vector<Triangle> &triangles,
               const std::vector<double> &xs, const std::vector<double> &ys,
               const std::vector<double> &values, double x0, double dx,
               int nx, double y0, double dy, int ny,
               std::vector<double> *out) {
  if (triangles.empty() || nx <= 0 || ny <= 0 || !(dx > 0) || !(dy > 0))
    return;
  const double eps = 100 * DBL_EPSILON;
  std::vector<char> done(size_t(nx) * size_t(ny), 0);
  // scipy first drops points outside the points' bounding box (by eps).
  const auto [xmn, xmx] = std::minmax_element(xs.begin(), xs.end());
  const auto [ymn, ymx] = std::minmax_element(ys.begin(), ys.end());
  const double bx0 = *xmn - eps, bx1 = *xmx + eps, by0 = *ymn - eps,
               by1 = *ymx + eps;
  for (const Triangle &t : triangles) {
    const double ax = xs[size_t(t[0])], ay = ys[size_t(t[0])];
    const double bx = xs[size_t(t[1])], by = ys[size_t(t[1])];
    const double rx = xs[size_t(t[2])], ry = ys[size_t(t[2])];
    // scipy's transform: T = [[ax - rx, bx - rx], [ay - ry, by - ry]],
    // c = T^-1 (x - r), c2 = 1 - c0 - c1.
    const double t00 = ax - rx, t01 = bx - rx, t10 = ay - ry, t11 = by - ry;
    const double det = t00 * t11 - t01 * t10;
    if (det == 0)
      continue;
    const double i00 = t11 / det, i01 = -t01 / det, i10 = -t10 / det,
                 i11 = t00 / det;
    const double va = values[size_t(t[0])], vb = values[size_t(t[1])],
                 vr = values[size_t(t[2])];
    const double xmin = std::min({ax, bx, rx}), xmax = std::max({ax, bx, rx});
    const double ymin = std::min({ay, by, ry}), ymax = std::max({ay, by, ry});
    const int c0 = std::max(0, int(std::floor((xmin - x0) / dx)) - 1);
    const int c1 = std::min(nx - 1, int(std::ceil((xmax - x0) / dx)) + 1);
    const int r0 = std::max(0, int(std::floor((ymin - y0) / dy)) - 1);
    const int r1 = std::min(ny - 1, int(std::ceil((ymax - y0) / dy)) + 1);
    for (int r = r0; r <= r1; ++r) {
      const double y = r * dy + y0;
      if (y < by0 || y > by1)
        continue;
      for (int c = c0; c <= c1; ++c) {
        const size_t at = size_t(r) * size_t(nx) + size_t(c);
        if (done[at])
          continue;
        const double x = c * dx + x0;
        if (x < bx0 || x > bx1)
          continue;
        const double px = x - rx, py = y - ry;
        const double l0 = i00 * px + i01 * py;
        const double l1 = i10 * px + i11 * py;
        const double l2 = 1.0 - l0 - l1;
        if (l0 < -eps || l0 > 1 + eps || l1 < -eps || l1 > 1 + eps ||
            l2 < -eps || l2 > 1 + eps)
          continue;
        double v = 0;
        v += l0 * va;
        v += l1 * vb;
        v += l2 * vr;
        (*out)[at] = v;
        done[at] = 1;
      }
    }
  }
}

} // namespace skg::density::tri
