#include "modules/analysis/regionspane.h"

#include "core/ui.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <initializer_list>

#include "analysis/regionmap.h"
#include "analysis/shapefile.h"
#include "cbi/zones.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/analysis/figureview.h"
#include "core/card.h"
#include "core/stepstrip.h"
#include "studyui/contextbar.h"

namespace skg {

using namespace analysis;

namespace {
QString key(const char *name) {
  return QStringLiteral("analysis/regions/") + QLatin1String(name);
}

// The shipped fault layer (EFSM20 fault sources, a data file beside the
// program) as map lines. Throws when the file is not installed.
std::shared_ptr<const std::vector<FaultLine>> shippedFaults() {
  static std::shared_ptr<const std::vector<FaultLine>> lines;
  if (!lines) {
    auto out = std::make_shared<std::vector<FaultLine>>();
    for (const cbi::FaultZone::Segment &s : cbi::shippedFaults().segments)
      out->push_back(
          {{QPointF(s.lon0, s.lat0), QPointF(s.lon1, s.lat1)}, QString()});
    lines = out;
  }
  return lines;
}
} // namespace

QLabel *RegionsPane::label(const char *source) {
  auto *l = new QLabel(this);
  labels_.emplace_back(l, source);
  return l;
}

RegionsPane::RegionsPane(AnalysisShared *shared, QWidget *parent)
    : QWidget(parent), shared_(shared), ctx_(shared->ctx),
      state_(shared->state) {
  setObjectName(QStringLiteral("regionsStep"));
  strip_ = new StepStrip(this);
  continue_ = strip_->addButton(QString(), ui::Look::Dark);
  continue_->setObjectName(QStringLiteral("continueWithRegion"));
  settingsCard_ = new Card(this);
  settingsCard_->setIcon(QStringLiteral("ml"));
  resultsCard_ = new Card(this);
  resultsCard_->setIcon(QStringLiteral("map"));
  auto row = [this](std::initializer_list<QWidget *> widgets) {
    auto *w = new QWidget(this);
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    for (QWidget *x : widgets)
      l->addWidget(x, qobject_cast<QLineEdit *>(x) ? 1 : 0);
    return w;
  };
  auto browseButton = [this] {
    auto *b = new QPushButton(QStringLiteral("…"), this);
    b->setFixedWidth(32);
    return b;
  };

  // --- method ---------------------------------------------------------------
  methods_ = new QComboBox(this);
  methods_->addItem(QString());
  methods_->addItem(QString());
  methods_->addItem(QString());
  regions_ = new QSpinBox(this);
  regions_->setRange(1, 20);
  regions_->setValue(5);
  gridRows_ = new QSpinBox(this);
  gridRows_->setRange(2, 40);
  gridRows_->setValue(10);
  gridCols_ = new QSpinBox(this);
  gridCols_->setRange(2, 40);
  gridCols_->setValue(10);
  iterations_ = new QSpinBox(this);
  iterations_->setRange(100, 1000000);
  iterations_->setSingleStep(1000);
  iterations_->setValue(5000);
  quantile_ = new QDoubleSpinBox(this);
  quantile_->setRange(0.01, 1.0);
  quantile_->setSingleStep(0.05);
  quantile_->setDecimals(2);
  quantile_->setValue(0.15);
  seed_ = new QSpinBox(this);
  seed_->setRange(0, 2147483647);
  seed_->setValue(42);
  methodHeading_ = new QLabel(this);
  methodHeading_->setObjectName(QStringLiteral("sectionHeading"));
  auto *methodForm = new QFormLayout;
  methodForm->addRow(label(QT_TR_NOOP("Methods")), methods_);
  methodForm->addRow(label(QT_TR_NOOP("Regions (SOM)")), regions_);
  methodForm->addRow(
      label(QT_TR_NOOP("Map before Mean Shift")),
      row({gridRows_, new QLabel(QStringLiteral("×"), this), gridCols_}));
  methodForm->addRow(label(QT_TR_NOOP("Mean Shift quantile")), quantile_);
  methodForm->addRow(label(QT_TR_NOOP("Training iterations")), iterations_);
  methodForm->addRow(label(QT_TR_NOOP("Random seed")), seed_);

  // --- maps -----------------------------------------------------------------
  area_ = new QLineEdit(this);
  marker_ = new QCheckBox(this);
  markerLat_ = new QDoubleSpinBox(this);
  markerLat_->setRange(-90, 90);
  markerLat_->setDecimals(4);
  markerLon_ = new QDoubleSpinBox(this);
  markerLon_->setRange(-180, 180);
  markerLon_->setDecimals(4);
  markerLabel_ = new QLineEdit(this);
  provincesEdit_ = new QLineEdit(this);
  provincesBrowse_ = browseButton();
  citiesEdit_ = new QLineEdit(this);
  citiesBrowse_ = browseButton();
  showCountries_ = new QCheckBox(this);
  showCountries_->setChecked(true);
  showFaults_ = new QCheckBox(this);
  showFaults_->setChecked(true);
  showCities_ = new QCheckBox(this);
  showCities_->setChecked(true);
  maps_ = new QCheckBox(this);
  maps_->setChecked(true);
  dpi_ = new QSpinBox(this);
  dpi_->setRange(50, 600);
  dpi_->setSingleStep(50);
  dpi_->setValue(200);
  svg_ = new QCheckBox(this);
  faults_ = new QLineEdit(this);
  faults_->setObjectName(QStringLiteral("regionsFaults"));
  faultsBrowse_ = browseButton();
  mapHeading_ = new QLabel(this);
  mapHeading_->setObjectName(QStringLiteral("sectionHeading"));
  auto *mapForm = new QFormLayout;
  mapForm->addRow(label(QT_TR_NOOP("Area name")), area_);
  mapForm->addRow(marker_, row({markerLat_, markerLon_, markerLabel_}));
  mapForm->addRow(label(QT_TR_NOOP("Provinces")),
                  row({provincesEdit_, provincesBrowse_}));
  mapForm->addRow(label(QT_TR_NOOP("Cities")),
                  row({citiesEdit_, citiesBrowse_}));
  mapForm->addRow(label(QT_TR_NOOP("Fault lines")),
                  row({faults_, faultsBrowse_}));
  mapForm->addRow(label(QT_TR_NOOP("Layers")),
                  row({showCountries_, showFaults_, showCities_}));
  mapForm->addRow(maps_, row({dpi_, svg_}));

  outDir_ = new QLineEdit(this);
  outBrowse_ = browseButton();
  start_ = new QPushButton(this);
  stop_ = new QPushButton(this);
  open_ = new QPushButton(this);
  catalog_ = new QLabel(this);
  catalog_->setWordWrap(true);
  status_ = new QLabel(this);
  status_->setWordWrap(true);
  auto *outForm = new QFormLayout;
  outForm->addRow(label(QT_TR_NOOP("Output folder")),
                  row({outDir_, outBrowse_}));
  auto *buttons = new QHBoxLayout;
  buttons->addWidget(start_);
  buttons->addWidget(stop_);
  buttons->addStretch(1);
  buttons->addWidget(open_);

  QVBoxLayout *settingsLayout = settingsCard_->body();
  settingsLayout->addWidget(catalog_);
  settingsLayout->addWidget(methodHeading_);
  settingsLayout->addLayout(methodForm);
  settingsLayout->addWidget(mapHeading_);
  settingsLayout->addLayout(mapForm);
  settingsLayout->addLayout(outForm);
  settingsLayout->addLayout(buttons);
  settingsLayout->addWidget(status_);
  settingsLayout->addStretch(1);
  auto *scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setMinimumWidth(400);
  scroll->setMaximumWidth(480);
  {
    // A holder between the scroll area and the card: the style sheet makes
    // a scroll area's own widget transparent.
    auto *holder = new QWidget(scroll);
    auto *hl = new QVBoxLayout(holder);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->addWidget(settingsCard_);
    scroll->setWidget(holder);
  }

  // --- results --------------------------------------------------------------
  table_ = new QTableWidget(this);
  table_->setColumnCount(7);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->verticalHeader()->setVisible(false);
  table_->horizontalHeader()->setStretchLastSection(true);
  log_ = new QPlainTextEdit(this);
  log_->setReadOnly(true);
  log_->setMaximumBlockCount(2000);
  mapChoice_ = new QComboBox(this);
  view_ = new FigureView(this);
  table_->setObjectName(QStringLiteral("regionsTable"));
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  resultsCard_->addAction(mapChoice_);
  mapChoice_->setVisible(false); // until a run has maps
  auto *right = new QSplitter(Qt::Vertical, resultsCard_);
  right->addWidget(view_);
  right->addWidget(table_);
  right->addWidget(log_);
  right->setStretchFactor(0, 4);
  right->setStretchFactor(1, 2);
  right->setStretchFactor(2, 1);
  resultsCard_->body()->addWidget(right, 1);
  auto *cards = new QHBoxLayout;
  cards->setSpacing(20);
  cards->addWidget(scroll);
  cards->addWidget(resultsCard_, 1);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(16);
  layout->addWidget(strip_);
  layout->addLayout(cards, 1);

  // --- behaviour ------------------------------------------------------------
  connect(methods_, &QComboBox::currentIndexChanged, this,
          &RegionsPane::updateControls);
  connect(marker_, &QCheckBox::toggled, this, &RegionsPane::updateControls);
  connect(maps_, &QCheckBox::toggled, this, &RegionsPane::updateControls);
  connect(provincesBrowse_, &QPushButton::clicked, this, [this] {
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Choose the province boundaries"), QDir::homePath(),
        tr("Shapefiles (*.shp);;All files (*)"));
    if (!p.isEmpty())
      provincesEdit_->setText(p);
  });
  connect(citiesBrowse_, &QPushButton::clicked, this, [this] {
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Choose a city list"), QDir::homePath(),
        tr("City lists (*.csv);;All files (*)"));
    if (!p.isEmpty())
      citiesEdit_->setText(p);
  });
  connect(outBrowse_, &QPushButton::clicked, this, [this] {
    const QString p = QFileDialog::getExistingDirectory(
        this, tr("Choose the output folder"),
        outDir_->text().isEmpty() ? QDir::homePath() : outDir_->text());
    if (!p.isEmpty())
      outDir_->setText(p);
  });
  connect(start_, &QPushButton::clicked, this, &RegionsPane::run);
  connect(stop_, &QPushButton::clicked, this, [this] {
    if (running_)
      running_->cancel();
  });
  connect(open_, &QPushButton::clicked, this, [this] {
    const QString dir =
        run_ && run_->done ? run_->result.outDir : outDir_->text().trimmed();
    if (!dir.isEmpty() && QFileInfo(dir).isDir())
      QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
  });
  connect(mapChoice_, &QComboBox::currentIndexChanged, this,
          &RegionsPane::showMap);
  connect(table_, &QTableWidget::itemSelectionChanged, this,
          &RegionsPane::updateControls);
  connect(continue_, &QPushButton::clicked, this, [this] {
    QString name;
    const QString path = selectedRegionCatalog(&name);
    if (!path.isEmpty() && ctx_.nav)
      ctx_.nav->show(QStringLiteral("indicators"),
                     {{QStringLiteral("regionCatalog"), path},
                      {QStringLiteral("regionName"), name}});
  });
  connect(faultsBrowse_, &QPushButton::clicked, this, [this] {
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Choose the fault shapefile"), QDir::homePath(),
        tr("Shapefiles (*.shp);;All files (*)"));
    if (!p.isEmpty()) {
      faults_->setText(p);
      if (shared_)
        shared_->setFaults(p);
    }
  });
  connect(faults_, &QLineEdit::editingFinished, this, [this] {
    if (shared_)
      shared_->setFaults(faults_->text());
  });
  connect(shared, &AnalysisShared::faultsChanged, this, [this] {
    const QString p =
        ctx_.settings->value(QStringLiteral("analysis/faults")).toString();
    if (faults_->text() != p)
      faults_->setText(p);
  });
  connect(shared, &AnalysisShared::catalogChanged, this, &RegionsPane::refresh);
  connect(shared, &AnalysisShared::selectionChanged, this,
          &RegionsPane::refresh);

  // --- saved settings -------------------------------------------------------
  QSettings &s = *ctx_.settings;
  methods_->setCurrentIndex(
      std::clamp(s.value(key("methods"), 0).toInt(), 0, 2));
  regions_->setValue(s.value(key("regions"), 5).toInt());
  gridRows_->setValue(s.value(key("gridRows"), 10).toInt());
  gridCols_->setValue(s.value(key("gridCols"), 10).toInt());
  iterations_->setValue(s.value(key("iterations"), 5000).toInt());
  quantile_->setValue(s.value(key("quantile"), 0.15).toDouble());
  seed_->setValue(s.value(key("seed"), 42).toInt());
  area_->setText(s.value(key("area")).toString());
  marker_->setChecked(s.value(key("marker"), false).toBool());
  markerLat_->setValue(s.value(key("markerLat"), 0.0).toDouble());
  markerLon_->setValue(s.value(key("markerLon"), 0.0).toDouble());
  markerLabel_->setText(s.value(key("markerLabel")).toString());
  provincesEdit_->setText(s.value(key("provinces")).toString());
  citiesEdit_->setText(s.value(key("cities")).toString());
  showCountries_->setChecked(s.value(key("showCountries"), true).toBool());
  showFaults_->setChecked(s.value(key("showFaults"), true).toBool());
  showCities_->setChecked(s.value(key("showCities"), true).toBool());
  maps_->setChecked(s.value(key("maps"), true).toBool());
  dpi_->setValue(s.value(key("dpi"), 200).toInt());
  svg_->setChecked(s.value(key("svg"), false).toBool());
  outDir_->setText(
      s.value(key("outDir"), QDir::home().filePath(QStringLiteral("regions")))
          .toString());
  faults_->setText(s.value(QStringLiteral("analysis/faults")).toString());
  retranslate();
  updateControls();
}

