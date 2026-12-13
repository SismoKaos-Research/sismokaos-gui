#include "modules/density/densitymodule.h"

#include <QBoxLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateEdit>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <exception>

#include "core/card.h"
#include "core/flowlayout.h"
#include "core/pill.h"
#include "core/stepstrip.h"
#include "core/theme.h"
#include "core/ui.h"
#include "density/layer.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/density/legend.h"
#include "studyui/contextbar.h"
#include "studyui/geomap.h"

namespace skg {

namespace {
QString key(const char *name) {
  return QStringLiteral("density/") + QLatin1String(name);
}

constexpr double kKmPerDegLat = 110.574;
constexpr double kKmPerDegLon = 111.320;
constexpr double kPi = 3.14159265358979323846;
// Play: one window every so many milliseconds.
constexpr int kFrameMs = 400;
// The settings column, and the least the map wants beside it.
constexpr int kLeftMin = 340, kLeftMax = 420, kMapMin = 460;

// Shows `box` on a map of `size`, with a margin.
void fitBox(GeoMap *map, const density::Box &box, const QSize &size) {
  if (!box.valid())
    return;
  const double lat = (box.latMin + box.latMax) / 2;
  const double lon = (box.lonMin + box.lonMax) / 2;
  const double c = std::max(0.05, std::cos(lat * kPi / 180.0));
  const double wKm = (box.lonMax - box.lonMin) * kKmPerDegLon * c;
  const double hKm = (box.latMax - box.latMin) * kKmPerDegLat;
  const double aspect =
      double(std::max(1, size.width())) / std::max(1, size.height());
  map->setView(lat, lon, std::max(20.0, std::max(wKm, hKm * aspect) * 1.12));
}

// A window's days, the last one included (its end is the day after).
QString dateRange(const density::Window &w) {
  return QStringLiteral("%1 – %2")
      .arg(w.start.toString(Qt::ISODate),
           w.end.addDays(-1).toString(Qt::ISODate));
}

QString latLon(double lat, double lon) {
  return QStringLiteral("%1° %2, %3° %4")
      .arg(std::abs(lat), 0, 'f', 2)
      .arg(lat >= 0 ? QLatin1Char('N') : QLatin1Char('S'))
      .arg(std::abs(lon), 0, 'f', 2)
      .arg(lon >= 0 ? QLatin1Char('E') : QLatin1Char('W'));
}

// What a map shows for one window: the area, the layer, the hot spots.
GeoContent windowContent(const DensityArea &area, const density::Result &r,
                         int index, bool layer, const QColor &accent) {
  GeoContent c;
  if (!area.box.valid() && r.box.valid()) {
    DensityArea box; // a result without its selection: the run's box
    box.box = r.box;
    c = areaContent(box, accent);
  } else {
    c = areaContent(area, accent);
  }
  if (index < 0 || index >= int(r.windows.size()))
    return c;
  const density::Window &w = r.windows[size_t(index)];
  if (w.status != density::Window::Status::Ok)
    return c;
  const density::Box &box = r.box.valid() ? r.box : area.box;
  if (layer && !w.grid.empty()) {
    c.raster.image = density::layerImage(w.grid, r.scaleTop(w));
    c.raster.latMin = box.latMin;
    c.raster.latMax = box.latMax;
    c.raster.lonMin = box.lonMin;
    c.raster.lonMax = box.lonMax;
    c.raster.fadeOthers = true;
  }
  int i = 0;
  for (const density::Hotspot &h : w.hotspots) {
    GeoMarker m;
    m.kind = GeoMarker::Kind::Reference;
    m.strong = true;
    m.label = QString::number(++i);
    m.tip = QCoreApplication::translate("skg::DensityStep",
                                        "Hot spot %1: %n event(s) in the cell",
                                        nullptr, h.count)
                .arg(i);
    // Where SYAS places the cell's value (its south-west corner), as in
    // hotspots.csv and on the layer.
    m.lat = h.lat;
    m.lon = h.lon;
    c.markers << m;
  }
  return c;
}
} // namespace

QWidget *DensityModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new DensityStep(ctx, parent);
}

