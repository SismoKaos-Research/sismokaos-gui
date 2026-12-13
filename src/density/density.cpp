#include "density/density.h"

#include <QCoreApplication>
#include <QDate>
#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <utility>

#include "density/triangulate.h"

namespace skg::density {

namespace {

struct Text {
  Q_DECLARE_TR_FUNCTIONS(skg::density::DensityText)
};

const qint64 kMsPerDay = 86400000;
const qint64 kUnixEpochJulianDay = 2440588; // 1970-01-01

// The UTC day of a time, as a Julian day number (no time zone involved).
qint64 julianDay(qint64 utcMs) {
  qint64 d = utcMs / kMsPerDay;
  if (utcMs % kMsPerDay < 0)
    --d;
  return d + kUnixEpochJulianDay;
}

// pandas.cut(x, edges, right=True, include_lowest=False, labels=False):
// the bin i with e[i] < x <= e[i+1], or -1.
int cutBin(const std::vector<double> &e, double x) {
  if (e.size() < 2 || std::isnan(x))
    return -1;
  const auto pos = std::lower_bound(e.begin(), e.end(), x) - e.begin();
  if (pos == 0 || pos == std::ptrdiff_t(e.size()))
    return -1;
  return int(pos) - 1;
}

std::vector<Cell> countOn(const std::vector<Event> &events,
                          const std::vector<int> &which,
                          const std::vector<double> &latEdges,
                          const std::vector<double> &lonEdges,
                          const Box *box) {
  std::map<std::pair<int, int>, int> counts;
  for (int i : which) {
    const Event &e = events[size_t(i)];
    if (box && !(e.lat >= box->latMin && e.lat <= box->latMax &&
                 e.lon >= box->lonMin && e.lon <= box->lonMax))
      continue;
    const int la = cutBin(latEdges, e.lat), lo = cutBin(lonEdges, e.lon);
    if (la < 0 || lo < 0)
      continue;
    ++counts[{la, lo}];
  }
  std::vector<Cell> cells;
  cells.reserve(counts.size());
  for (const auto &[k, n] : counts)
    cells.push_back({k.first, k.second, n});
  return cells;
}

std::vector<Hotspot> hotspotsOf(const std::vector<Cell> &cells,
                                const std::vector<double> &latEdges,
                                const std::vector<double> &lonEdges) {
  std::vector<int> idx(cells.size());
  for (size_t i = 0; i < idx.size(); ++i)
    idx[i] = int(i);
  std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
    return cells[size_t(a)].count > cells[size_t(b)].count;
  });
  std::vector<Hotspot> out;
  for (size_t k = 0; k < idx.size() && k < 3; ++k) {
    const Cell &c = cells[size_t(idx[k])];
    out.push_back({latEdges[size_t(c.latBin)], lonEdges[size_t(c.lonBin)],
                   c.count});
  }
  return out;
}

bool inPeriod(qint64 day, const Options &o) {
  if (o.from.isValid() && day < o.from.toJulianDay())
    return false;
  if (o.to.isValid() && day > o.to.toJulianDay())
    return false;
  return true;
}

} // namespace

double Result::scaleTop(const Window &w) const {
  if (options.commonScale && commonMax > 0) {
    if (options.maxDensity > 0 && options.maxDensity < commonMax)
      return options.maxDensity;
    return commonMax;
  }
  if (options.maxDensity > 0)
    return options.maxDensity;
  double top = 0;
  for (double v : w.grid)
    top = std::max(top, v);
  if (w.grid.empty())
    top = w.cellMax;
  return top > 0 ? top : 1.0;
}

int Result::okCount() const {
  return int(std::count_if(windows.begin(), windows.end(), [](const Window &w) {
    return w.status == Window::Status::Ok;
  }));
}
int Result::tooFewCount() const {
  return int(std::count_if(windows.begin(), windows.end(), [](const Window &w) {
    return w.status == Window::Status::TooFew;
  }));
}
int Result::failedCount() const {
  return int(std::count_if(windows.begin(), windows.end(), [](const Window &w) {
    return w.status == Window::Status::Failed;
  }));
}