void RegionsPane::save() {
  QSettings &s = *ctx_.settings;
  s.setValue(key("methods"), methods_->currentIndex());
  s.setValue(key("regions"), regions_->value());
  s.setValue(key("gridRows"), gridRows_->value());
  s.setValue(key("gridCols"), gridCols_->value());
  s.setValue(key("iterations"), iterations_->value());
  s.setValue(key("quantile"), quantile_->value());
  s.setValue(key("seed"), seed_->value());
  s.setValue(key("area"), area_->text());
  s.setValue(key("marker"), marker_->isChecked());
  s.setValue(key("markerLat"), markerLat_->value());
  s.setValue(key("markerLon"), markerLon_->value());
  s.setValue(key("markerLabel"), markerLabel_->text());
  s.setValue(key("provinces"), provincesEdit_->text());
  s.setValue(key("cities"), citiesEdit_->text());
  s.setValue(key("showCountries"), showCountries_->isChecked());
  s.setValue(key("showFaults"), showFaults_->isChecked());
  s.setValue(key("showCities"), showCities_->isChecked());
  s.setValue(key("maps"), maps_->isChecked());
  s.setValue(key("dpi"), dpi_->value());
  s.setValue(key("svg"), svg_->isChecked());
  s.setValue(key("outDir"), outDir_->text());
}