DensityStep::DensityStep(AppContext ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx),
      result_(std::make_shared<density::Result>()) {
  setObjectName(QStringLiteral("densityStep"));

  // ---- the strip ----
  strip_ = new StepStrip(this);
  toCatalog_ = strip_->addButton(QString(), ui::Look::Outline);
  toCatalog_->setObjectName(QStringLiteral("densityToCatalog"));
  // The run, where it is seen without scrolling.
  stop_ = strip_->addButton(QString(), ui::Look::Plain);
  stop_->setObjectName(QStringLiteral("densityStop"));
  run_ = strip_->addButton(QString(), ui::Look::Primary);
  run_->setObjectName(QStringLiteral("densityRun"));

  // ---- settings ----
  settingsCard_ = new Card(this);
  settingsCard_->setIcon(QStringLiteral("settings"));
  source_ = new QLabel(settingsCard_);
  source_->setObjectName(QStringLiteral("densitySource"));
  source_->setWordWrap(true);
  source_->setTextFormat(Qt::PlainText);

  from_ = new QDateEdit(settingsCard_);
  from_->setObjectName(QStringLiteral("densityFrom"));
  to_ = new QDateEdit(settingsCard_);
  to_->setObjectName(QStringLiteral("densityTo"));
  for (QDateEdit *d : {from_, to_}) {
    d->setCalendarPopup(true);
    d->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
  }
  windowDays_ = new QSpinBox(settingsCard_);
  windowDays_->setObjectName(QStringLiteral("densityWindowDays"));
  windowDays_->setRange(1, 3650);
  shiftDays_ = new QSpinBox(settingsCard_);
  shiftDays_->setObjectName(QStringLiteral("densityShiftDays"));
  shiftDays_->setRange(1, 3650);
  gridDeg_ = new QDoubleSpinBox(settingsCard_);
  gridDeg_->setObjectName(QStringLiteral("densityGridDeg"));
  gridDeg_->setRange(0.01, 2.0);
  gridDeg_->setDecimals(3);
  gridDeg_->setSingleStep(0.01);
  scale_ = new QComboBox(settingsCard_);
  scale_->setObjectName(QStringLiteral("densityScale"));
  scale_->addItems({QString(), QString()});
  maxDensity_ = new QDoubleSpinBox(settingsCard_);
  maxDensity_->setObjectName(QStringLiteral("densityMax"));
  maxDensity_->setRange(0, 1e6);
  maxDensity_->setDecimals(1);
  maxDensity_->setSingleStep(1);
  minMag_ = new QDoubleSpinBox(settingsCard_);
  minMag_->setObjectName(QStringLiteral("densityMinMag"));
  minMag_->setRange(0, 9.9);
  minMag_->setDecimals(1);
  minMag_->setSingleStep(0.1);
  fromLabel_ = new QLabel(settingsCard_);
  toLabel_ = new QLabel(settingsCard_);
  windowLabel_ = new QLabel(settingsCard_);
  shiftLabel_ = new QLabel(settingsCard_);
  gridLabel_ = new QLabel(settingsCard_);
  scaleLabel_ = new QLabel(settingsCard_);
  capLabel_ = new QLabel(settingsCard_);
  minMagLabel_ = new QLabel(settingsCard_);
  auto *form = new QFormLayout;
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  form->addRow(fromLabel_, from_);
  form->addRow(toLabel_, to_);
  form->addRow(windowLabel_, windowDays_);
  form->addRow(shiftLabel_, shiftDays_);
  form->addRow(gridLabel_, gridDeg_);
  form->addRow(scaleLabel_, scale_);
  form->addRow(capLabel_, maxDensity_);
  form->addRow(minMagLabel_, minMag_);

  status_ = new QLabel(settingsCard_);
  status_->setObjectName(QStringLiteral("cardText"));
  status_->setWordWrap(true);
  log_ = new QPlainTextEdit(settingsCard_);
  log_->setObjectName(QStringLiteral("densityLog"));
  log_->setReadOnly(true);
  log_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  log_->setMaximumHeight(130);
  QVBoxLayout *sb = settingsCard_->body();
  sb->addWidget(source_);
  sb->addLayout(form);
  sb->addWidget(status_);
  sb->addWidget(log_);

  left_ = new QWidget(this);
  {
    auto *l = new QVBoxLayout(left_);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(settingsCard_);
    l->addStretch(1);
  }
  left_->setMinimumWidth(kLeftMin);
  left_->setMaximumWidth(kLeftMax);

  // ---- the map ----
  mapCard_ = new Card(this);
  mapCard_->setIcon(QStringLiteral("map"));
  layer_ = new QCheckBox(mapCard_);
  layer_->setObjectName(QStringLiteral("densityLayer"));
  layer_->setChecked(true);
  mapCard_->addAction(layer_);
  map_ = new GeoMap(ctx_.theme, mapCard_);
  map_->setObjectName(QStringLiteral("densityMap"));
  map_->setMinimumHeight(340);
  map_->installEventFilter(this);
  legend_ = new DensityLegend(ctx_.theme, mapCard_);
  prev_ = new QPushButton(mapCard_);
  prev_->setObjectName(QStringLiteral("densityPrev"));
  play_ = new QPushButton(mapCard_);
  play_->setObjectName(QStringLiteral("densityPlay"));
  next_ = new QPushButton(mapCard_);
  next_->setObjectName(QStringLiteral("densityNext"));
  slider_ = new QSlider(Qt::Horizontal, mapCard_);
  slider_->setObjectName(QStringLiteral("densitySlider"));
  slider_->setMinimumWidth(80);
  slider_->setPageStep(1);
  position_ = new QLabel(mapCard_);
  position_->setObjectName(QStringLiteral("densityPosition"));
  auto *controls = new QHBoxLayout;
  controls->setSpacing(6);
  controls->addWidget(prev_);
  controls->addWidget(play_);
  controls->addWidget(next_);
  controls->addWidget(slider_, 1);
  controls->addWidget(position_);
  windowInfo_ = new QLabel(mapCard_);
  windowInfo_->setObjectName(QStringLiteral("densityWindowInfo"));
  windowInfo_->setWordWrap(true);
  windowInfo_->setTextFormat(Qt::PlainText);
  saveMaps_ = new QPushButton(mapCard_);
  saveMaps_->setObjectName(QStringLiteral("densitySaveMaps"));
  saveGrids_ = new QPushButton(mapCard_);
  saveGrids_->setObjectName(QStringLiteral("densitySaveGrids"));
  auto *saveRow = new FlowLayout;
  saveRow->addWidget(saveMaps_);
  saveRow->addWidget(saveGrids_);
  QVBoxLayout *mb = mapCard_->body();
  mb->addWidget(map_, 1);
  mb->addWidget(legend_);
  mb->addLayout(controls);
  mb->addWidget(windowInfo_);
  mb->addLayout(saveRow);

  timer_ = new QTimer(this);
  timer_->setInterval(kFrameMs);

  cards_ = new QBoxLayout(QBoxLayout::LeftToRight);
  cards_->setSpacing(20);
  cards_->addWidget(left_);
  cards_->addWidget(mapCard_, 1);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(16);
  layout->addWidget(strip_);
  layout->addLayout(cards_, 1);

  // ---- behaviour ----
  connect(run_, &QPushButton::clicked, this, &DensityStep::run);
  connect(stop_, &QPushButton::clicked, this, &DensityStep::stop);
  connect(toCatalog_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("analysis.catalog"));
  });
  connect(layer_, &QCheckBox::toggled, this, &DensityStep::refreshMap);
  connect(prev_, &QPushButton::clicked, this, [this] {
    pause();
    previous();
  });
  connect(next_, &QPushButton::clicked, this, [this] {
    pause();
    next();
  });
  connect(play_, &QPushButton::clicked, this,
          [this] { playing() ? pause() : play(); });
  connect(slider_, &QSlider::valueChanged, this, &DensityStep::showWindow);
  connect(timer_, &QTimer::timeout, this, [this] {
    if (current_ + 1 >= int(result_->windows.size()))
      pause();
    else
      next();
  });
  connect(saveMaps_, &QPushButton::clicked, this,
          &DensityStep::saveMapsClicked);
  connect(saveGrids_, &QPushButton::clicked, this,
          &DensityStep::saveGridsClicked);
  for (QSpinBox *s : {windowDays_, shiftDays_})
    connect(s, &QSpinBox::valueChanged, this, &DensityStep::saveSettings);
  for (QDoubleSpinBox *s : {gridDeg_, maxDensity_, minMag_})
    connect(s, &QDoubleSpinBox::valueChanged, this, &DensityStep::saveSettings);
  connect(scale_, &QComboBox::currentIndexChanged, this,
          &DensityStep::saveSettings);
  for (QDateEdit *d : {from_, to_})
    connect(d, &QDateEdit::dateChanged, this, &DensityStep::saveSettings);
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if (id == QLatin1String("density") &&
                  args.contains(QStringLiteral("zone")))
                takeSelection(args, isVisible());
            });

  loadSettings();
  retranslate();
  updateSource();
  refreshMap();
  updateControls();
}

