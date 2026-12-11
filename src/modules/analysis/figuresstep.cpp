#include "modules/analysis/figuresstep.h"

#include <QCheckBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "analysis/label.h"
#include "api/backend.h"
#include "core/card.h"
#include "core/defaults.h"
#include "core/stepstrip.h"
#include "core/ui.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/analysis/catalogpane.h"
#include "modules/analysis/figurespane.h"
#include "modules/analysis/gridpane.h"
#include "modules/analysis/labelspane.h"
#include "study/store.h"
#include "studyui/contextbar.h"
#include "studyui/studyinputs.h"

namespace skg {

namespace {
const QString kStations = QStringLiteral("analysis/stations");
} // namespace

FiguresStep::FiguresStep(AppContext ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx), cat_(&ctx.api->catalog()) {
  setObjectName(QStringLiteral("figuresStep"));
  strip_ = new StepStrip(this);
  toCatalog_ = strip_->addButton(QString(), ui::Look::Plain);
  toCatalog_->setObjectName(QStringLiteral("toCatalog"));

  inputsCard_ = new Card(this);
  inputsCard_->setIcon(QStringLiteral("station"));
  studyBar_ = new StudyInputsBar(
      ctx_.study, ctx_.settings, QStringLiteral("analysis/figures/useStudy"),
      StudyInputsBar::Needs::CaseAndStation, QString(), inputsCard_);
  studyBar_->setPickersVisible(false);
  follow_ = new QLabel(inputsCard_);
  follow_->setObjectName(QStringLiteral("cardText"));
  follow_->setWordWrap(true);
  const auto browse = [this](QLineEdit *&edit, QPushButton *&button) {
    edit = new QLineEdit(inputsCard_);
    button = new QPushButton(QStringLiteral("…"), inputsCard_);
    ui::setCompact(button);
    auto *w = new QWidget(inputsCard_);
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(edit, 1);
    l->addWidget(button);
    return w;
  };
  tableRow_ = browse(table_, tableBrowse_);
  table_->setObjectName(QStringLiteral("featureTable"));
  stationsRow_ = browse(stations_, stationsBrowse_);
  faultsRow_ = browse(faults_, faultsBrowse_);
  stationCode_ = new QLineEdit(inputsCard_);
  stationCode_->setObjectName(QStringLiteral("stationCode"));
  stationCode_->setMaximumWidth(90);
  manualPosition_ = new QCheckBox(inputsCard_);
  lat_ = new QDoubleSpinBox(inputsCard_);
  lat_->setRange(-90, 90);
  lat_->setDecimals(5);
  lon_ = new QDoubleSpinBox(inputsCard_);
  lon_->setRange(-180, 180);
  lon_->setDecimals(5);
  stationRow_ = new QWidget(inputsCard_);
  {
    auto *l = new QHBoxLayout(stationRow_);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(stationCode_);
    l->addWidget(manualPosition_);
    l->addWidget(lat_);
    l->addWidget(lon_);
    l->addStretch(1);
  }
  status_ = new QLabel(inputsCard_);
  status_->setObjectName(QStringLiteral("cardText"));
  status_->setWordWrap(true);
  form_ = new QFormLayout;
  form_->addRow(new QLabel(this), tableRow_);
  form_->addRow(new QLabel(this), stationsRow_);
  form_->addRow(new QLabel(this), stationRow_);
  form_->addRow(new QLabel(this), faultsRow_);
  inputsCard_->body()->addWidget(studyBar_);
  inputsCard_->body()->addWidget(follow_);
  inputsCard_->body()->addLayout(form_);
  inputsCard_->body()->addWidget(status_);

  catalogPane_ = new CatalogPane(cat_, this);
  labelsPane_ = new LabelsPane(cat_, this);
  figuresPane_ = new FiguresPane(cat_, this);
  gridPane_ = new GridPane(cat_, this);
  tabs_ = new QTabWidget(this);
  tabs_->setObjectName(QStringLiteral("figuresTabs"));
  tabs_->addTab(figuresPane_, QString());
  tabs_->addTab(catalogPane_, QString());
  tabs_->addTab(labelsPane_, QString());
  tabs_->addTab(gridPane_, QString());

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(16);
  layout->addWidget(strip_);
  layout->addWidget(inputsCard_);
  layout->addWidget(tabs_, 1);

  // --- behaviour ----------------------------------------------------------
  connect(tableBrowse_, &QPushButton::clicked, this, [this] {
    const QString start = table_->text().isEmpty()
                              ? QDir::homePath()
                              : QFileInfo(table_->text()).absolutePath();
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Choose a feature table"), start,
        tr("Feature tables (*.npy *.csv);;All files (*)"));
    if (!p.isEmpty()) {
      table_->setText(p);
      loadTable();
    }
  });
  connect(table_, &QLineEdit::editingFinished, this, &FiguresStep::loadTable);
  connect(stationsBrowse_, &QPushButton::clicked, this, [this] {
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Choose a station list"), QDir::homePath(),
        tr("Station lists (*.csv);;All files (*)"));
    if (!p.isEmpty()) {
      stations_->setText(p);
      ctx_.settings->setValue(kStations, p);
      resolveStation();
    }
  });
  connect(stations_, &QLineEdit::editingFinished, this, [this] {
    ctx_.settings->setValue(kStations, stations_->text());
    resolveStation();
  });
  connect(stationCode_, &QLineEdit::editingFinished, this,
          &FiguresStep::resolveStation);
  connect(manualPosition_, &QCheckBox::toggled, this, [this](bool on) {
    lat_->setEnabled(on);
    lon_->setEnabled(on);
    resolveStation();
  });
  connect(lat_, &QDoubleSpinBox::editingFinished, this,
          &FiguresStep::resolveStation);
  connect(lon_, &QDoubleSpinBox::editingFinished, this,
          &FiguresStep::resolveStation);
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
  connect(toCatalog_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("analysis.catalog"));
  });
  connect(cat_, &api::CatalogService::stationChanged, this, [this] {
    showMessage();
    refreshPanes();
    showStatus();
  });
  connect(cat_, &api::CatalogService::tableLoaded, this,
          &FiguresStep::tableLoaded);
  connect(cat_, &api::CatalogService::catalogChanged, this,
          &FiguresStep::retranslate);
  connect(cat_, &api::CatalogService::faultsChanged, this, [this] {
    const QString p = cat_->savedFaultsPath();
    if (faults_->text() != p)
      faults_->setText(p);
  });
  connect(studyBar_, &StudyInputsBar::inputsChanged, this,
          &FiguresStep::applyStudyInputs);

  retranslate();
  lat_->setEnabled(false);
  lon_->setEnabled(false);
  stations_->setText(ctx_.settings->value(kStations).toString());
  faults_->setText(cat_->savedFaultsPath());
  table_->setText(cat_->savedTablePath());
  // The files named above are read when the step is first shown, as a job
  // (showEvent), not while the application starts.
  applyStudyInputs();
}

