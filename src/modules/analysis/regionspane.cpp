#include "modules/analysis/regionspane.h"

#include "api/backend.h"
#include "api/jobsservice.h"
#include "core/ui.h"
#include "jobs/job.h"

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
#include "core/card.h"
#include "core/stepstrip.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/analysis/figureview.h"
#include "studyui/contextbar.h"

namespace skg {

using namespace analysis;

QLabel *RegionsPane::label(const char *source) {
  auto *l = new QLabel(this);
  labels_.emplace_back(l, source);
  return l;
}

RegionsPane::RegionsPane(AppContext ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx), cat_(&ctx.api->catalog()) {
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
  connect(stop_, &QPushButton::clicked, cat_,
          &api::CatalogService::stopRegions);
  connect(open_, &QPushButton::clicked, this, [this] {
    const QString dir =
        cat_->regionsDone() ? cat_->regionsOutDir() : outDir_->text().trimmed();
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
      cat_->setFaults(p);
    }
  });
  connect(faults_, &QLineEdit::editingFinished, this,
          [this] { cat_->setFaults(faults_->text()); });
  connect(cat_, &api::CatalogService::faultsChanged, this, [this] {
    const QString p = cat_->savedFaultsPath();
    if (faults_->text() != p)
      faults_->setText(p);
  });
  connect(cat_, &api::CatalogService::catalogChanged, this,
          &RegionsPane::refresh);
  connect(cat_, &api::CatalogService::selectionChanged, this,
          &RegionsPane::refresh);
  connect(cat_, &api::CatalogService::regionsChanged, this,
          &RegionsPane::runChanged);

  // --- the settings as last used
  // ----------------------------------------------
  const api::CatalogService::RegionsSettings rs = cat_->regionsSettings();
  methods_->setCurrentIndex(rs.methods);
  regions_->setValue(rs.regions);
  gridRows_->setValue(rs.gridRows);
  gridCols_->setValue(rs.gridCols);
  iterations_->setValue(rs.iterations);
  quantile_->setValue(rs.quantile);
  seed_->setValue(rs.seed);
  area_->setText(rs.area);
  marker_->setChecked(rs.marker);
  markerLat_->setValue(rs.markerLat);
  markerLon_->setValue(rs.markerLon);
  markerLabel_->setText(rs.markerLabel);
  provincesEdit_->setText(rs.provinces);
  citiesEdit_->setText(rs.cities);
  showCountries_->setChecked(rs.showCountries);
  showFaults_->setChecked(rs.showFaults);
  showCities_->setChecked(rs.showCities);
  maps_->setChecked(rs.maps);
  dpi_->setValue(rs.dpi);
  svg_->setChecked(rs.svg);
  outDir_->setText(rs.outDir);
  faults_->setText(cat_->savedFaultsPath());
  retranslate();
  updateControls();
}

api::CatalogService::RegionsSettings RegionsPane::settings() const {
  api::CatalogService::RegionsSettings rs;
  rs.methods = methods_->currentIndex();
  rs.regions = regions_->value();
  rs.gridRows = gridRows_->value();
  rs.gridCols = gridCols_->value();
  rs.iterations = iterations_->value();
  rs.quantile = quantile_->value();
  rs.seed = seed_->value();
  rs.area = area_->text();
  rs.marker = marker_->isChecked();
  rs.markerLat = markerLat_->value();
  rs.markerLon = markerLon_->value();
  rs.markerLabel = markerLabel_->text();
  rs.provinces = provincesEdit_->text();
  rs.cities = citiesEdit_->text();
  rs.showCountries = showCountries_->isChecked();
  rs.showFaults = showFaults_->isChecked();
  rs.showCities = showCities_->isChecked();
  rs.maps = maps_->isChecked();
  rs.dpi = dpi_->value();
  rs.svg = svg_->isChecked();
  rs.outDir = outDir_->text();
  return rs;
}

void RegionsPane::say(const QString &message, bool warning) {
  status_->setText(message);
  status_->setStyleSheet(warning ? QStringLiteral("color: #a00;") : QString());
}

void RegionsPane::refresh() {
  const api::CatalogService &c = *cat_;
  if (c.events()->empty() && c.file().isEmpty())
    catalog_->setText(tr("Choose a catalog in the Catalog step; the "
                         "epicentres of the events it keeps are what is "
                         "split into regions."));
  else if (c.selectionReady() && !c.events()->empty())
    catalog_->setText(tr("Catalog: %1 · the %n event(s) the Catalog step "
                         "keeps (%2).",
                         nullptr, int(c.kept()->size()))
                          .arg(c.name(), c.filter().text()));
  else
    catalog_->setText(tr("Catalog: %1")
                          .arg(c.name().isEmpty()
                                   ? QFileInfo(c.file()).fileName()
                                   : c.name()));
  updateControls();
  showStatus();
  if (c.regionsDone())
    showResult();
}