void RegionsPane::say(const QString &message, bool warning) {
  status_->setText(message);
  status_->setStyleSheet(warning ? QStringLiteral("color: #a00;") : QString());
}

void RegionsPane::refresh() {
  const AnalysisState &s = *state_;
  if (s.events.empty() && s.catalogFile.isEmpty())
    catalog_->setText(tr("Choose a catalog in the Catalog step; the "
                         "epicentres of the events it keeps are what is "
                         "split into regions."));
  else if (s.selectionReady && !s.events.empty())
    catalog_->setText(tr("Catalog: %1 · the %n event(s) the Catalog step "
                         "keeps (%2).",
                         nullptr, int(s.selected.size()))
                          .arg(s.catalogName, s.filter.text()));
  else
    catalog_->setText(tr("Catalog: %1").arg(s.catalogName.isEmpty()
                                                ? QFileInfo(s.catalogFile)
                                                      .fileName()
                                                : s.catalogName));
  updateControls();
  showStatus();
  if (run_ && run_->done) {
    run_->options.lang = s.lang;
    view_->update();
    showResult();
  }
}

void RegionsPane::updateControls() {
  const bool idle = running_ == nullptr;
  const int m = methods_->currentIndex(); // 0 both, 1 SOM, 2 hybrid
  regions_->setEnabled(m != 2);
  gridRows_->setEnabled(m != 1);
  gridCols_->setEnabled(m != 1);
  quantile_->setEnabled(m != 1);
  markerLat_->setEnabled(marker_->isChecked());
  markerLon_->setEnabled(marker_->isChecked());
  markerLabel_->setEnabled(marker_->isChecked());
  dpi_->setEnabled(maps_->isChecked());
  svg_->setEnabled(maps_->isChecked());
  const AnalysisState &st = *state_;
  start_->setEnabled(idle && (!st.catalogFile.isEmpty() ||
                              (st.selectionReady && !st.selected.empty())));
  stop_->setEnabled(!idle);
  continue_->setEnabled(!selectedRegionCatalog().isEmpty());
}