void FiguresStep::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  // A features run may have ended since the case or station was chosen:
  // the table it wrote is looked up again whenever the step comes up.
  if (studyBar_->active())
    applyStudyInputs();
  showStatus();
  if (shownOnce_)
    return;
  shownOnce_ = true;
  cat_->want();
  cat_->setFaults(faults_->text());
  // The files named above are read now, as a job (the service's), not
  // while the application starts.
  QTimer::singleShot(0, this, &FiguresStep::loadTable);
}

void FiguresStep::applyStudyInputs() {
  const bool held = studyBar_->active();
  form_->setRowVisible(tableRow_, !held);
  form_->setRowVisible(stationsRow_, !held);
  form_->setRowVisible(stationRow_, !held);
  follow_->setVisible(held);
  if (!held) {
    retranslate();
    return;
  }
  bool changed = false;
  if (const study::StationRef *st = studyBar_->currentStation()) {
    if (stationCode_->text() != st->code || !manualPosition_->isChecked() ||
        lat_->value() != st->lat || lon_->value() != st->lon) {
      stationCode_->setText(st->code);
      // The study knows where its station is.
      const QSignalBlocker b0(manualPosition_), b1(lat_), b2(lon_);
      manualPosition_->setChecked(true);
      lat_->setValue(st->lat);
      lon_->setValue(st->lon);
      changed = true;
    }
    const QString table = studyBar_->featureTable();
    if (table_->text() != table) {
      table_->setText(table);
      if (shownOnce_)
        loadTable();
      changed = false; // reading the table resolves the station too
    }
  }
  if (changed && shownOnce_)
    resolveStation();
  retranslate();
}

void FiguresStep::showMessage() {
  status_->setText(cat_->stationMessage());
  status_->setProperty("warning", cat_->stationMessageIsWarning());
  status_->style()->unpolish(status_);
  status_->style()->polish(status_);
}

void FiguresStep::loadTable() {
  // Read as a job; tableLoaded() follows (at once for an empty path).
  cat_->setTable(table_->text(), !studyBar_->active());
}

void FiguresStep::tableLoaded() {
  if (cat_->hasTable()) {
    // The fx run metadata beside the table carries the station, the SCAP
    // folder the table sits in names it otherwise.
    if (!cat_->tableStation().isEmpty() && !studyBar_->active())
      stationCode_->setText(cat_->tableStation());
    if (stationCode_->text().isEmpty() && !cat_->folderStation().isEmpty())
      stationCode_->setText(cat_->folderStation());
  }
  resolveStation();
  showStatus();
}