DensityStep::~DensityStep() {
  // The jobs keep their own copies; nothing comes back to a page gone.
  if (loadJob_)
    disconnect(loadJob_, nullptr, this, nullptr);
  if (runJob_)
    disconnect(runJob_, nullptr, this, nullptr);
}

// ---- settings ----

void DensityStep::loadSettings() {
  QSettings *s = ctx_.settings;
  const density::Options d;
  const QSignalBlocker b1(windowDays_), b2(shiftDays_), b3(gridDeg_),
      b4(maxDensity_), b5(minMag_), b6(scale_), b7(from_), b8(to_);
  const auto value = [s](const char *name, const QVariant &fallback) {
    return s ? s->value(key(name), fallback) : fallback;
  };
  windowDays_->setValue(value("windowDays", d.windowDays).toInt());
  shiftDays_->setValue(value("shiftDays", d.shiftDays).toInt());
  gridDeg_->setValue(value("gridDeg", d.gridDeg).toDouble());
  scale_->setCurrentIndex(value("commonScale", d.commonScale).toBool() ? 0
                                                                       : 1);
  maxDensity_->setValue(value("maxDensity", 0.0).toDouble());
  minMag_->setValue(value("minMag", 0.0).toDouble());
  selectionArgs_ = value("selection", QVariantMap()).toMap();
  selection_ = DensitySelection::fromArgs(selectionArgs_);
  const QDate from = value("from", QDate()).toDate();
  const QDate to = value("to", QDate()).toDate();
  periodFromEvents_ = !from.isValid() || !to.isValid();
  if (!periodFromEvents_) {
    from_->setDate(from);
    to_->setDate(to);
  }
}

void DensityStep::saveSettings() {
  QSettings *s = ctx_.settings;
  if (!s)
    return;
  s->setValue(key("windowDays"), windowDays_->value());
  s->setValue(key("shiftDays"), shiftDays_->value());
  s->setValue(key("gridDeg"), gridDeg_->value());
  s->setValue(key("commonScale"), scale_->currentIndex() == 0);
  s->setValue(key("maxDensity"), maxDensity_->value());
  s->setValue(key("minMag"), minMag_->value());
  s->setValue(key("selection"), selectionArgs_);
  if (!periodFromEvents_) {
    s->setValue(key("from"), from_->date());
    s->setValue(key("to"), to_->date());
  }
}

density::Options DensityStep::options() const {
  density::Options o;
  o.from = from_->date();
  o.to = to_->date();
  o.windowDays = windowDays_->value();
  o.shiftDays = shiftDays_->value();
  o.gridDeg = gridDeg_->value();
  o.commonScale = scale_->currentIndex() == 0;
  o.maxDensity = maxDensity_->value();
  o.minMag = minMag_->value();
  return o;
}

// ---- the selection ----

void DensityStep::requestSelection() {
  if (ctx_.nav)
    ctx_.nav->show(QStringLiteral("analysis.catalog"),
                   {{QStringLiteral("reply"), QStringLiteral("density")},
                    {kNavShow, false}});
}

void DensityStep::takeSelection(const QVariantMap &args, bool load) {
  QVariantMap a = args;
  a.remove(kNavShow);
  if (a != selectionArgs_) {
    selectionArgs_ = a;
    selection_ = DensitySelection::fromArgs(a);
    areaLoaded_ = false;
    // The maps on screen are of the selection before: they are neither
    // shown nor saved under this one's name.
    clearResult();
    // Other events: the period follows them once read.
    periodFromEvents_ = true;
    if (ctx_.settings) {
      ctx_.settings->setValue(key("selection"), a);
      ctx_.settings->remove(key("from"));
      ctx_.settings->remove(key("to"));
    }
    updateSource();
  }
  if (load && !areaLoaded_)
    loadArea();
}