bool RegionsPane::options(RegionRunOptions *o, QString *error) {
  const AnalysisState &s = *state_;
  o->outDir = outDir_->text().trimmed();
  if (o->outDir.isEmpty()) {
    *error = tr("Choose an output folder.");
    return false;
  }
  // The events the Catalog step keeps, written beside the results, when
  // they are not simply the catalog file (a filter, or the built-in list).
  selection_.reset();
  if (s.selectionReady && !s.selected.empty() &&
      (s.filter.active() || s.catalogFile.isEmpty() ||
       s.catalogSource == CatalogSource::BuiltIn)) {
    selection_ =
        std::make_shared<const std::vector<analysis::Event>>(s.selected);
    o->catalogPath =
        QDir(o->outDir).filePath(QStringLiteral("catalog_selection.csv"));
  } else if (!s.catalogFile.isEmpty()) {
    o->catalogPath = s.catalogFile;
  } else {
    *error = tr("Choose a catalog in the Catalog step first.");
    return false;
  }
  const int m = methods_->currentIndex();
  o->som = m != 2;
  o->somMeanShift = m != 1;
  o->regions = regions_->value();
  o->gridRows = gridRows_->value();
  o->gridCols = gridCols_->value();
  o->iterations = iterations_->value();
  o->quantile = quantile_->value();
  o->seed = static_cast<quint64>(seed_->value());
  o->areaName = area_->text().trimmed();
  o->lang = s.lang;
  o->maps = maps_->isChecked();
  o->svg = svg_->isChecked();
  o->dpi = dpi_->value();
  if (marker_->isChecked())
    o->marker = MapMarker{markerLat_->value(), markerLon_->value(),
                          markerLabel_->text().trimmed()};
  try {
    const QString provinces = provincesEdit_->text().trimmed();
    if (provinces != provincesPath_) {
      provinces_.reset();
      if (!provinces.isEmpty())
        provinces_ =
            std::make_shared<const ShapeLayer>(readShapefile(provinces));
      provincesPath_ = provinces;
    }
    const QString cities = citiesEdit_->text().trimmed();
    if (cities != citiesPath_ || (cities.isEmpty() && cities_.empty())) {
      cities_ = cities.isEmpty() ? eafzCities() : loadCities(cities);
      citiesPath_ = cities;
    }
  } catch (const std::exception &e) {
    provincesPath_ = QStringLiteral("\n"); // read again next time
    citiesPath_ = QStringLiteral("\n");
    *error = QString::fromUtf8(e.what());
    return false;
  }
  o->provinces = provinces_;
  o->provincesSource = provinces_ ? provincesPath_ : QString();
  if (showCities_->isChecked()) {
    o->cities = cities_;
    o->citiesSource = citiesPath_.isEmpty()
                          ? QStringLiteral("built-in (16 cities, EAFZ)")
                          : citiesPath_;
  }
  if (showCountries_->isChecked()) {
    o->countries = std::shared_ptr<const ShapeLayer>(&shippedCountries(),
                                                     [](const ShapeLayer *) {});
    o->countriesSource =
        QStringLiteral("shipped (Natural Earth 5.1.1, 10m countries, tur)");
  }
  if (showFaults_->isChecked()) {
    if (!s.faults.empty()) {
      o->faults =
          std::make_shared<const std::vector<FaultLine>>(faultLines(s.faults));
      o->faultsSource = s.faultsPath;
    } else {
      // Not an active fault map: the maps say so in the legend and carry
      // the attribution. A missing file stops the run with the reason.
      try {
        o->faults = shippedFaults();
      } catch (const std::exception &e) {
        *error = tr("The shipped fault layer could not be read: %1. Untick "
                    "\"faults\" to run without it.")
                     .arg(QString::fromUtf8(e.what()));
        return false;
      }
      o->faultsSource = QStringLiteral(
          "shipped (EFSM20 seismogenic fault sources, CC BY 4.0, "
          "doi:10.13127/efsm20)");
      o->faultsLabel = cbi::shippedFaultsLabel(o->lang);
      o->faultsCredit = cbi::shippedFaultsCredit(o->lang);
    }
  }
  return true;
}

