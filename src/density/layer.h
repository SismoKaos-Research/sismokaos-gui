// Drawing a density grid: the colours of the main map's earthquakes
// (green -> yellow -> orange -> red -> dark red), 19 bands from 0 to the top
// of the scale, the lowest band transparent, low bands more transparent so
// the basemap shows through. After Analiz Merkezi's app/syas.py _katman_png
// (KATMAN_DURAKLAR, 19 bands, alpha 90..205, a 4x linear upsampling).
#pragma once

#include <QColor>
#include <QImage>

#include <vector>

#include "density/density.h"

namespace skg::density {

inline constexpr int kBands = 19;

// The colour of band b (0..kBands-1); band 0 is fully transparent (so is a
// band out of range). Bands 1..18 are the ramp sampled as matplotlib's
// cmap(np.linspace(0, 1, 18)), with alpha linspace(90, 205, 18).
QColor bandColor(int band);
// The band of a value for a scale top `top` (> 0): floor(v / top * 19)
// clamped to 0..18.
int bandOf(double value, double top);

// The layer as an image, north up: kN*4 x kN*4 pixels by default (the
// upsampling of _katman_png), plate carrée over the grid's box (GeoMap
// projects it). `grid` is kN x kN (any square size works), row 0 = south;
// NaN counts as 0. `top` <= 0 takes the grid's maximum (1 if it is 0), as
// _katman_png does. Format_ARGB32 (not premultiplied, so the band colours
// read back exactly); a grid that is not square gives a null image.
QImage layerImage(const std::vector<double> &grid, double top,
                  int upsample = 4);
// (A window's map saved as PNG is the step's GeoMap with this layer, rendered
// off screen: src/modules/density.)

} // namespace skg::density