void DensityStep::loadArea() {
  if (loadJob_ || !selection_.valid())
    return;
  areaLoaded_ = true;
  const DensitySelection sel = selection_;
  const QVariantMap wanted = selectionArgs_;
  const auto take = [this, wanted](const DensityArea &a) {
    if (wanted != selectionArgs_) {
      areaLoaded_ = false; // another choice came meanwhile
      loadArea();
      return;
    }
    setArea(a);
  };
  if (!ctx_.jobs) {
    take(loadDensityArea(sel));
    return;
  }
  auto out = std::make_shared<DensityArea>();
  auto *job = new TaskJob(
      tr("Read the catalog for the density maps"), QStringLiteral("density"),
      sel.catalogName(), [sel, out](TaskContext &c) -> int {
        *out = loadDensityArea(sel);
        c.log(out->error.isEmpty()
                  ? QStringLiteral("%1 events in the area")
                        .arg(out->events.size())
                  : out->error);
        return out->error.isEmpty() ? 0 : 1;
      });
  loadJob_ = ctx_.jobs->add(job);
  connect(loadJob_, &Job::stateChanged, this, [this, out, take] {
    if (!loadJob_ || loadJob_->state() == Job::State::Running ||
        loadJob_->state() == Job::State::Queued)
      return;
    if (loadJob_->state() == Job::State::Cancelled && out->error.isEmpty())
      out->error = tr("stopped");
    loadJob_ = nullptr;
    take(*out);
  });
  updateSource();
  updateControls();
  showStatus();
}

void DensityStep::setArea(const DensityArea &area) {
  area_ = area;
  // A read that failed or was stopped is tried again the next time the step
  // is shown or the selection arrives.
  areaLoaded_ = area_.error.isEmpty();
  // The period: the events' first and last day, unless one was chosen for
  // these events before. A read that gave no events leaves the period to
  // the next one: the dates in the fields mean nothing yet and are not
  // saved as the chosen period.
  if (area_.first.isValid()) {
    if (periodFromEvents_) {
      const QSignalBlocker b1(from_), b2(to_);
      from_->setDate(area_.first);
      to_->setDate(area_.last);
    }
    periodFromEvents_ = false;
  }
  saveSettings();
  needFit_ = true;
  updateSource();
  refreshMap();
  updateControls();
  showStatus();
}

void DensityStep::updateSource() {
  QStringList lines;
  if (!selection_.valid()) {
    lines << tr("No catalog yet: choose the catalog and the area in the "
                "\"Catalog and area\" step; this step maps the events kept "
                "there.");
  } else {
    lines << tr("Catalog: %1").arg(selection_.catalogName());
    lines << tr("Events: %1").arg(selection_.filter.text());
    if (loadJob_)
      lines << tr("Reading the catalog…");
    else if (!area_.error.isEmpty())
      lines << tr("Cannot read the catalog: %1").arg(area_.error);
    else if (areaLoaded_ && area_.events.empty())
      lines << tr("No events in the area.");
    else if (areaLoaded_)
      lines << tr("%n event(s) in the area, %1 to %2", nullptr,
                  int(area_.events.size()))
                   .arg(area_.first.toString(Qt::ISODate),
                        area_.last.toString(Qt::ISODate));
  }
  source_->setText(lines.join(QLatin1Char('\n')));
}

// ---- the run ----