void RegionsPane::updateControls() {
  const bool idle = !cat_->regionsRunning();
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
  start_->setEnabled(idle && cat_->canRunRegions());
  stop_->setEnabled(!idle);
  continue_->setEnabled(!selectedRegionCatalog().isEmpty());
}

void RegionsPane::run() {
  if (cat_->regionsRunning())
    return;
  api::Error e;
  // Reading the province and city layers can take a moment.
  QGuiApplication::setOverrideCursor(Qt::WaitCursor);
  const quint64 id = cat_->runRegions(settings(), &e);
  QGuiApplication::restoreOverrideCursor();
  if (!id) {
    say(e.message, true);
    return;
  }
  log_->clear();
  logged_ = id;
  if (Job *job = ctx_.api->jobs().find(id))
    connect(job, &Job::lineReceived, this, [this, id](const QString &l) {
      if (logged_ == id)
        log_->appendPlainText(l);
    });
  say(cat_->regionsMessage());
  updateControls();
}

void RegionsPane::runChanged() {
  if (cat_->regionsRunning()) {
    updateControls();
    showStatus();
    return;
  }
  if (cat_->regionsDone())
    showResult();
  showStatus();
  say(cat_->regionsMessage(), cat_->regionsMessageIsWarning());
  updateControls();
}

void RegionsPane::showResult() {
  const QLocale locale;
  const QList<api::CatalogService::RegionRow> rows = cat_->regionRows();
  table_->setRowCount(int(rows.size()));
  int row = 0;
  for (const api::CatalogService::RegionRow &r : rows) {
    const QStringList cells{r.method,
                            QString::number(r.id),
                            QStringLiteral("%1°N, %2°E")
                                .arg(r.centerLat, 0, 'f', 4)
                                .arg(r.centerLon, 0, 'f', 4),
                            QStringLiteral("%1 – %2")
                                .arg(r.latMin, 0, 'f', 4)
                                .arg(r.latMax, 0, 'f', 4),
                            QStringLiteral("%1 – %2")
                                .arg(r.lonMin, 0, 'f', 4)
                                .arg(r.lonMax, 0, 'f', 4),
                            locale.toString(r.count),
                            r.file};
    for (int c = 0; c < cells.size(); ++c) {
      auto *item = new QTableWidgetItem(cells[c]);
      if (c == 1 || c == 5)
        item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
      table_->setItem(row, c, item);
    }
    ++row;
  }
  table_->resizeColumnsToContents();

  // The maps on offer: one per method, then the two study-area maps.
  const int keep = mapChoice_->currentData().toInt();
  const QSignalBlocker block(mapChoice_);
  mapChoice_->clear();
  for (const auto &m : cat_->regionMaps())
    mapChoice_->addItem(m.second, m.first);
  mapChoice_->setVisible(true);
  const int at = mapChoice_->findData(keep);
  mapChoice_->setCurrentIndex(at >= 0 ? at : 0);
  showMap();
}

void RegionsPane::showMap() {
  api::CatalogService::Figure f;
  f.kind = api::CatalogService::Figure::Kind::Region;
  f.map = mapChoice_->currentData().toInt();
  api::CatalogService::FigureFile out;
  if (mapChoice_->count() > 0 &&
      cat_->renderFigure(f, QString(), false, 2.0, &out, nullptr))
    view_->setFile(out.path);
  else
    view_->clearFigure();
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
  faults_->setPlaceholderText(
      tr("MTA active fault shapefile (.shp), optional"));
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
  const QList<QTableWidgetItem *> items = table_->selectedItems();
  if (items.isEmpty())
    return {};
  return cat_->regionCatalog(items.first()->row(), name);
}

void RegionsPane::showStatus() {
  if (!isVisible())
    return;
  ContextBar *bar = ContextBar::forWidget(this);
  if (!bar)
    return;
  bar->setStationVisible(false);
  if (cat_->regionsRunning())
    bar->setStatus(tr("running"), Pill::Kind::Running);
  else if (cat_->regionsDone())
    bar->setStatus(tr("%n region(s)", nullptr, int(cat_->regionRows().size())),
                   Pill::Kind::Ok);
  else
    bar->setStatus(tr("not run yet"), Pill::Kind::Missing);
}

void RegionsPane::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  cat_->want();
  cat_->setFaults(faults_->text());
  showStatus();
}

} // namespace skg