std::vector<Span> windowsOf(const std::vector<Event> &events,
                            const Options &o) {
  std::vector<Span> spans;
  if (o.windowDays <= 0 || o.shiftDays <= 0)
    return spans;
  // (day, time, index) of the events in the period, oldest first.
  struct Item {
    qint64 day, ms;
    int index;
  };
  std::vector<Item> items;
  items.reserve(events.size());
  for (size_t i = 0; i < events.size(); ++i) {
    const qint64 day = julianDay(events[i].utcMs);
    if (inPeriod(day, o))
      items.push_back({day, events[i].utcMs, int(i)});
  }
  if (items.empty())
    return spans;
  std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
    if (a.ms != b.ms)
      return a.ms < b.ms;
    return a.index < b.index;
  });
  const qint64 dataStart = items.front().day, dataEnd = items.back().day;
  for (qint64 start = dataStart;; start += o.shiftDays) {
    const qint64 end = start + o.windowDays;
    if (end > dataEnd)
      break;
    const auto lo = std::lower_bound(
        items.begin(), items.end(), start,
        [](const Item &it, qint64 d) { return it.day < d; });
    const auto hi =
        std::lower_bound(lo, items.end(), end,
                         [](const Item &it, qint64 d) { return it.day < d; });
    if (lo == hi)
      continue; // an empty window is skipped and not numbered
    Span s;
    s.start = QDate::fromJulianDay(start);
    s.end = QDate::fromJulianDay(end);
    s.events.reserve(size_t(hi - lo));
    for (auto it = lo; it != hi; ++it)
      s.events.push_back(it->index);
    spans.push_back(std::move(s));
  }
  return spans;
}

std::vector<double> edges(double min, double max, double step) {
  // numpy.arange(min, max, step) for floats: length ceil((max - min) / step);
  // a[0] = min, a[1] = min + step, a[i] = min + i * (a[1] - a[0]). The fill
  // is the one of numpy as built for arm64 (and any build that fuses the
  // multiply-add): one rounding, i.e. std::fma.
  std::vector<double> e;
  if (!std::isfinite(min) || !std::isfinite(max) || !std::isfinite(step) ||
      step == 0)
    return e;
  const double delta = max - min;
  const double len = delta / step;
  double n;
  if (len == 0 && delta != 0)
    n = std::signbit(len) ? 0 : 1;
  else
    n = std::ceil(len);
  if (!(n > 0) || n > 1e7)
    return e;
  const auto count = size_t(n);
  e.resize(count);
  e[0] = min;
  if (count > 1)
    e[1] = min + step;
  const double d = count > 1 ? e[1] - e[0] : 0;
  for (size_t i = 2; i < count; ++i)
    e[i] = std::fma(double(i), d, min);
  return e;
}

std::vector<Cell> countCells(const std::vector<Event> &events,
                             const std::vector<int> &which, const Box &box,
                             double gridDeg) {
  return countOn(events, which, edges(box.latMin, box.latMax, gridDeg),
                 edges(box.lonMin, box.lonMax, gridDeg), &box);
}

double commonMaxOf(const std::vector<Event> &events,
                   const std::vector<Span> &spans, double gridDeg) {
  const std::vector<double> latE = edges(36.0, 42.0, gridDeg);
  const std::vector<double> lonE = edges(26.0, 45.0, gridDeg);
  int best = 0;
  bool any = false;
  for (const Span &s : spans)
    for (const Cell &c : countOn(events, s.events, latE, lonE, nullptr)) {
      any = true;
      best = std::max(best, c.count);
    }
  return any ? best : 10;
}

std::vector<double> interpolateValues(const std::vector<Cell> &cells,
                                      const Box &box, double gridDeg) {
  const std::vector<double> latE = edges(box.latMin, box.latMax, gridDeg);
  const std::vector<double> lonE = edges(box.lonMin, box.lonMax, gridDeg);
  std::vector<tri::IPoint> pts;
  std::vector<double> xs, ys, vs;
  pts.reserve(cells.size());
  for (const Cell &c : cells) {
    if (c.latBin < 0 || c.lonBin < 0 || size_t(c.latBin) >= latE.size() ||
        size_t(c.lonBin) >= lonE.size())
      continue;
    pts.push_back({c.lonBin, c.latBin});
    xs.push_back(lonE[size_t(c.lonBin)]);
    ys.push_back(latE[size_t(c.latBin)]);
    vs.push_back(c.count);
  }
  std::vector<tri::Triangle> tris;
  try {
    tris = tri::delaunay(pts);
  } catch (const std::runtime_error &) {
    throw std::runtime_error(
        Text::tr("The filled cells lie on one line, so they cannot be "
                 "triangulated (%n cell(s)).",
                 nullptr, int(pts.size()))
            .toStdString());
  }
  // numpy.mgrid[min:max:200j]: i * ((max - min) / 199) + min.
  const double dy = (box.latMax - box.latMin) / double(kN - 1);
  const double dx = (box.lonMax - box.lonMin) / double(kN - 1);
  std::vector<double> grid(size_t(kN) * kN, 0.0);
  tri::rasterize(tris, xs, ys, vs, box.lonMin, dx, kN, box.latMin, dy, kN,
                 &grid);
  for (double &v : grid)
    if (std::isnan(v))
      v = 0; // numpy.nan_to_num
  return grid;
}