void DensityStep::run() {
  if (runJob_)
    return;
  if (area_.events.empty() || !area_.box.valid()) {
    say(loadJob_ ? tr("The catalog is still being read.")
                 : tr("No events to map: choose the catalog and the area in "
                      "the \"Catalog and area\" step."),
        true);
    return;
  }
  const density::Options o = options();
  if (o.from > o.to) {
    say(tr("The period ends before it starts."), true);
    return;
  }
  if (!ctx_.jobs) {
    say(tr("No jobs model: the run cannot start."), true);
    return;
  }
  pause();
  saveSettings();
  log_->clear();
  const auto events =
      std::make_shared<const std::vector<density::Event>>(area_.events);
  const density::Box box = runBox(area_, o.gridDeg);
  auto out = std::make_shared<density::Result>();
  auto stopped = std::make_shared<bool>(false);
  auto *job = new TaskJob(
      tr("Density maps %1").arg(selection_.catalogName()),
      QStringLiteral("density"),
      tr("%1 to %2, window %3 d, shift %4 d, cell %5°")
          .arg(o.from.toString(Qt::ISODate), o.to.toString(Qt::ISODate))
          .arg(o.windowDays)
          .arg(o.shiftDays)
          .arg(o.gridDeg),
      [events, box, o, out, stopped](TaskContext &c) -> int {
        density::Hooks h;
        h.progress = [&c](double f, const QString &text) {
          c.progress(f, text);
        };
        h.stopRequested = [&c] { return c.cancelled(); };
        try {
          *out = density::run(*events, box, o, h);
        } catch (const density::Stopped &) {
          *stopped = true;
          c.log(QStringLiteral("Stopped."));
          return 1;
        } catch (const std::exception &e) {
          c.log(QStringLiteral("[ERROR] ") + QString::fromUtf8(e.what()));
          return 1;
        }
        for (const density::Window &w : out->windows) {
          if (w.status == density::Window::Status::Failed)
            c.log(QStringLiteral("[ERROR] window %1 (%2): %3")
                      .arg(w.number)
                      .arg(dateRange(w), w.error));
          else if (w.status == density::Window::Status::TooFew)
            c.log(QStringLiteral("window %1 (%2): %3 filled cell(s), "
                                 "%4 needed")
                      .arg(w.number)
                      .arg(dateRange(w))
                      .arg(w.filledCells)
                      .arg(density::kMinCells));
        }
        c.log(QStringLiteral("%1 events, %2 windows: %3 maps, %4 with too "
                             "little data, %5 failed")
                  .arg(out->eventsUsed)
                  .arg(out->windows.size())
                  .arg(out->okCount())
                  .arg(out->tooFewCount())
                  .arg(out->failedCount()));
        return 0;
      });
  runJob_ = ctx_.jobs->add(job);
  connect(runJob_, &Job::lineReceived, this,
          [this](const QString &l) { log_->appendPlainText(l); });
  const QVariantMap ranFor = selectionArgs_;
  connect(runJob_, &Job::stateChanged, this, [this, out, stopped, ranFor] {
    if (!runJob_ || runJob_->state() == Job::State::Running ||
        runJob_->state() == Job::State::Queued)
      return;
    const bool ok = runJob_->state() == Job::State::Done;
    const bool wasStopped =
        *stopped || runJob_->state() == Job::State::Cancelled;
    runJob_ = nullptr;
    // The job and this connection keep `out` for as long as the job is
    // listed: the result moves to the step, so they hold nothing.
    // A run that ends after the selection changed mapped the one before:
    // its maps are not shown.
    const bool current = ranFor == selectionArgs_;
    if (ok && current)
      setResult(std::move(*out));
    *out = {};
    if (ok && !current) {
      say(tr("The catalog or the area changed during the run: run again for "
             "the maps of this selection."),
          true);
      updateControls();
      showStatus();
      return;
    }
    runFinished(ok, wasStopped);
  });
  say(tr("Running…"));
  updateControls();
  showStatus();
}

void DensityStep::stop() {
  if (runJob_)
    runJob_->cancel();
}

void DensityStep::runFinished(bool ok, bool stopped) {
  if (ok)
    say(summaryText(), result_->okCount() == 0);
  else
    say(stopped ? tr("Stopped.") : tr("The run did not finish; see the log."),
        !stopped);
  updateControls();
  showStatus();
}

QString DensityStep::summaryText() const {
  if (result_->windows.empty())
    return tr("No window: the period holds no events.");
  QStringList parts;
  parts << tr("%n map(s)", nullptr, result_->okCount());
  if (const int n = result_->tooFewCount())
    parts << tr("%n window(s) skipped for too little data", nullptr, n);
  if (const int n = result_->failedCount())
    parts << tr("%n window(s) skipped because of an error (see the log)",
                nullptr, n);
  return parts.join(QStringLiteral(" · "));
}

void DensityStep::clearResult() {
  if (result_->windows.empty())
    return;
  pause();
  *result_ = {};
  current_ = -1;
  {
    const QSignalBlocker b(slider_);
    slider_->setRange(0, 0);
    slider_->setValue(0);
  }
  needFit_ = true;
  refreshMap();
  say(QString());
  updateControls();
  showStatus();
}

void DensityStep::setResult(density::Result result) {
  pause();
  *result_ = std::move(result);
  needFit_ = true;
  const int n = int(result_->windows.size());
  current_ = -1;
  {
    const QSignalBlocker b(slider_);
    slider_->setRange(0, std::max(0, n - 1));
    slider_->setValue(0);
  }
  int first = 0; // the first window with a map
  for (int i = 0; i < n; ++i)
    if (result_->windows[size_t(i)].status == density::Window::Status::Ok) {
      first = i;
      break;
    }
  if (n > 0)
    showWindow(first);
  else
    refreshMap();
  say(summaryText(), result_->okCount() == 0);
  updateControls();
  showStatus();
}

// ---- the windows ----

void DensityStep::showWindow(int index) {
  const int n = int(result_->windows.size());
  if (n == 0)
    return;
  index = std::clamp(index, 0, n - 1);
  if (index == current_)
    return;
  current_ = index;
  {
    const QSignalBlocker b(slider_);
    slider_->setValue(index);
  }
  refreshMap();
  updateControls();
}

void DensityStep::next() {
  if (current_ + 1 < int(result_->windows.size()))
    showWindow(current_ + 1);
}

void DensityStep::previous() {
  if (current_ > 0)
    showWindow(current_ - 1);
}

void DensityStep::play() {
  const int n = int(result_->windows.size());
  if (n < 2)
    return;
  if (current_ + 1 >= n)
    showWindow(0); // from the start again
  timer_->start();
  updateControls();
}

void DensityStep::pause() {
  if (!timer_->isActive())
    return;
  timer_->stop();
  updateControls();
}

bool DensityStep::playing() const { return timer_->isActive(); }

void DensityStep::setLayerVisible(bool on) { layer_->setChecked(on); }

bool DensityStep::layerVisible() const { return layer_->isChecked(); }

QString DensityStep::legendCaption() const {
  return tr("Events per %1° cell (interpolated)")
      .arg(result_->options.gridDeg, 0, 'g', 3);
}