void FiguresStep::resolveStation() {
  std::optional<analysis::Station> position;
  if (manualPosition_->isChecked()) {
    analysis::Station s;
    s.lat = lat_->value();
    s.lon = lon_->value();
    position = s;
  }
  const auto found =
      cat_->setStation(stationCode_->text(), position, stations_->text());
  if (found && !manualPosition_->isChecked()) {
    const QSignalBlocker b1(lat_), b2(lon_);
    lat_->setValue(found->lat);
    lon_->setValue(found->lon);
  }
}

void FiguresStep::refreshPanes() {
  catalogPane_->refresh();
  labelsPane_->refresh();
  figuresPane_->refresh();
  gridPane_->refresh();
}

void FiguresStep::showStatus() {
  if (!isVisible())
    return;
  ContextBar *bar = ContextBar::forWidget(this);
  if (!bar)
    return;
  bar->setStationVisible(true);
  if (cat_->hasTable())
    bar->setStatus(
        tr("feature table: %n window(s)", nullptr, cat_->table()->rows),
        Pill::Kind::Ok);
  else if (studyBar_->active())
    bar->setStatus(tr("no features run of this station yet"),
                   Pill::Kind::Missing);
  else
    bar->setStatus(QString());
}

void FiguresStep::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    refreshPanes();
  }
  QWidget::changeEvent(e);
}

void FiguresStep::retranslate() {
  strip_->setTitle(tr("Figures of a station's feature table"));
  strip_->setHint(tr("The earthquakes come from the catalog of the Catalog "
                     "step."));
  const QString catalog =
      cat_->name().isEmpty() ? tr("none yet") : cat_->name();
  toCatalog_->setText(tr("Catalog: %1 →").arg(catalog));
  toCatalog_->setToolTip(
      ui::helpText(tr("Opens the Catalog step, where the catalog is "
                      "chosen.")));
  inputsCard_->setTitle(tr("Station and table"));
  if (studyBar_->active()) {
    const study::StationRef *st = studyBar_->currentStation();
    const study::Case *c = studyBar_->currentCase();
    const QString table = table_->text().trimmed();
    follow_->setText(
        st && c ? tr("Following the study: station %1 of %2; feature table %3.")
                      .arg(st->code, c->name,
                           table.isEmpty()
                               ? tr("not made yet (run the Features step for "
                                    "this station)")
                               : QFileInfo(table).fileName())
                : tr("Following the study: choose a case with a station in the "
                     "bar above."));
  }
  const auto label = [this](QWidget *field, const QString &text) {
    if (auto *l = qobject_cast<QLabel *>(form_->labelForField(field)))
      l->setText(text);
  };
  label(tableRow_, tr("Feature table"));
  label(stationsRow_, tr("Station list"));
  label(stationRow_, tr("Station"));
  label(faultsRow_, tr("Fault lines"));
  table_->setPlaceholderText(
      tr("<name>_features.npy or .csv from the Features tab (or a SCAP CSV)"));
  stations_->setPlaceholderText(tr("empty: the built-in AFAD station list"));
  faults_->setPlaceholderText(
      tr("MTA active fault shapefile (.shp), optional"));
  stationCode_->setPlaceholderText(tr("code"));
  manualPosition_->setText(tr("position:"));
  tabs_->setTabText(0, tr("Figures"));
  tabs_->setTabText(1, tr("Around the station"));
  tabs_->setTabText(2, tr("Labels"));
  tabs_->setTabText(3, tr("Grid"));

  ui::setHelp({table_, tableBrowse_},
              tr("The feature table to analyse: a <name>_features.npy or "
                 ".csv from the Features page. The run metadata beside it "
                 "supplies the station code and the window length."));
  ui::setHelp({stations_, stationsBrowse_},
              tr("A CSV of station codes with latitude and longitude, used "
                 "to find the station's position. Empty uses the AFAD list "
                 "built into the application."));
  ui::setHelp(stationCode_,
              tr("The code of the station the table was recorded at. "
                 "Distances and directions to the earthquakes are measured "
                 "from it."));
  ui::setHelp(manualPosition_,
              tr("Tick to type the station's latitude and longitude "
                 "instead of looking the code up in the station list."));
  ui::setHelp(lat_, tr("Latitude of the station in degrees, north "
                       "positive."));
  ui::setHelp(lon_, tr("Longitude of the station in degrees, east "
                       "positive."));
  ui::setHelp({faults_, faultsBrowse_},
              tr("Optional: a shapefile (.shp with its .dbf) of fault "
                 "lines, such as MTA's active fault map. With it the "
                 "nearest fault to each earthquake is named and the "
                 "faults are drawn on the maps."));
}

} // namespace skg