void RegionsPane::run() {
  if (running_)
    return;
  auto next = std::make_shared<Run>();
  QString error;
  QGuiApplication::setOverrideCursor(Qt::WaitCursor);
  const bool ok = options(&next->options, &error);
  QGuiApplication::restoreOverrideCursor();
  if (!ok) {
    say(error, true);
    return;
  }
  save();
  log_->clear();
  const RegionRunOptions &o = next->options;
  const auto selection = selection_;
  auto *job = new TaskJob(
      tr("Regions %1").arg(QFileInfo(o.catalogPath).completeBaseName()),
      QStringLiteral("analysis"),
      o.som && o.somMeanShift ? tr("SOM and SOM + Mean Shift")
      : o.som                 ? tr("SOM, %n region(s)", nullptr, o.regions)
                              : tr("SOM + Mean Shift"),
      [next, selection](TaskContext &ctx) -> int {
        if (selection) {
          try {
            QDir().mkpath(next->options.outDir);
            writeAfadCsv(*selection, next->options.catalogPath);
            ctx.log(QStringLiteral("%1 events -> %2")
                        .arg(selection->size())
                        .arg(next->options.catalogPath));
          } catch (const std::exception &e) {
            ctx.log(QStringLiteral("[ERROR] ") + QString::fromUtf8(e.what()));
            return 1;
          }
        }
        RegionRunHooks hooks;
        hooks.log = [&](const QString &m) { ctx.log(m); };
        hooks.shouldStop = [&] { return ctx.cancelled(); };
        hooks.progress = [&](int done, int total, const QString &what) {
          if (total > 0)
            ctx.progress(double(done) / total, what);
        };
        try {
          next->result = runRegions(next->options, hooks);
          next->done = true;
          return next->result.stopped ? 1 : 0;
        } catch (const std::exception &e) {
          ctx.log(QStringLiteral("[ERROR] ") + QString::fromUtf8(e.what()));
          return 1;
        }
      });
  running_ = ctx_.jobs->add(job);
  connect(running_, &Job::lineReceived, this,
          [this](const QString &l) { log_->appendPlainText(l); });
  connect(running_, &Job::stateChanged, this, [this, next] {
    if (!running_ || running_->state() == Job::State::Running ||
        running_->state() == Job::State::Queued)
      return;
    const bool ok = running_->state() == Job::State::Done;
    running_ = nullptr;
    if (next->done)
      run_ = next;
    finished(ok);
  });
  say(tr("Running…"));
  updateControls();
}