QString DensityStep::windowText() const {
  if (current_ < 0 || current_ >= int(result_->windows.size()))
    return {};
  const density::Window &w = result_->windows[size_t(current_)];
  QStringList lines;
  lines << tr("Window %1: %2 · %n event(s)", nullptr, w.events)
               .arg(w.number)
               .arg(dateRange(w));
  switch (w.status) {
  case density::Window::Status::Ok: {
    QStringList spots;
    int i = 0;
    for (const density::Hotspot &h : w.hotspots) {
      ++i;
      spots << tr("%1) %2: %n event(s)", nullptr, h.count)
                   .arg(i)
                   .arg(latLon(h.lat, h.lon));
    }
    if (!spots.isEmpty())
      lines << tr("Hot spots: %1").arg(spots.join(QStringLiteral("; ")));
    break;
  }
  case density::Window::Status::TooFew:
    lines << tr("No map: too little data (%n filled cell(s), at least %1 "
                "needed).",
                nullptr, w.filledCells)
                 .arg(density::kMinCells);
    break;
  case density::Window::Status::Failed:
    lines << tr("No map: %1").arg(w.error);
    break;
  }
  return lines.join(QLatin1Char('\n'));
}

void DensityStep::refreshMap() {
  const QColor accent = ctx_.theme
                            ? ctx_.theme->color(QStringLiteral("accent"))
                            : QColor(Qt::darkBlue);
  map_->setContent(
      windowContent(area_, *result_, current_, layer_->isChecked(), accent),
      false);
  if (needFit_)
    fitArea();
  const bool ok = current_ >= 0 &&
                  result_->windows[size_t(current_)].status ==
                      density::Window::Status::Ok;
  legend_->setScale(
      ok ? result_->scaleTop(result_->windows[size_t(current_)]) : 0,
      legendCaption());
  legend_->setVisible(ok && layer_->isChecked());
  windowInfo_->setText(windowText());
  const int n = int(result_->windows.size());
  position_->setText(n ? tr("%1 / %2").arg(current_ + 1).arg(n) : QString());
}

void DensityStep::fitArea() {
  const density::Box &b = result_->box.valid() ? result_->box : area_.box;
  // Only once the map has its size on screen: GeoMap keeps the ground's
  // width, not its height, when it is resized later.
  if (!b.valid() || !map_->isVisible() || map_->width() < 50 ||
      map_->height() < 50)
    return;
  fitBox(map_, b, map_->size());
  needFit_ = false;
}

// ---- saving ----

QImage DensityStep::renderWindow(int index, const QSize &size) const {
  if (index < 0 || index >= int(result_->windows.size()))
    return {};
  const density::Window &w = result_->windows[size_t(index)];
  const QColor accent = ctx_.theme
                            ? ctx_.theme->color(QStringLiteral("accent"))
                            : QColor(Qt::darkBlue);
  GeoMap m(ctx_.theme);
  m.setAttribute(Qt::WA_DontShowOnScreen);
  m.resize(size);
  m.setContent(windowContent(area_, *result_, index, true, accent), false);
  fitBox(&m, result_->box.valid() ? result_->box : area_.box, size);
  QImage img(size, QImage::Format_ARGB32_Premultiplied);
  img.fill(ctx_.theme ? ctx_.theme->color(QStringLiteral("surface"))
                      : QColor(Qt::white));
  m.render(&img);
  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing);
  const QColor text = ctx_.theme ? ctx_.theme->color(QStringLiteral("text"))
                                 : QColor(Qt::black);
  QColor panel = ctx_.theme ? ctx_.theme->color(QStringLiteral("surface"))
                            : QColor(Qt::white);
  panel.setAlpha(225);
  const double unit = size.height() / 1200.0;
  // The title and the dates, top left.
  QFont title = m.font();
  title.setPixelSize(std::max(12, int(30 * unit)));
  title.setBold(true);
  QFont small = m.font();
  small.setPixelSize(std::max(10, int(20 * unit)));
  const QString heading = tr("Density map · window %1").arg(w.number);
  const QString sub =
      tr("%1 · %n event(s)", nullptr, w.events).arg(dateRange(w));
  const QFontMetricsF tm(title), sm(small);
  const double pad = 14 * unit;
  const QRectF box(pad, pad,
                   std::max(tm.horizontalAdvance(heading),
                            sm.horizontalAdvance(sub)) +
                       2 * pad,
                   tm.height() + sm.height() + 2.5 * pad);
  p.setPen(Qt::NoPen);
  p.setBrush(panel);
  p.drawRoundedRect(box, 6 * unit, 6 * unit);
  p.setPen(text);
  p.setFont(title);
  p.drawText(QPointF(box.left() + pad, box.top() + pad + tm.ascent()),
             heading);
  p.setFont(small);
  p.drawText(QPointF(box.left() + pad,
                     box.top() + 1.5 * pad + tm.height() + sm.ascent()),
             sub);
  // The colour scale, bottom left, above the map's credit line.
  const double top = result_->scaleTop(w);
  if (top > 0) {
    const QRectF lb(pad, size.height() - pad - 140 * unit, 560 * unit,
                    110 * unit);
    p.setPen(Qt::NoPen);
    p.setBrush(panel);
    p.drawRoundedRect(lb, 6 * unit, 6 * unit);
    DensityLegend::paint(p, lb.adjusted(pad, pad, -pad, -pad / 2), top,
                         legendCaption(), text, small);
  }
  p.end();
  return img;
}

