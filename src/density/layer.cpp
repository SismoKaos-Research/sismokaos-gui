// The colour layer of a density grid, after Analiz Merkezi's app/syas.py
// _katman_png. The numbers follow numpy/matplotlib/scipy closely enough that
// the bands and colours are the same as the PNG it writes (tst_density_layer
// holds values computed there).
#include "density/layer.h"

#include <QRgb>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace skg::density {

namespace {

// KATMAN_DURAKLAR: the main map's earthquake colours.
constexpr std::array<std::array<int, 3>, 5> kStops = {{
    {0x22, 0xc5, 0x5e},
    {0xea, 0xb3, 0x08},
    {0xf9, 0x73, 0x16},
    {0xdc, 0x26, 0x26},
    {0x7f, 0x1d, 0x1d},
}};
constexpr int kLut = 256; // LinearSegmentedColormap.from_list's N

// One channel of matplotlib's lookup table (_create_lookup_table with the
// stops at linspace(0, 1, 5), gamma 1), entry i of kLut.
double lutChannel(int i, int ch) {
  const int last = int(kStops.size()) - 1;
  if (i <= 0)
    return kStops[0][size_t(ch)] / 255.0;
  if (i >= kLut - 1)
    return kStops[size_t(last)][size_t(ch)] / 255.0;
  const double x = double(i) / (kLut - 1);
  // searchsorted (left): the first stop at or after x.
  int hi = 1;
  while (hi < last && double(hi) / last < x)
    ++hi;
  const double x0 = double(hi - 1) / last, x1 = double(hi) / last;
  const double d = (x - x0) / (x1 - x0);
  const double y0 = kStops[size_t(hi - 1)][size_t(ch)] / 255.0;
  const double y1 = kStops[size_t(hi)][size_t(ch)] / 255.0;
  return std::clamp(d * (y1 - y0) + y0, 0.0, 1.0);
}

struct Palette {
  std::array<QRgb, kBands> rgba{};
  Palette() {
    rgba[0] = qRgba(0, 0, 0, 0);
    const int n = kBands - 1; // 18 coloured bands
    for (int k = 0; k < n; ++k) {
      // cmap(np.linspace(0, 1, 18)): index int(x * N), N - 1 at x == 1.
      const double x = double(k) / (n - 1);
      const int idx = std::clamp(int(x * kLut), 0, kLut - 1);
      int c[3];
      for (int ch = 0; ch < 3; ++ch) // (... * 255).astype(np.uint8)
        c[ch] = int(lutChannel(idx, ch) * 255.0);
      // np.linspace(90, 205, 18).astype(np.uint8)
      const int a = int(90.0 + (205.0 - 90.0) * k / (n - 1));
      rgba[size_t(k + 1)] = qRgba(c[0], c[1], c[2], a);
    }
  }
};

const Palette &palette() {
  static const Palette p;
  return p;
}

} // namespace

QColor bandColor(int band) {
  if (band < 0 || band >= kBands)
    return QColor(Qt::transparent);
  return QColor::fromRgba(palette().rgba[size_t(band)]);
}

int bandOf(double value, double top) {
  if (!(top > 0))
    return 0;
  const double q = value / top * kBands;
  if (!(q > 0)) // also NaN
    return 0;
  return std::min(int(std::floor(q)), kBands - 1);
}

QImage layerImage(const std::vector<double> &grid, double top, int upsample) {
  const int n = int(std::lround(std::sqrt(double(grid.size()))));
  if (n <= 0 || size_t(n) * size_t(n) != grid.size())
    return {};
  const int k = std::max(1, upsample);
  const int m = n * k;

  // np.nan_to_num(..., nan=0.0); vmax = vmax or z0.max() or 1.0.
  std::vector<double> z(grid.size());
  double gridMax = 0;
  for (size_t i = 0; i < grid.size(); ++i) {
    const double v = grid[i];
    z[i] = std::isfinite(v) ? v : 0.0;
    gridMax = std::max(gridMax, z[i]);
  }
  if (!(top > 0))
    top = gridMax > 0 ? gridMax : 1.0;

  // scipy.ndimage.zoom(z, k, order=1): corners map to corners, output i
  // samples input i * (n - 1) / (m - 1), separably.
  struct Tap {
    int i0 = 0, i1 = 0;
    double w = 0;
  };
  std::vector<Tap> taps(static_cast<size_t>(m));
  for (int i = 0; i < m; ++i) {
    const double t = m > 1 ? double(i) * (n - 1) / (m - 1) : 0.0;
    const int i0 = std::clamp(int(std::floor(t)), 0, n - 1);
    taps[size_t(i)] = {i0, std::min(i0 + 1, n - 1), t - i0};
  }
  // Along the rows first: n rows of m values.
  std::vector<double> rows(size_t(n) * size_t(m));
  for (int r = 0; r < n; ++r) {
    const double *in = &z[size_t(r) * size_t(n)];
    double *out = &rows[size_t(r) * size_t(m)];
    for (int c = 0; c < m; ++c) {
      const Tap &t = taps[size_t(c)];
      out[c] = in[t.i0] + (in[t.i1] - in[t.i0]) * t.w;
    }
  }

  const Palette &pal = palette();
  QImage img(m, m, QImage::Format_ARGB32);
  for (int r = 0; r < m; ++r) {
    const Tap &t = taps[size_t(r)];
    const double *ra = &rows[size_t(t.i0) * size_t(m)];
    const double *rb = &rows[size_t(t.i1) * size_t(m)];
    // Row 0 of the grid is south: the image is north up.
    auto *line = reinterpret_cast<QRgb *>(img.scanLine(m - 1 - r));
    for (int c = 0; c < m; ++c) {
      // The zoomed grid is float64 like the .npy SYAS saves, clipped at 0.
      const double v = std::max(0.0, ra[c] + (rb[c] - ra[c]) * t.w);
      line[c] = pal.rgba[size_t(bandOf(v, top))];
    }
  }
  return img;
}

} // namespace skg::density