void RegionsPane::finished(bool ok) {
  if (run_ && run_->done)
    showResult();
  showStatus();
  say(ok ? tr("Done: %1").arg(run_ ? run_->result.outDir : QString())
         : tr("The run did not finish; see the log."),
      !ok);
  updateControls();
}

void RegionsPane::showResult() {
  const QLocale locale;
  const RegionRunResult &r = run_->result;
  int rows = 0;
  for (const Regions &g : r.results)
    rows += static_cast<int>(g.regions.size());
  table_->setRowCount(rows);
  int row = 0;
  for (const Regions &g : r.results)
    for (const RegionSummary &s : g.regions) {
      const QStringList cells{g.method == RegionMethod::Som
                                  ? QStringLiteral("SOM")
                                  : QStringLiteral("SOM–Mean Shift"),
                              QString::number(s.id),
                              QStringLiteral("%1°N, %2°E")
                                  .arg(s.center[0], 0, 'f', 4)
                                  .arg(s.center[1], 0, 'f', 4),
                              QStringLiteral("%1 – %2")
                                  .arg(s.latMin, 0, 'f', 4)
                                  .arg(s.latMax, 0, 'f', 4),
                              QStringLiteral("%1 – %2")
                                  .arg(s.lonMin, 0, 'f', 4)
                                  .arg(s.lonMax, 0, 'f', 4),
                              locale.toString(s.count),
                              QString::fromLatin1("%1_region_%2.csv")
                                  .arg(methodPrefix(g.method))
                                  .arg(s.id)};
      for (int c = 0; c < cells.size(); ++c) {
        auto *item = new QTableWidgetItem(cells[c]);
        if (c == 1 || c == 5)
          item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table_->setItem(row, c, item);
      }
      ++row;
    }
  table_->resizeColumnsToContents();

  // The maps on offer: the two study-area maps, then one per method.
  const int keep = mapChoice_->currentData().toInt();
  const QSignalBlocker block(mapChoice_);
  mapChoice_->clear();
  for (int i = 0; i < static_cast<int>(r.results.size()); ++i)
    mapChoice_->addItem(r.results[static_cast<size_t>(i)].method ==
                                RegionMethod::Som
                            ? tr("Regions: SOM")
                            : tr("Regions: SOM + Mean Shift"),
                        i);
  mapChoice_->addItem(tr("Study area with faults and boundaries"), -1);
  mapChoice_->addItem(tr("Study area, events only"), -2);
  mapChoice_->setVisible(true);
  const int at = mapChoice_->findData(keep);
  mapChoice_->setCurrentIndex(at >= 0 ? at : 0);
  showMap();
}