int DensityStep::saveMaps(const QString &dir, QString *error) {
  if (!QDir().mkpath(dir)) {
    if (error)
      *error = tr("Cannot make the folder %1.").arg(dir);
    return -1;
  }
  int written = 0;
  const int n = int(result_->windows.size());
  for (int i = 0; i < n; ++i) {
    const density::Window &w = result_->windows[size_t(i)];
    if (w.status != density::Window::Status::Ok)
      continue;
    const QString path = QDir(dir).filePath(
        QStringLiteral("%1.png").arg(w.number, 3, 10, QLatin1Char('0')));
    const QImage img = renderWindow(i);
    QFile f(path);
    if (img.isNull() || !f.open(QIODevice::WriteOnly) ||
        !img.save(&f, "PNG")) {
      if (error)
        *error = tr("Cannot write %1.").arg(QDir::toNativeSeparators(path));
      return -1;
    }
    ++written;
    status_->setText(tr("Saving the maps: %1 / %2")
                         .arg(written)
                         .arg(result_->okCount()));
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
  }
  return written;
}

bool DensityStep::saveGrids(const QString &dir, QStringList *written,
                            QString *error) {
  return density::writeAll(dir, *result_, written, error);
}

// A folder that already holds the output of an earlier save would end up
// with files of two runs mixed (a run with fewer windows leaves the old
// NNN files beside the new ones). Nothing is deleted: such a save goes into
// a new subfolder density_<yyyyMMdd_HHmmss> of the chosen one.
QString DensityStep::freshFolder(const QString &dir, bool grids) {
  const QDir d(dir);
  bool used = false;
  if (grids)
    used = d.exists(QStringLiteral("windows.csv")) ||
           d.exists(QStringLiteral("hotspots.csv")) ||
           !QDir(d.filePath(QStringLiteral("maps_data")))
                .entryList({QStringLiteral("[0-9][0-9][0-9]*.npy")}, QDir::Files)
                .isEmpty();
  else
    used = !d.entryList({QStringLiteral("[0-9][0-9][0-9]*.png")}, QDir::Files)
                .isEmpty();
  if (!used)
    return dir;
  const QString stamp =
      QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
  QString sub = d.filePath(QStringLiteral("density_") + stamp);
  for (int k = 2; QFileInfo::exists(sub); ++k)
    sub = d.filePath(QStringLiteral("density_%1_%2").arg(stamp).arg(k));
  return sub;
}

void DensityStep::saveMapsClicked() {
  const QString title = tr("Folder for the density maps");
  const QString picked =
      pickFolder ? pickFolder(title)
                 : ui::pickFolder(this, ctx_.settings,
                                  QStringLiteral("density/maps"), title);
  if (picked.isEmpty())
    return;
  const QString dir = freshFolder(picked, false);
  pause();
  saveMaps_->setEnabled(false);
  QString error;
  const int n = saveMaps(dir, &error);
  if (n < 0)
    say(error, true);
  else
    say(tr("%n map(s) saved in %1", nullptr, n)
            .arg(QDir::toNativeSeparators(dir)));
  updateControls();
}

void DensityStep::saveGridsClicked() {
  const QString title = tr("Folder for the grids and the summary");
  const QString picked =
      pickFolder ? pickFolder(title)
                 : ui::pickFolder(this, ctx_.settings,
                                  QStringLiteral("density/grids"), title);
  if (picked.isEmpty())
    return;
  const QString dir = freshFolder(picked, true);
  QStringList written;
  QString error;
  if (saveGrids(dir, &written, &error))
    say(tr("%n file(s) saved in %1", nullptr, int(written.size()))
            .arg(QDir::toNativeSeparators(dir)));
  else
    say(tr("Cannot save the grids: %1").arg(error), true);
}

// ---- the page ----

void DensityStep::updateControls() {
  const bool idle = runJob_ == nullptr;
  run_->setEnabled(idle && !loadJob_);
  stop_->setEnabled(!idle);
  const int n = int(result_->windows.size());
  slider_->setEnabled(n > 1);
  play_->setEnabled(n > 1);
  prev_->setEnabled(n > 1 && current_ > 0);
  next_->setEnabled(n > 1 && current_ + 1 < n);
  play_->setText(playing() ? tr("Pause") : tr("Play"));
  saveMaps_->setEnabled(result_->okCount() > 0 && idle);
  saveGrids_->setEnabled(n > 0 && idle);
  map_->setPlaceholder(n ? QString()
                         : tr("Run to draw the density maps of the area."));
}

void DensityStep::say(const QString &message, bool warning) {
  status_->setText(message);
  status_->setProperty("warning", warning);
  status_->style()->unpolish(status_);
  status_->style()->polish(status_);
}

void DensityStep::showStatus() {
  if (!isVisible())
    return;
  ContextBar *bar = ContextBar::forWidget(this);
  if (!bar)
    return;
  bar->setStationVisible(false);
  if (runJob_)
    bar->setStatus(tr("running"), Pill::Kind::Running);
  else if (loadJob_)
    bar->setStatus(tr("reading the catalog"), Pill::Kind::Running);
  else if (hasResult())
    bar->setStatus(tr("%n map(s)", nullptr, result_->okCount()),
                   result_->okCount() ? Pill::Kind::Ok : Pill::Kind::Missing);
  else
    bar->setStatus(QString());
}

void DensityStep::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  // The Catalog step answers with its selection (takeSelection), read when
  // it changed; else the one remembered is read the first time.
  requestSelection();
  if (!areaLoaded_ && !loadJob_ && selection_.valid())
    loadArea();
  showStatus();
}

void DensityStep::resizeEvent(QResizeEvent *e) {
  QWidget::resizeEvent(e);
  // Side by side where the settings and a useful map fit, else stacked.
  const bool wide = width() >= kLeftMin + kMapMin + cards_->spacing();
  const auto dir = wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
  if (cards_->direction() != dir) {
    cards_->setDirection(dir);
    left_->setMaximumWidth(wide ? kLeftMax : QWIDGETSIZE_MAX);
  }
}

