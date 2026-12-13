// Seismic density maps (Haritalandırma): sliding time windows over a catalog,
// events counted per grid cell, the counts interpolated linearly onto a
// 200 x 200 grid over the area's bounding box. A port of SYAS
// (SismoKaos/gui/backend: analysis/time_windows.py,
// visualization/static_map_renderer.py create_density_map,
// visualization/map_generator.py calculate_global_density_range) with one
// deliberate change: the last event of the period is counted (SYAS drops it
// because its distance to a next event is undefined).
//
// Library only (QtCore/QtGui, no Widgets). The step in
// src/modules/density drives it as a TaskJob.
#pragma once

#include <QDate>
#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

namespace skg::density {

// One earthquake. Time is UTC, milliseconds since the epoch.
struct Event {
  qint64 utcMs = 0;
  double lat = 0, lon = 0;
  double mag = 0;
};

// The map's extent: the bounding box of the chosen area (degrees).
struct Box {
  double latMin = 0, latMax = 0, lonMin = 0, lonMax = 0;
  bool valid() const { return latMax > latMin && lonMax > lonMin; }
};

struct Options {
  QDate from, to;          // the period, whole UTC days, both included
  int windowDays = 90;     // window length
  int shiftDays = 7;       // step between window starts
  double gridDeg = 0.1;    // cell size for counting
  bool commonScale = true; // one scale for every window (SYAS "normalize")
  double maxDensity = 0;   // > 0: the top of the scale is capped there
  double minMag = 0;       // > 0: events below are left out
};

// The interpolated grid is kN x kN, row 0 = south (latMin), column 0 = west.
inline constexpr int kN = 200;
// SYAS needs at least this many filled cells to interpolate a window.
inline constexpr int kMinCells = 4;

struct Hotspot {
  double lat = 0, lon = 0; // the cell's south-west corner, as SYAS places it
  int count = 0;
};

struct Window {
  enum class Status {
    Ok,       // grid holds the map
    TooFew,   // fewer than kMinCells filled cells: "not enough data"
    Failed,   // the interpolation failed (e.g. every cell on one line)
  };
  int number = 0;     // 1-based, numbered as SYAS numbers them
  QDate start, end;   // [start, end): end = start + windowDays
  int events = 0;     // events in the window (all of them, before binning)
  int filledCells = 0;
  int cellMax = 0;    // the largest count of a cell
  Status status = Status::Ok;
  QString error;      // Failed: why
  std::vector<double> grid; // Ok: kN * kN values, else empty
  std::vector<Hotspot> hotspots; // the three fullest cells, fullest first
};

struct Result {
  Box box;
  Options options;
  int eventsUsed = 0;     // events in the period after the magnitude filter
  double commonMax = 0;   // SYAS global max over the Turkey grid; 0 with a
                          // per-window scale (SYAS computes it only for a common one)
  // The top of the colour scale for window i: the capped common max, or the
  // window's own max (capped) with a per-window scale.
  double scaleTop(const Window &w) const;
  std::vector<Window> windows;
  int okCount() const;
  int tooFewCount() const;
  int failedCount() const;
};

struct Hooks {
  std::function<void(double fraction, const QString &text)> progress;
  std::function<bool()> stopRequested; // true: return early, throws Stopped
};

struct Stopped {};

// The windows of SYAS's TimeWindowGenerator: the first starts on the day of
// the first event in the period; a window whose end passes the day of the
// last event is not taken; an empty window is skipped (and not numbered).
// Events are those in [from, to] by UTC day. Exposed for tests.
struct Span {
  QDate start, end;
  std::vector<int> events; // indices into the events given
};
std::vector<Span> windowsOf(const std::vector<Event> &events,
                            const Options &o);

// Counts per cell as SYAS does: edges are numpy.arange(min, max, g) (as
// numpy on arm64 computes it, with a fused multiply-add; the length is
// ceil((max - min) / g), so the last edge may lie below max); a value
// on a lower edge is out of that cell, one on an upper edge in it (pandas.cut
// right=True); values outside the edges are dropped. Returns (latBin, lonBin,
// count) sorted by latBin then lonBin.
struct Cell {
  int latBin = 0, lonBin = 0, count = 0;
};
std::vector<double> edges(double min, double max, double step);
std::vector<Cell> countCells(const std::vector<Event> &events,
                             const std::vector<int> &which, const Box &box,
                             double gridDeg); // events outside the box: dropped

// SYAS's common scale: the largest cell count of any window on the fixed
// Turkey grid (36-42 N, 26-45 E) with the same cell size; 10 when no window
// has a counted event.
double commonMaxOf(const std::vector<Event> &events,
                   const std::vector<Span> &spans, double gridDeg);

// Linear interpolation of the cell values (placed at the cells' south-west
// corners) onto the kN x kN grid (numpy.mgrid[latMin:latMax:200j, ...]);
// outside the triangulation the value is 0. Throws std::runtime_error when
// the cells cannot be triangulated (all on one line).
std::vector<double> interpolate(const std::vector<Cell> &cells, const Box &box,
                               double gridDeg);
// The same in double precision, as SYAS's griddata gives it (the tests
// compare it with SYAS's grids; Window::grid keeps floats).
std::vector<double> interpolateValues(const std::vector<Cell> &cells,
                                      const Box &box, double gridDeg);

// The whole run. As SYAS cleans a catalog, events without a magnitude above
// zero or outside the box (edges included) are left out, besides those
// below minMag. Throws Stopped when hooks.stopRequested() says so, and
// std::runtime_error (a translated message) for an empty box, a cell size
// or window length that is not positive.
Result run(const std::vector<Event> &events, const Box &box,
           const Options &options, const Hooks &hooks = {});

// Outputs, compatible with SYAS:
//  <dir>/maps_data/NNN.npy   float64 kN x kN, C order, row 0 = south
//  <dir>/windows.csv         one row per window (see writeSummary)
//  <dir>/hotspots.csv        the three fullest cells per window
// Each returns false with `error` set on failure. Paths go through QFile.
bool writeNpy(const QString &path, const std::vector<double> &grid, int rows,
              int cols, QString *error);
bool readNpy(const QString &path, std::vector<double> *grid, int *rows,
             int *cols, QString *error);
bool writeSummary(const QString &path, const Result &r, QString *error);
bool writeHotspots(const QString &path, const Result &r, QString *error);
// All of the above into `dir` (made if missing); the list of files written.
bool writeAll(const QString &dir, const Result &r, QStringList *written,
              QString *error);

} // namespace skg::density