void RegionsPane::showMap() {
  if (!run_ || !run_->done || !run_->result.table) {
    view_->clearFigure();
    return;
  }
  const std::shared_ptr<Run> run = run_;
  const int which = mapChoice_->currentData().toInt();
  view_->setFigure(
      [run, which](QPainter &p, const QRectF &rect) {
        const Regions *regions =
            which >= 0 && which < static_cast<int>(run->result.results.size())
                ? &run->result.results[static_cast<size_t>(which)]
                : nullptr;
        const RegionMapSpec spec = regionMapSpec(
            run->options, *run->result.table, regions, which != -2);
        drawRegionMap(p, rect, spec);
      },
      regionMapSize(100));
}

void RegionsPane::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void RegionsPane::retranslate() {
  for (const auto &l : labels_)
    l.first->setText(tr(l.second));
  strip_->setTitle(tr("Sub-regions with a neural network (SOM)"));
  strip_->setHint(tr("Choose a region in the table: the indicators are then "
                     "computed on its earthquakes only (the run writes a "
                     "catalog per region). Without one the whole area is "
                     "used."));
  continue_->setText(tr("Continue with the selected region →"));
  continue_->setToolTip(ui::helpText(
      tr("Opens the Indicators step with the chosen region's own catalog "
         "file, every event of it kept.")));
  settingsCard_->setTitle(tr("Regionalisation"));
  resultsCard_->setTitle(tr("Regions"));
  methodHeading_->setText(tr("Method"));
  mapHeading_->setText(tr("Maps"));
  faults_->setPlaceholderText(tr("MTA active fault shapefile (.shp), optional"));
  ui::setHelp({faults_, faultsBrowse_},
              tr("Optional: a shapefile (.shp with its .dbf) of fault "
                 "lines, such as MTA's active fault map, drawn on the maps. "
                 "Without one the shipped fault sources are drawn. The "
                 "Figures step uses the same file."));
  methods_->setItemText(0, tr("SOM and SOM + Mean Shift"));
  methods_->setItemText(1, tr("SOM (a fixed number of regions)"));
  methods_->setItemText(2, tr("SOM + Mean Shift (finds the number)"));
  ui::setHelp(methods_,
              tr("How the epicentres are grouped into regions. SOM (a "
                 "self-organising map) makes the number of regions you "
                 "ask for; SOM + Mean Shift first summarises the catalog "
                 "with a larger map and then finds the number of regions "
                 "itself from where the events are dense."));
  ui::setHelp(regions_,
              tr("For SOM: the number of units of the map. Each unit "
                 "becomes a region if events fall to it, so there can be "
                 "fewer regions than asked for. Default 5."));
  ui::setHelp({gridRows_, gridCols_},
              tr("For SOM + Mean Shift: rows and columns of the map that "
                 "summarises the catalog before Mean Shift groups its "
                 "units. Default 10 × 10."));
  ui::setHelp(quantile_,
              tr("For Mean Shift: the share of the map's units used as "
                 "neighbours when its bandwidth is estimated. A larger "
                 "value gives fewer, larger regions. Default 0.15."));
  ui::setHelp(iterations_,
              tr("How many training steps the self-organising maps take. "
                 "Applies to both methods. Default 5000."));
  ui::setHelp(seed_, tr("Starting value of the random numbers. The same "
                        "seed gives the same regions. Default 42."));
  area_->setPlaceholderText(
      tr("first line of the map titles, e.g. East Anatolian Fault Zone"));
  marker_->setText(tr("Marker"));
  ui::setHelp(area_, tr("The first line of the map titles, e.g. the name "
                        "of the fault zone."));
  ui::setHelp(marker_, tr("Adds one labelled point to the maps, for "
                          "example a station or a city."));
  ui::setHelp(markerLat_, tr("Latitude of the marker in degrees, north "
                             "positive."));
  ui::setHelp(markerLon_, tr("Longitude of the marker in degrees, east "
                             "positive."));
  ui::setHelp(markerLabel_, tr("The text written beside the marker."));
  ui::setHelp({provincesEdit_, provincesBrowse_},
              tr("Optional: a polygon shapefile (.shp) of province "
                 "boundaries, drawn on the maps."));
  ui::setHelp({citiesEdit_, citiesBrowse_},
              tr("Optional: a CSV of lat, lon, name for the city labels. "
                 "An align column with the word right puts a label left "
                 "of its point. Empty uses sixteen cities around the East "
                 "Anatolian Fault."));
  ui::setHelp(showCountries_, tr("Draws the country outlines shipped with "
                                 "the application (Natural Earth)."));
  ui::setHelp(showCities_, tr("Writes the city names on the maps."));
  ui::setHelp(maps_, tr("Writes the maps as PNG pictures into the output "
                        "folder. Unticked, only the region tables are "
                        "written."));
  ui::setHelp(dpi_, tr("Resolution of the PNG maps in dots per inch. Maps "
                       "are 12 × 10 inches, so 200 dpi gives 2400 × 2000 "
                       "pixels."));
  ui::setHelp({outDir_, outBrowse_},
              tr("Where the maps, the catalog of each region, the summary "
                 "table and the run record are written."));
  ui::setHelp(mapChoice_, tr("Which of the run's maps is shown: the study "
                             "area, or the regions of one method."));
  start_->setToolTip(ui::helpText(
      tr("Groups the epicentres of the events the Catalog step keeps into "
         "regions and draws the maps, as a job.")));
  stop_->setToolTip(ui::helpText(tr("Stops the run.")));
  markerLabel_->setPlaceholderText(tr("label"));
  provincesEdit_->setPlaceholderText(tr("province polygons (.shp), optional"));
  citiesEdit_->setPlaceholderText(
      tr("CSV of lat, lon, name; empty: 16 cities around the East Anatolian "
         "Fault"));
  showCountries_->setText(tr("countries"));
  showFaults_->setText(tr("faults"));
  ui::setHelp(showFaults_,
              tr("Draws the faults: the shapefile named above, or, when "
                 "none is, the shipped seismogenic "
                 "fault sources of EFSM20. Those are simplified sources of a "
                 "hazard model, not an active fault map; load the MTA "
                 "shapefile for detailed traces."));
  showCities_->setText(tr("cities"));
  maps_->setText(tr("Write PNG maps"));
  dpi_->setSuffix(tr(" dpi"));
  svg_->setText(tr("and SVG"));
  ui::setHelp(svg_, tr("Also writes an SVG vector copy beside every PNG. "
                       "Large for big catalogs."));
  start_->setText(tr("Run"));
  ui::setPrimary(start_);
  log_->setPlaceholderText(tr("The run log appears here."));
  stop_->setText(tr("Stop"));
  open_->setText(tr("Open output folder"));
  table_->setHorizontalHeaderLabels({tr("Method"), tr("Region"), tr("Centre"),
                                     tr("Latitude"), tr("Longitude"),
                                     tr("Events"), tr("File")});
  log_->setPlaceholderText(tr("The run log appears here."));
  refresh();
}