QSize DensityStep::minimumSizeHint() const {
  // As narrow as the stacked layout allows: resizeEvent() stacks the cards
  // when they do not fit side by side.
  const QSize full = QWidget::minimumSizeHint();
  const int w = std::max({strip_->minimumSizeHint().width(), kLeftMin,
                          mapCard_->minimumSizeHint().width()});
  return {std::min(full.width(), w), full.height()};
}

bool DensityStep::eventFilter(QObject *o, QEvent *e) {
  if (o == map_ && needFit_ &&
      (e->type() == QEvent::Resize || e->type() == QEvent::Show))
    QTimer::singleShot(0, this, [this] {
      if (needFit_)
        fitArea();
    });
  return QWidget::eventFilter(o, e);
}

void DensityStep::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void DensityStep::retranslate() {
  strip_->setTitle(tr("Density maps"));
  strip_->setHint(tr("Where the earthquakes of the area cluster, window by "
                     "window: the events kept in \"Catalog and area\" are "
                     "counted per cell and spread over a 200 × 200 grid, as "
                     "SYAS draws its maps."));
  toCatalog_->setText(tr("← Catalog and area"));
  toCatalog_->setToolTip(ui::helpText(
      tr("Opens the \"Catalog and area\" step, where the catalog and the "
         "area of these maps are chosen.")));
  settingsCard_->setTitle(tr("Events and settings"));
  mapCard_->setTitle(tr("Map"));
  fromLabel_->setText(tr("From"));
  toLabel_->setText(tr("To"));
  windowLabel_->setText(tr("Window length"));
  shiftLabel_->setText(tr("Shift"));
  gridLabel_->setText(tr("Cell size"));
  scaleLabel_->setText(tr("Scale"));
  capLabel_->setText(tr("Maximum density"));
  minMagLabel_->setText(tr("Minimum magnitude"));
  windowDays_->setSuffix(tr(" days"));
  shiftDays_->setSuffix(tr(" days"));
  gridDeg_->setSuffix(QStringLiteral("°"));
  maxDensity_->setSpecialValueText(tr("none"));
  minMag_->setSpecialValueText(tr("none"));
  scale_->setItemText(0, tr("Common to every window"));
  scale_->setItemText(1, tr("Each window its own"));
  run_->setText(tr("Run"));
  stop_->setText(tr("Stop"));
  layer_->setText(tr("Density layer"));
  prev_->setText(tr("◀ Previous"));
  next_->setText(tr("Next ▶"));
  saveMaps_->setText(tr("Save maps (PNG)…"));
  saveGrids_->setText(tr("Save grids and summary…"));

  ui::setHelp(from_, tr("The first day of the period mapped (UTC). The "
                        "first window starts on the day of the first event "
                        "from then on. Default: the day of the first kept "
                        "event."));
  ui::setHelp(to_, tr("The last day of the period mapped (UTC), included. "
                      "A window that would end after the last event of the "
                      "period is not taken. Default: the day of the last "
                      "kept event."));
  ui::setHelp(windowDays_,
              tr("How many days each map covers. Longer windows hold more "
                 "events and give smoother maps, but show changes later. "
                 "Default: 90 days."));
  ui::setHelp(shiftDays_,
              tr("How many days each window starts after the one before; "
                 "a shorter shift gives more maps, which overlap more. "
                 "Default: 7 days."));
  ui::setHelp(gridDeg_,
              tr("The size of the cells the events are counted in, in "
                 "degrees of latitude and longitude. Smaller cells show "
                 "more detail but need more events: a window with fewer "
                 "than 4 filled cells gets no map. Default: 0.1°."));
  ui::setHelp(scale_,
              tr("Common: one colour scale for every window (the largest "
                 "cell count of any window, on SYAS's grid of Turkey), so "
                 "the maps can be compared with each other. Each window its "
                 "own: the colours run up to the window's own largest "
                 "value, which shows where each window clusters. Default: "
                 "common."));
  ui::setHelp(maxDensity_,
              tr("Caps the top of the colour scale at this value (events "
                 "per cell): denser places all get the darkest colour and "
                 "weaker clusters show better. 0 (none): no cap, the "
                 "default."));
  ui::setHelp(minMag_,
              tr("Leaves out the events below this magnitude before "
                 "counting. 0 (none): every kept event is counted, the "
                 "default."));
  ui::setHelp(layer_, tr("Shows the current window's density layer over "
                         "the map, with its colour scale; off, the map shows "
                         "the area and the hot spots only."));
  run_->setToolTip(ui::helpText(
      tr("Computes a map for every window of the period, in the "
         "background; the jobs panel shows its progress.")));
  stop_->setToolTip(ui::helpText(tr("Stops the run; nothing is kept.")));
  slider_->setToolTip(ui::helpText(tr("The window shown on the map.")));
  play_->setToolTip(ui::helpText(
      tr("Plays the windows one after the other; press again to pause.")));
  saveMaps_->setToolTip(ui::helpText(
      tr("Saves the map of every window that has one as a picture "
         "(NNN.png, 1600 × 1200, numbered as the windows) in a folder you "
         "choose, with the dates and the colour scale on it.")));
  saveGrids_->setToolTip(ui::helpText(
      tr("Saves each window's grid as maps_data/NNN.npy, the windows as "
         "windows.csv and the three densest cells of each as hotspots.csv, "
         "in SYAS's formats, in a folder you choose.")));
  updateSource();
  updateControls();
  refreshMap();
  if (hasResult() && !runJob_)
    status_->setText(summaryText());
}

} // namespace skg