std::vector<double> interpolate(const std::vector<Cell> &cells, const Box &box,
                                double gridDeg) {
  return interpolateValues(cells, box, gridDeg);
}

Result run(const std::vector<Event> &events, const Box &box,
           const Options &options, const Hooks &hooks) {
  Result r;
  r.box = box;
  r.options = options;
  if (!box.valid())
    throw std::runtime_error(Text::tr("The area has no extent.").toStdString());
  if (!(options.gridDeg > 0))
    throw std::runtime_error(
        Text::tr("The cell size must be greater than zero.").toStdString());
  if (options.windowDays <= 0 || options.shiftDays <= 0)
    throw std::runtime_error(
        Text::tr("The window length and the shift must be at least one day.")
            .toStdString());

  auto stop = [&] {
    if (hooks.stopRequested && hooks.stopRequested())
      throw Stopped{};
  };
  auto progress = [&](double f, const QString &text) {
    if (hooks.progress)
      hooks.progress(f, text);
  };

  // SYAS's cleaning: a magnitude above zero (and at least minMag), a
  // position inside the box (edges included).
  std::vector<Event> used;
  used.reserve(events.size());
  for (const Event &e : events) {
    if (!std::isfinite(e.lat) || !std::isfinite(e.lon) ||
        !std::isfinite(e.mag) || !(e.mag > 0))
      continue;
    if (options.minMag > 0 && e.mag < options.minMag)
      continue;
    if (e.lat < box.latMin || e.lat > box.latMax || e.lon < box.lonMin ||
        e.lon > box.lonMax)
      continue;
    used.push_back(e);
  }
  for (const Event &e : used)
    if (inPeriod(julianDay(e.utcMs), options))
      ++r.eventsUsed;

  progress(0, Text::tr("Time windows"));
  stop();
  const std::vector<Span> spans = windowsOf(used, options);
  if (options.commonScale)
    r.commonMax = commonMaxOf(used, spans, options.gridDeg);

  const std::vector<double> latE =
      edges(box.latMin, box.latMax, options.gridDeg);
  const std::vector<double> lonE =
      edges(box.lonMin, box.lonMax, options.gridDeg);
  r.windows.reserve(spans.size());
  for (size_t i = 0; i < spans.size(); ++i) {
    stop();
    progress(double(i) / double(spans.size()),
             Text::tr("Window %1 of %2")
                 .arg(qsizetype(i) + 1)
                 .arg(qsizetype(spans.size())));
    const Span &s = spans[i];
    Window w;
    w.number = int(i) + 1;
    w.start = s.start;
    w.end = s.end;
    w.events = int(s.events.size());
    const std::vector<Cell> cells =
        countOn(used, s.events, latE, lonE, nullptr);
    w.filledCells = int(cells.size());
    for (const Cell &c : cells)
      w.cellMax = std::max(w.cellMax, c.count);
    w.hotspots = hotspotsOf(cells, latE, lonE);
    if (w.filledCells < kMinCells) {
      w.status = Window::Status::TooFew;
    } else {
      try {
        w.grid = interpolate(cells, box, options.gridDeg);
        w.status = Window::Status::Ok;
      } catch (const std::runtime_error &e) {
        w.status = Window::Status::Failed;
        w.error = QString::fromStdString(e.what());
      }
    }
    r.windows.push_back(std::move(w));
  }
  progress(1, Text::tr("%n window(s)", nullptr, int(r.windows.size())));
  return r;
}

} // namespace skg::density