QString RegionsPane::selectedRegionCatalog(QString *name) const {
  if (!run_ || !run_->done)
    return {};
  const QList<QTableWidgetItem *> items = table_->selectedItems();
  if (items.isEmpty())
    return {};
  const int r = items.first()->row();
  const QTableWidgetItem *file = table_->item(r, 6);
  const QTableWidgetItem *method = table_->item(r, 0);
  const QTableWidgetItem *id = table_->item(r, 1);
  if (!file || !method || !id)
    return {};
  const QString path = QDir(run_->result.outDir).filePath(file->text());
  if (!QFileInfo::exists(path))
    return {};
  if (name)
    *name = tr("%1, region %2").arg(method->text(), id->text());
  return path;
}

void RegionsPane::showStatus() {
  if (!isVisible())
    return;
  ContextBar *bar = ContextBar::forWidget(this);
  if (!bar)
    return;
  bar->setStationVisible(false);
  if (running_)
    bar->setStatus(tr("running"), Pill::Kind::Running);
  else if (run_ && run_->done) {
    int n = 0;
    for (const Regions &g : run_->result.results)
      n += int(g.regions.size());
    bar->setStatus(tr("%n region(s)", nullptr, n), Pill::Kind::Ok);
  } else
    bar->setStatus(tr("not run yet"), Pill::Kind::Missing);
}

void RegionsPane::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  if (shared_) {
    shared_->ensureCatalog();
    shared_->setFaults(faults_->text());
  }
  showStatus();
}

} // namespace skg
