#include "studyui/studyinputs.h"
#include "study/store.h"
#include "study/runs.h"
#include "core/defaults.h"
#include "modules/indicators/indicatorsmodule.h"

#include "core/ui.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QGridLayout>
#include <QTimeZone>
#include <QVBoxLayout>

#include <exception>

#include "cbi/catalog.h"
#include "cbi/decluster.h"
#include "cbi/magnitudes.h"
#include "cbi/table.h"
#include "cbi/zones.h"
#include <QJsonArray>
#include <QJsonDocument>
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/indicators/resultspane.h"
#include "core/card.h"
#include "core/pill.h"
#include "core/stepstrip.h"
#include "studyui/contextbar.h"
#include <QMessageBox>
#include <QStyle>

namespace skg {

namespace {
const QString kPrefix = QStringLiteral("indicators/");
QString key(const char *name) { return kPrefix + QLatin1String(name); }

QChar unitAt(const QComboBox *c) {
  return QLatin1Char("DWMY"[std::clamp(c->currentIndex(), 0, 3)]);
}
} // namespace

QWidget *IndicatorsModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new IndicatorsWidget(ctx, parent);
}

IndicatorsWidget::IndicatorsWidget(AppContext ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx), state_(std::make_shared<IndicatorsState>()) {
  auto edit = [this](QPushButton **browse) {
    auto *e = new QLineEdit(this);
    *browse = new QPushButton(QStringLiteral("…"), this);
    (*browse)->setFixedWidth(32);
    return e;
  };
  auto line = [this](std::initializer_list<QWidget *> ws) {
    auto *w = new QWidget(this);
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    bool first = true;
    for (QWidget *x : ws) {
      l->addWidget(x, first ? 1 : 0);
      first = false;
    }
    return w;
  };
  auto dspin = [this](double lo, double hi, double step, int decimals) {
    auto *s = new QDoubleSpinBox(this);
    s->setRange(lo, hi);
    s->setSingleStep(step);
    s->setDecimals(decimals);
    return s;
  };
  auto spin = [this](int lo, int hi) {
    auto *s = new QSpinBox(this);
    s->setRange(lo, hi);
    return s;
  };
  auto unitBox = [this] {
    auto *c = new QComboBox(this);
    c->addItems({QString(), QString(), QString(), QString()});
    return c;
  };

  // Catalog and selection
  catalog_ = edit(&catalogBrowse_);
  describe_ = new QPushButton(this);
  zone_ = new QComboBox(this);
  zone_->setObjectName(QStringLiteral("indicatorsZone"));
  zone_->addItems(
      {QString(), QString(), QString(), QString(), QString(), QString()});
  zoneFile_ = edit(&zoneBrowse_);
  strands_ = new QLineEdit(this);
  buffer_ = dspin(0, 1000, 5, 0);
  lat_ = dspin(-90, 90, 0.1, 3);
  lon_ = dspin(-180, 180, 0.1, 3);
  radius_ = dspin(1, 5000, 10, 0);
  latMin_ = dspin(-90, 90, 0.1, 2);
  latMax_ = dspin(-90, 90, 0.1, 2);
  lonMin_ = dspin(-180, 180, 0.1, 2);
  lonMax_ = dspin(-180, 180, 0.1, 2);
  areaLabel_ = new QLabel(this);
  polyLabel_ = new QLabel(this);
  polyText_ = new QLabel(this);
  polyText_->setObjectName(QStringLiteral("polygonArea"));
  polyText_->setWordWrap(true);
  useStart_ = new QCheckBox(this);
  start_ = new QDateEdit(this);
  start_->setCalendarPopup(true);
  start_->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
  homogenize_ = new QCheckBox(this);
  conversion_ = edit(&conversionBrowse_);
  fit_ = new QPushButton(this);
  decluster_ = new QCheckBox(this);
  // Indicators
  mc_ = dspin(0, 9, 0.1, 2);
  estimateMc_ = new QPushButton(this);
  magBin_ = dspin(0.001, 1, 0.01, 3);
  window_ = spin(1, 120);
  windowUnit_ = unitBox();
  step_ = spin(1, 120);
  stepUnit_ = unitBox();
  sigma_ = dspin(0.05, 5, 0.05, 2);
  ma_ = new QLineEdit(this);
  maCombined_ = new QCheckBox(this);
  bollinger_ = new QCheckBox(this);
  bbWindow_ = spin(2, 500);
  bbK_ = dspin(0.1, 10, 0.5, 1);
  labelMag_ = dspin(0, 9, 0.1, 1);
  labelDays_ = spin(1, 3650);
  outRoot_ = edit(&outBrowse_);
  plots_ = new QCheckBox(this);
  dpi_ = spin(30, 600);
  run_ = new QPushButton(this);
  stop_ = new QPushButton(this);
  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("cardText"));
  status_->setWordWrap(true);
  log_ = new QPlainTextEdit(this);
  log_->setReadOnly(true);
  log_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

  catalogLabel_ = new QLabel(this);
  zoneLabel_ = new QLabel(this);
  zoneFileLabel_ = new QLabel(this);
  strandsLabel_ = new QLabel(this);
  bufferLabel_ = new QLabel(this);
  circleLabel_ = new QLabel(this);
  startLabel_ = new QLabel(this);
  conversionLabel_ = new QLabel(this);
  mcLabel_ = new QLabel(this);
  magBinLabel_ = new QLabel(this);
  windowLabel_ = new QLabel(this);
  stepLabel_ = new QLabel(this);
  sigmaLabel_ = new QLabel(this);
  maLabel_ = new QLabel(this);
  bbLabel_ = new QLabel(this);
  labelLabel_ = new QLabel(this);
  outLabel_ = new QLabel(this);
  dpiLabel_ = new QLabel(this);

  // The step strip: the study's runs of the indicators recipe.
  strip_ = new StepStrip(this);
  recipe_ = new QComboBox(this);
  recipe_->setObjectName(QStringLiteral("indicatorsRecipe"));
  done_ = new Pill(this);
  strip_->addWidget(recipe_);
  strip_->addWidget(done_);
  runCase_ = strip_->addButton(QString(), ui::Look::Outline);
  runCase_->setObjectName(QStringLiteral("runThisCase"));
  runAll_ = strip_->addButton(QString(), ui::Look::Primary);
  runAll_->setObjectName(QStringLiteral("runEveryCase"));
  compare_ = strip_->addButton(QString(), ui::Look::Dark);
  compare_->setObjectName(QStringLiteral("compareCases"));

  // Catalog and events.
  catalogCard_ = new Card(this);
  catalogCard_->setIcon(QStringLiteral("catalog"));
  studyBar_ = new StudyInputsBar(ctx_.study, ctx_.settings,
                                 QStringLiteral("indicators/useStudy"),
                                 StudyInputsBar::Needs::Case,
                                 study::kToolIndicators, catalogCard_);
  studyBar_->setPickersVisible(false);
  regionNote_ = new QFrame(catalogCard_);
  regionNote_->setObjectName(QStringLiteral("infoNote"));
  regionNote_->setAttribute(Qt::WA_StyledBackground, true);
  {
    auto *l = new QHBoxLayout(regionNote_);
    l->setContentsMargins(12, 8, 8, 8);
    regionText_ = new QLabel(regionNote_);
    regionText_->setWordWrap(true);
    regionClear_ = new QPushButton(regionNote_);
    regionClear_->setObjectName(QStringLiteral("regionClear"));
    l->addWidget(regionText_, 1);
    l->addWidget(regionClear_);
  }
  regionNote_->setVisible(false);
  auto *cf = new QFormLayout;
  cf->addRow(catalogLabel_, line({catalog_, catalogBrowse_, describe_}));
  cf->addRow(zoneLabel_, zone_);
  cf->addRow(zoneFileLabel_, line({zoneFile_, zoneBrowse_}));
  cf->addRow(strandsLabel_, strands_);
  cf->addRow(bufferLabel_, buffer_);
  circleRow_ = line({lat_, lon_, radius_});
  cf->addRow(circleLabel_, circleRow_);
  areaRow_ = new QWidget(this);
  {
    auto *g = new QGridLayout(areaRow_);
    g->setContentsMargins(0, 0, 0, 0);
    g->addWidget(latMin_, 0, 0);
    g->addWidget(latMax_, 0, 1);
    g->addWidget(lonMin_, 1, 0);
    g->addWidget(lonMax_, 1, 1);
  }
  cf->addRow(areaLabel_, areaRow_);
  cf->addRow(polyLabel_, polyText_);
  cf->addRow(startLabel_, line({start_, useStart_}));
  cf->addRow(homogenize_, line({conversion_, conversionBrowse_, fit_}));
  cf->addRow(QString(), decluster_);
  catalogCard_->body()->addWidget(studyBar_);
  catalogCard_->body()->addWidget(regionNote_);
  catalogCard_->body()->addLayout(cf);

  // The indicators' settings.
  settingsCard_ = new Card(this);
  settingsCard_->setIcon(QStringLiteral("indicators"));
  auto *inf = new QFormLayout;
  inf->addRow(mcLabel_, line({mc_, estimateMc_}));
  inf->addRow(magBinLabel_, magBin_);
  windowRow_ = line({window_, windowUnit_});
  inf->addRow(windowLabel_, windowRow_);
  stepRow_ = line({step_, stepUnit_});
  inf->addRow(stepLabel_, stepRow_);
  inf->addRow(sigmaLabel_, sigma_);
  inf->addRow(maLabel_, line({ma_, maCombined_}));
  bbRow_ = line({bbWindow_, bbK_});
  inf->addRow(bollinger_, bbRow_);
  labelRow_ = line({labelMag_, labelDays_});
  inf->addRow(labelLabel_, labelRow_);
  inf->addRow(outLabel_, line({outRoot_, outBrowse_}));
  inf->addRow(dpiLabel_, line({dpi_, plots_}));
  settingsCard_->body()->addLayout(inf);
  auto *buttons = new QHBoxLayout;
  buttons->addWidget(run_, 1);
  buttons->addWidget(stop_);
  settingsCard_->body()->addLayout(buttons);
  settingsCard_->body()->addWidget(status_);
  log_->setMaximumHeight(160);
  settingsCard_->body()->addWidget(log_);

  auto *left = new QWidget(this);
  auto *ll = new QVBoxLayout(left);
  ll->setContentsMargins(0, 0, 0, 0);
  ll->setSpacing(16);
  ll->addWidget(catalogCard_);
  ll->addWidget(settingsCard_);
  ll->addStretch(1);
  auto *scroll = new QScrollArea(this);
  scroll->setWidget(left);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setMinimumWidth(400);
  scroll->setMaximumWidth(500);

  resultsCard_ = new Card(this);
  resultsCard_->setIcon(QStringLiteral("indicators"));
  results_ = new IndicatorsResultsPane(state_, resultsCard_);
  resultsCard_->body()->addWidget(results_, 1);

  auto *cards = new QHBoxLayout;
  cards->setSpacing(20);
  cards->addWidget(scroll);
  cards->addWidget(resultsCard_, 1);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(16);
  layout->addWidget(strip_);
  layout->addLayout(cards, 1);

  connect(catalogBrowse_, &QPushButton::clicked, this, [this] {
    browse(catalog_, tr("Catalogs (*.csv *.csv.gz);;All files (*)"));
  });
  connect(zoneBrowse_, &QPushButton::clicked, this, [this] {
    browse(zoneFile_, tr("GeoJSON (*.geojson *.json);;All files (*)"));
  });
  connect(conversionBrowse_, &QPushButton::clicked, this, [this] {
    browse(conversion_, tr("Magnitude conversion (*.json);;All files (*)"));
  });
  connect(outBrowse_, &QPushButton::clicked, this,
          [this] { browse(outRoot_, QString(), true); });
  connect(describe_, &QPushButton::clicked, this,
          &IndicatorsWidget::describeCatalog);
  connect(estimateMc_, &QPushButton::clicked, this,
          &IndicatorsWidget::estimateMc);
  connect(fit_, &QPushButton::clicked, this, &IndicatorsWidget::fitConversion);
  connect(run_, &QPushButton::clicked, this, &IndicatorsWidget::startRun);
  connect(stop_, &QPushButton::clicked, this, &IndicatorsWidget::stop);
  connect(zone_, &QComboBox::currentIndexChanged, this,
          &IndicatorsWidget::updateControls);
  connect(useStart_, &QCheckBox::toggled, this,
          &IndicatorsWidget::updateControls);
  connect(homogenize_, &QCheckBox::toggled, this,
          &IndicatorsWidget::updateControls);
  connect(bollinger_, &QCheckBox::toggled, this,
          &IndicatorsWidget::updateControls);
  connect(plots_, &QCheckBox::toggled, this, &IndicatorsWidget::updateControls);
  connect(regionClear_, &QPushButton::clicked, this, [this] {
    regionCatalog_.clear();
    regionName_.clear();
    updateControls();
  });
  connect(runCase_, &QPushButton::clicked, this, [this] { runInStudy(false); });
  connect(runAll_, &QPushButton::clicked, this, [this] { runInStudy(true); });
  connect(compare_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("compare"));
  });
  connect(recipe_, &QComboBox::currentIndexChanged, this,
          &IndicatorsWidget::showStatus);
  if (ctx_.study)
    connect(ctx_.study, &study::StudyStore::changed, this,
            &IndicatorsWidget::refreshStudyRuns);
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if (id == QLatin1String("indicators"))
                takeArgs(args);
            });

  loadSettings();
  retranslate();
  connect(studyBar_, &StudyInputsBar::inputsChanged, this,
          &IndicatorsWidget::applyStudyInputs);
  connect(studyBar_, &StudyInputsBar::recipeRequested, this, [this] {
    QString error;
    const QVariantMap settings = recipeSettings(&error);
    if (settings.isEmpty())
      say(error, true);
    else
      studyBar_->saveRecipe(settings);
  });
  applyStudyInputs();
  refreshStudyRuns();
  updateControls();
}

void IndicatorsWidget::takeArgs(const QVariantMap &args) {
  if (args.isEmpty())
    return;
  const auto num = [&args](const char *k, QDoubleSpinBox *box) {
    const QVariant v = args.value(QLatin1String(k));
    if (v.isValid())
      box->setValue(v.toDouble());
  };
  QStringList said;
  if (args.contains(QStringLiteral("regionCatalog"))) {
    regionCatalog_ = args.value(QStringLiteral("regionCatalog")).toString();
    regionName_ = args.value(QStringLiteral("regionName")).toString();
    zone_->setCurrentIndex(0); // the region's file is the selection
  }
  const QString catalog = args.value(QStringLiteral("catalog")).toString();
  if (!catalog.isEmpty() && !catalog_->isReadOnly())
    catalog_->setText(catalog);
  static const QStringList zones{
      QStringLiteral("none"), QStringLiteral("eafz"), QStringLiteral("geojson"),
      QStringLiteral("circle"), QStringLiteral("rect"),
      QStringLiteral("polygon")};
  int z = zones.indexOf(args.value(QStringLiteral("zone")).toString());
  if (args.contains(QStringLiteral("polygons"))) {
    polygons_ = cbi::polygonsFromArgs(args.value(QStringLiteral("polygons")));
    areaName_ = args.value(QStringLiteral("areaName")).toString();
  }
  if (z == 5 && polygons_.empty())
    z = 0; // a polygon zone without rings: never a selection of nothing
  if (z >= 0)
    zone_->setCurrentIndex(z);
  if (args.contains(QStringLiteral("zoneFile")))
    zoneFile_->setText(args.value(QStringLiteral("zoneFile")).toString());
  if (args.contains(QStringLiteral("strands")))
    strands_->setText(args.value(QStringLiteral("strands"))
                          .toStringList()
                          .join(QStringLiteral(", ")));
  num("bufferKm", buffer_);
  num("lat", lat_);
  num("lon", lon_);
  num("radiusKm", radius_);
  const QVariantList area = args.value(QStringLiteral("area")).toList();
  if (area.size() == 4) {
    zone_->setCurrentIndex(4);
    latMin_->setValue(std::min(area[0].toDouble(), area[1].toDouble()));
    latMax_->setValue(std::max(area[0].toDouble(), area[1].toDouble()));
    lonMin_->setValue(std::min(area[2].toDouble(), area[3].toDouble()));
    lonMax_->setValue(std::max(area[2].toDouble(), area[3].toDouble()));
  }
  if (args.contains(QStringLiteral("start"))) {
    const QDate d = args.value(QStringLiteral("start")).toDate();
    useStart_->setChecked(d.isValid());
    if (d.isValid())
      start_->setDate(d);
  } else if (args.contains(QStringLiteral("zone"))) {
    useStart_->setChecked(false);
  }
  if (args.contains(QStringLiteral("homogenize")))
    homogenize_->setChecked(args.value(QStringLiteral("homogenize")).toBool());
  if (args.contains(QStringLiteral("decluster")))
    decluster_->setChecked(args.value(QStringLiteral("decluster")).toBool());
  saveSettings();
  updateControls();
}

QString IndicatorsWidget::recipeId() const {
  return recipe_->currentData().toString();
}

void IndicatorsWidget::refreshStudyRuns() {
  const bool open = ctx_.study && ctx_.study->isOpen();
  const QString keep = recipe_->currentData().toString();
  {
    const QSignalBlocker block(recipe_);
    recipe_->clear();
    if (open)
      for (const study::Recipe &r : ctx_.study->study().recipes)
        if (r.tool == study::kToolIndicators)
          recipe_->addItem(r.name, r.id);
    const int at = recipe_->findData(keep);
    if (at >= 0)
      recipe_->setCurrentIndex(at);
  }
  recipe_->setVisible(open && recipe_->count() > 1);
  runCase_->setVisible(open);
  runAll_->setVisible(open);
  compare_->setVisible(open);
  showStatus();
}

void IndicatorsWidget::runInStudy(bool everyCase) {
  if (!ctx_.study || !ctx_.study->isOpen())
    return;
  if (recipeId().isEmpty()) {
    // Nothing to run yet: the page's settings can become the recipe.
    const auto answer = QMessageBox::question(
        this, tr("Indicators recipe"),
        tr("This study has no indicators recipe yet. Save this page's "
           "settings as one, to run it on the study's cases?"));
    if (answer != QMessageBox::Yes)
      return;
    QString error;
    const QVariantMap settings = recipeSettings(&error);
    if (settings.isEmpty()) {
      say(error, true);
      return;
    }
    studyBar_->saveRecipe(settings);
    refreshStudyRuns();
    if (recipeId().isEmpty())
      return;
  }
  // The Runs page queues the cells; the user stays on the step.
  QVariantMap args{{QStringLiteral("runRecipe"), recipeId()},
                   {kNavShow, false}};
  if (!everyCase) {
    const study::Case *c = studyBar_->currentCase();
    if (!c) {
      say(tr("Choose a case first."), true);
      return;
    }
    args.insert(QStringLiteral("case"), c->id);
  }
  if (ctx_.nav)
    ctx_.nav->show(QStringLiteral("runs"), args);
}

void IndicatorsWidget::showStatus() {
  const bool open = ctx_.study && ctx_.study->isOpen();
  const study::Recipe *r =
      open ? ctx_.study->study().findRecipe(recipeId()) : nullptr;
  strip_->setCaption(
      r ? ui::caps(tr("Current step · recipe \"%1\" revision %2")
                       .arg(r->name)
                       .arg(r->revision))
        : QString());
  if (!r) {
    done_->setVisible(false);
  } else {
    // Counted only while the step is on screen (it reads run records).
    int done = 0, all = 0;
    if (isVisible())
      for (const study::Case &c : ctx_.study->study().cases) {
        ++all;
        if (study::cellOf(ctx_.study->study(), c, QString(), *r).state ==
            study::CellState::Done)
          ++done;
      }
    done_->set(done == all && all > 0 ? Pill::Kind::Ok : Pill::Kind::Missing,
               tr("%1 / %2 cases done").arg(done).arg(all));
    done_->setVisible(isVisible() && all > 0);
  }
  if (!isVisible())
    return;
  if (ContextBar *bar = ContextBar::forWidget(this)) {
    bar->setStationVisible(false);
    if (running_)
      bar->setStatus(tr("running"), Pill::Kind::Running);
    else if (state_->hasResult)
      bar->setStatus(tr("%n window(s)", nullptr, state_->result.table.rows()),
                     Pill::Kind::Ok);
    else {
      // Nothing on the page yet: the active case's cell of the recipe.
      const study::Case *c = r ? studyBar_->currentCase() : nullptr;
      QString text;
      Pill::Kind kind = Pill::Kind::Missing;
      if (c)
        switch (study::cellOf(ctx_.study->study(), *c, QString(), *r).state) {
        case study::CellState::Done:
          text = tr("done");
          kind = Pill::Kind::Ok;
          break;
        case study::CellState::Missing:
          text = tr("not run yet");
          break;
        case study::CellState::Stale:
          text = tr("stale");
          kind = Pill::Kind::Stale;
          break;
        case study::CellState::Failed:
          text = tr("failed");
          kind = Pill::Kind::Failed;
          break;
        case study::CellState::Blocked:
          text = tr("waiting for inputs");
          break;
        case study::CellState::NotApplicable:
          break;
        }
      bar->setStatus(text.isEmpty() ? QString()
                                    : r->name + QStringLiteral(" · ") + text,
                     kind);
    }
  }
}

void IndicatorsWidget::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  showCaseRun();
  showStatus();
}

void IndicatorsWidget::showCaseRun() {
  // A run made on the page, or one opened by hand, stays where it is.
  if (state_->hasResult || running_ ||
      (!results_->shownFolder().isEmpty() &&
       results_->shownFolder() != caseRunDir_))
    return;
  QString dir;
  const bool open = ctx_.study && ctx_.study->isOpen();
  const study::Recipe *r =
      open && studyBar_->active()
          ? ctx_.study->study().findRecipe(recipeId())
          : nullptr;
  if (const study::Case *c = r ? studyBar_->currentCase() : nullptr) {
    const study::Cell cell =
        study::cellOf(ctx_.study->study(), *c, QString(), *r);
    if (cell.state == study::CellState::Done && cell.record) {
      const QString rel =
          cell.record->outputs.value(QStringLiteral("folder")).toString();
      if (!rel.isEmpty())
        dir = QDir(cell.dir).filePath(rel);
    }
  }
  if (dir == caseRunDir_)
    return;
  caseRunDir_ = dir;
  if (dir.isEmpty())
    results_->clear();
  else
    results_->showFolder(dir);
}

void IndicatorsWidget::applyStudyInputs() {
  const study::Study *s = studyBar_->study();
  // Held to the study: its catalog is the one read. A study with no
  // catalog of its own (it picks cases from the built-in list of large
  // earthquakes, far too few for indicators) leaves the field to the user.
  const bool ownCatalog = s && !s->catalog.isEmpty();
  catalog_->setReadOnly(ownCatalog);
  catalogBrowse_->setEnabled(!ownCatalog);
  if (!s)
    return;
  if (ownCatalog)
    catalog_->setText(s->catalogPath());
  if (const study::Case *c = studyBar_->currentCase()) {
    // The case's zone: its circle, or its fault traces.
    if (c->zone.kind == study::Zone::Kind::Fault) {
      zone_->setCurrentIndex(c->zone.faultGeoJson.isEmpty() ? 1 : 2);
      zoneFile_->setText(s->resolved(c->zone.faultGeoJson));
      strands_->setText(c->zone.strands.join(QStringLiteral(", ")));
      buffer_->setValue(c->zone.bufferKm);
    } else {
      zone_->setCurrentIndex(3);
      regionCatalog_.clear();
      lat_->setValue(c->lat);
      lon_->setValue(c->lon);
      radius_->setValue(c->zone.radiusKm);
    }
  }
  updateControls();
  if (isVisible())
    showCaseRun();
}

QVariantMap IndicatorsWidget::recipeSettings(QString *error) const {
  // A recipe counts its window and step in months.
  if (unitAt(windowUnit_) != QLatin1Char('M') ||
      unitAt(stepUnit_) != QLatin1Char('M')) {
    if (error)
      *error = tr("A study recipe takes the window and the step in months. "
                  "Set both units to months first.");
    return {};
  }
  QVariantList ma;
  for (const QString &w : ma_->text().split(QLatin1Char(','))) {
    bool ok = false;
    const int n = w.trimmed().toInt(&ok);
    if (ok && n > 0)
      ma << n;
  }
  return {{QStringLiteral("mc"), mc_->value()},
          {QStringLiteral("mag_bin"), magBin_->value()},
          {QStringLiteral("window_months"), window_->value()},
          {QStringLiteral("step_months"), step_->value()},
          {QStringLiteral("half_gauss_sigma"), sigma_->value()},
          {QStringLiteral("ma_windows"), ma},
          {QStringLiteral("bollinger"), bollinger_->isChecked()},
          {QStringLiteral("bb_window"), bbWindow_->value()},
          {QStringLiteral("bb_k"), bbK_->value()},
          {QStringLiteral("homogenize"), homogenize_->isChecked()},
          {QStringLiteral("decluster"), decluster_->isChecked()},
          {QStringLiteral("figures"), plots_->isChecked()},
          {QStringLiteral("figure_dpi"), dpi_->value()},
          {QStringLiteral("figure_language"),
           defaults::figureLanguage(ctx_.settings)},
          {QStringLiteral("label_mag"), labelMag_->value()},
          {QStringLiteral("label_days"), labelDays_->value()}};
}

void IndicatorsWidget::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void IndicatorsWidget::retranslate() {
  catalogLabel_->setText(tr("Earthquake catalog"));
  catalog_->setPlaceholderText(
      tr("AFAD export CSV: Date, Latitude, Longitude, Magnitude…"));
  strip_->setTitle(tr("Seismicity indicators"));
  strip_->setHint(tr("Sliding windows over the kept events: b- and a-value, "
                     "ΔM, energy, η, μ."));
  runCase_->setText(tr("Run for this case"));
  runAll_->setText(tr("Run for every case"));
  compare_->setText(tr("Compare across cases →"));
  runCase_->setToolTip(ui::helpText(
      tr("Runs the study's indicators recipe for the active case on the "
         "Runs page.")));
  runAll_->setToolTip(ui::helpText(
      tr("Runs the study's indicators recipe for every case whose result "
         "is missing or out of date, on the Runs page.")));
  compare_->setToolTip(ui::helpText(
      tr("Opens the Compare step, which lines the cases' indicators up "
         "against the time to their event.")));
  ui::setHelp(recipe_, tr("Which of the study's indicators recipes the two "
                          "buttons run."));
  catalogCard_->setTitle(tr("Catalog and events"));
  settingsCard_->setTitle(tr("Indicator settings"));
  resultsCard_->setTitle(tr("Results"));
  regionClear_->setText(tr("Back to the catalog"));
  regionClear_->setToolTip(ui::helpText(
      tr("Reads the catalog named below again instead of the region's.")));
  areaLabel_->setText(tr("Area (lat, lon)"));
  polyLabel_->setText(tr("Polygon"));
  latMin_->setPrefix(tr("N ≥ "));
  latMax_->setPrefix(tr("N ≤ "));
  lonMin_->setPrefix(tr("E ≥ "));
  lonMax_->setPrefix(tr("E ≤ "));
  ui::setHelp({latMin_, latMax_, lonMin_, lonMax_},
              tr("The rectangle's southern and northern latitude and its "
                 "western and eastern longitude, in degrees (from the Map "
                 "page, or typed)."));
  describe_->setText(tr("Describe"));
  describe_->setToolTip(
      ui::helpText(tr("Loads the catalog, applies the selection and "
                      "reports the events kept.")));
  zoneLabel_->setText(tr("Events"));
  const QStringList zones{
      tr("Whole catalog"), tr("Near the East Anatolian Fault Zone"),
      tr("Near a fault trace (GeoJSON file)"), tr("Within a circle"),
      tr("Within an area drawn on the map"),
      tr("Within a polygon (provinces or drawn)")};
  for (int i = 0; i < zones.size(); ++i)
    zone_->setItemText(i, zones[i]);
  zoneFileLabel_->setText(tr("Fault GeoJSON"));
  zoneFile_->setPlaceholderText(
      tr("FeatureCollection of LineString features; property \"strand\" "
         "optional"));
  strandsLabel_->setText(tr("Strands"));
  strands_->setPlaceholderText(
      tr("comma-separated, empty = all (EAFZ: main, northern)"));
  bufferLabel_->setText(tr("Buffer (km)"));
  circleLabel_->setText(tr("Centre lat, lon, radius (km)"));
  startLabel_->setText(tr("From date"));
  useStart_->setText(tr("drop earlier events"));
  homogenize_->setText(tr("Homogenise magnitudes"));
  ui::setHelp(homogenize_,
              tr("Converts AFAD magnitudes before 2013-11-20 onto the "
                 "2014-2019 ML/Mw practice by rate matching. Empty file = "
                 "the conversion shipped with the app. Without it, a "
                 "catalog that crosses that date mixes two magnitude "
                 "scales and every indicator shows an artificial jump."));
  ui::setHelp(conversion_,
              tr("A magnitude conversion saved with Fit…, as JSON. Empty "
                 "uses the conversion shipped with the application."));
  conversion_->setPlaceholderText(tr("conversion JSON (empty = shipped)"));
  fit_->setText(tr("Fit…"));
  fit_->setToolTip(
      ui::helpText(tr("Fits a conversion on a national AFAD catalog "
                      "(declustered) and saves it as JSON.")));
  decluster_->setText(tr("Decluster (Gardner-Knopoff mainshocks only)"));
  mcLabel_->setText(tr("Completeness Mc"));
  estimateMc_->setText(tr("Estimate"));
  estimateMc_->setToolTip(ui::helpText(
      tr("Sets Mc to the maximum-curvature estimate plus 0.2, computed on "
         "the selected events.")));
  magBinLabel_->setText(tr("Magnitude bin"));
  windowLabel_->setText(tr("Window"));
  stepLabel_->setText(tr("Step"));
  const QStringList units{tr("days"), tr("weeks"), tr("months"), tr("years")};
  for (int i = 0; i < units.size(); ++i) {
    windowUnit_->setItemText(i, units[i]);
    stepUnit_->setItemText(i, units[i]);
  }
  sigmaLabel_->setText(tr("Half-Gauss σ"));
  maLabel_->setText(tr("Moving averages"));
  ma_->setPlaceholderText(tr("window counts, e.g. 7,15,23"));
  maCombined_->setText(tr("on one figure"));
  bollinger_->setText(tr("Bollinger bands"));
  bbWindow_->setPrefix(tr("window "));
  bbK_->setPrefix(tr("k "));
  labelLabel_->setText(tr("Risk label"));
  labelMag_->setPrefix(tr("M ≥ "));
  labelDays_->setSuffix(tr(" days before"));
  outLabel_->setText(tr("Output root"));
  dpiLabel_->setText(tr("Figures"));
  dpi_->setSuffix(tr(" dpi"));
  plots_->setText(tr("write PNG figures"));
  run_->setText(tr("Run"));
  ui::setPrimary(run_);
  log_->setPlaceholderText(tr("The run log appears here."));
  stop_->setText(tr("Stop"));

  ui::setHelp(catalog_,
              tr("The earthquake catalog: an AFAD export (CSV or .gz) with "
                 "Date as dd/mm/YYYY HH:MM:SS, Latitude, Longitude and "
                 "Magnitude."));
  ui::setHelp(zone_,
              tr("Which events of the catalog are used: all of them, those "
                 "near the East Anatolian Fault Zone (traces shipped with "
                 "the application), those near the fault traces of your "
                 "own GeoJSON file, those within a circle, those inside "
                 "a rectangle drawn on the Map page, or those inside a "
                 "polygon (provinces or a shape drawn on the Map page, its "
                 "edge included)."));
  ui::setHelp(zoneFile_,
              tr("Your own fault traces: a GeoJSON FeatureCollection of "
                 "LineString features. A \"strand\" property on a feature "
                 "lets you pick strands below."));
  ui::setHelp(strands_,
              tr("Uses only the named strands of the fault traces, "
                 "separated by commas. Empty uses all. The shipped East "
                 "Anatolian traces have main and northern."));
  ui::setHelp(buffer_, tr("Events within this distance of the fault traces "
                          "are used, in km. Default 30."));
  ui::setHelp({lat_, lon_, radius_},
              tr("For the circle: latitude and longitude of its centre in "
                 "degrees, and its radius in km. Events inside it are "
                 "used."));
  ui::setHelp({start_, useStart_},
              tr("Drops the events before this date, for instance from "
                 "before the network was densified."));
  ui::setHelp(decluster_,
              tr("Keeps only the Gardner-Knopoff mainshocks and single "
                 "events, i.e. removes aftershock and foreshock sequences. "
                 "Most indicators then rest on far fewer events."));
  ui::setHelp(mc_,
              tr("The completeness magnitude: the magnitude above which "
                 "the catalog is taken to hold every event. Events below "
                 "it do not enter the b-value, the a-value and η. The "
                 "original analysis used 1.3 for the EAFZ; with the 2014+ "
                 "ML catalog use about 2.0."));
  ui::setHelp(magBin_, tr("The rounding of the catalog's magnitudes (0.1 "
                          "for AFAD). The b-value uses Mc minus half a "
                          "bin."));
  ui::setHelp({window_, windowUnit_},
              tr("Length of the sliding time window each indicator value "
                 "is computed on, as a calendar duration. Longer windows "
                 "hold more events and change more slowly. Default 12 "
                 "months."));
  ui::setHelp({step_, stepUnit_},
              tr("How far the window advances between two values. A step "
                 "shorter than the window makes the windows overlap. "
                 "Default 1 month."));
  ui::setHelp(sigma_,
              tr("Width of the weighting for the second version of the "
                 "mean magnitude and the energy rate, in which the weights "
                 "rise towards the newest event of the window. "
                 "Default 0.4."));
  ui::setHelp(ma_, tr("Trailing averages of the indicators over these "
                      "numbers of windows, separated by commas, e.g. "
                      "7,15,23. One figure per number."));
  ui::setHelp(maCombined_, tr("Draws all the moving averages of an "
                              "indicator on one figure instead of one "
                              "figure each."));
  ui::setHelp(bollinger_,
              tr("Also draws each indicator with a trailing mean and bands "
                 "at ± k standard deviations around it."));
  ui::setHelp(bbWindow_, tr("How many windows the trailing mean and "
                            "standard deviation of the Bollinger bands "
                            "cover. Default 20."));
  ui::setHelp(bbK_, tr("Width of the Bollinger bands in standard "
                       "deviations on each side of the mean. Default 2."));
  ui::setHelp({labelMag_, labelDays_},
              tr("The Risk_Durumu column marks the windows that end within "
                 "this many days before an earthquake of at least this "
                 "magnitude."));
  ui::setHelp(outRoot_,
              tr("The folder under which each run makes its own folder, "
                 "named after the catalog, the selection, the window and "
                 "the step."));
  ui::setHelp(dpi_, tr("Resolution of the PNG figures in dots per inch. "
                       "Higher gives larger, sharper pictures."));
  ui::setHelp(plots_, tr("Writes a PNG figure per indicator. Unticked, "
                         "only the window table is written."));
  run_->setToolTip(ui::helpText(
      tr("Computes the indicators on the selected events as a job and "
         "shows the result on the Results tab.")));
  stop_->setToolTip(ui::helpText(tr("Stops the run.")));
}

void IndicatorsWidget::loadSettings() {
  QSettings *s = ctx_.settings;
  catalog_->setText(s->value(key("catalog")).toString());
  polygons_ = cbi::polygonsFromArgs(s->value(key("polygons")));
  areaName_ = s->value(key("areaName")).toString();
  {
    const int z = std::clamp(s->value(key("zone"), 1).toInt(), 0, 5);
    zone_->setCurrentIndex(z == 5 && polygons_.empty() ? 0 : z);
  }
  latMin_->setValue(s->value(key("latMin"), 36.0).toDouble());
  latMax_->setValue(s->value(key("latMax"), 40.0).toDouble());
  lonMin_->setValue(s->value(key("lonMin"), 36.0).toDouble());
  lonMax_->setValue(s->value(key("lonMax"), 41.0).toDouble());
  zoneFile_->setText(s->value(key("zoneFile")).toString());
  strands_->setText(s->value(key("strands")).toString());
  buffer_->setValue(
      s->value(key("bufferKm"), defaults::kFaultBufferKm).toDouble());
  lat_->setValue(s->value(key("lat"), defaults::kCentreLat).toDouble());
  lon_->setValue(s->value(key("lon"), defaults::kCentreLon).toDouble());
  radius_->setValue(
      s->value(key("radiusKm"), defaults::kZoneRadiusKm).toDouble());
  useStart_->setChecked(s->value(key("useStart"), false).toBool());
  start_->setDate(s->value(key("start"), QDate(2014, 1, 1)).toDate());
  homogenize_->setChecked(s->value(key("homogenize"), false).toBool());
  conversion_->setText(s->value(key("conversion")).toString());
  decluster_->setChecked(s->value(key("decluster"), false).toBool());
  mc_->setValue(s->value(key("mc"), 1.3).toDouble());
  magBin_->setValue(s->value(key("magBin"), 0.1).toDouble());
  window_->setValue(s->value(key("window"), 12).toInt());
  windowUnit_->setCurrentIndex(s->value(key("windowUnit"), 2).toInt());
  step_->setValue(s->value(key("step"), 1).toInt());
  stepUnit_->setCurrentIndex(s->value(key("stepUnit"), 2).toInt());
  sigma_->setValue(s->value(key("sigma"), 0.4).toDouble());
  ma_->setText(s->value(key("ma"), QStringLiteral("7,15,23")).toString());
  maCombined_->setChecked(s->value(key("maCombined"), false).toBool());
  bollinger_->setChecked(s->value(key("bollinger"), false).toBool());
  bbWindow_->setValue(s->value(key("bbWindow"), 20).toInt());
  bbK_->setValue(s->value(key("bbK"), 2.0).toDouble());
  labelMag_->setValue(
      s->value(key("labelMag"), defaults::kRiskLabelMag).toDouble());
  labelDays_->setValue(
      s->value(key("labelDays"), defaults::kRiskLabelDays).toInt());
  outRoot_->setText(
      s->value(key("outRoot"), QDir::homePath() + QStringLiteral("/indicators"))
          .toString());
  plots_->setChecked(s->value(key("plots"), true).toBool());
  dpi_->setValue(s->value(key("dpi"), defaults::kFigureDpi).toInt());
}

void IndicatorsWidget::saveSettings() {
  QSettings *s = ctx_.settings;
  s->setValue(key("catalog"), catalog_->text());
  s->setValue(key("zone"), zone_->currentIndex());
  s->setValue(key("polygons"),
              QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(
                                                  cbi::polygonsToArgs(polygons_)))
                                    .toJson(QJsonDocument::Compact)));
  s->setValue(key("areaName"), areaName_);
  s->setValue(key("latMin"), latMin_->value());
  s->setValue(key("latMax"), latMax_->value());
  s->setValue(key("lonMin"), lonMin_->value());
  s->setValue(key("lonMax"), lonMax_->value());
  s->setValue(key("zoneFile"), zoneFile_->text());
  s->setValue(key("strands"), strands_->text());
  s->setValue(key("bufferKm"), buffer_->value());
  s->setValue(key("lat"), lat_->value());
  s->setValue(key("lon"), lon_->value());
  s->setValue(key("radiusKm"), radius_->value());
  s->setValue(key("useStart"), useStart_->isChecked());
  s->setValue(key("start"), start_->date());
  s->setValue(key("homogenize"), homogenize_->isChecked());
  s->setValue(key("conversion"), conversion_->text());
  s->setValue(key("decluster"), decluster_->isChecked());
  s->setValue(key("mc"), mc_->value());
  s->setValue(key("magBin"), magBin_->value());
  s->setValue(key("window"), window_->value());
  s->setValue(key("windowUnit"), windowUnit_->currentIndex());
  s->setValue(key("step"), step_->value());
  s->setValue(key("stepUnit"), stepUnit_->currentIndex());
  s->setValue(key("sigma"), sigma_->value());
  s->setValue(key("ma"), ma_->text());
  s->setValue(key("maCombined"), maCombined_->isChecked());
  s->setValue(key("bollinger"), bollinger_->isChecked());
  s->setValue(key("bbWindow"), bbWindow_->value());
  s->setValue(key("bbK"), bbK_->value());
  s->setValue(key("labelMag"), labelMag_->value());
  s->setValue(key("labelDays"), labelDays_->value());
  s->setValue(key("outRoot"), outRoot_->text());
  s->setValue(key("plots"), plots_->isChecked());
  s->setValue(key("dpi"), dpi_->value());
}

bool IndicatorsWidget::options(cbi::RunOptions *o, QString *err) const {
  o->catalogPath = regionCatalog_.isEmpty() ? catalog_->text().trimmed()
                                            : regionCatalog_;
  if (o->catalogPath.isEmpty() || !QFileInfo::exists(o->catalogPath)) {
    *err = tr("Choose a catalog file first.");
    return false;
  }
  using Zone = cbi::CatalogSelection::Zone;
  const Zone zones[6] = {Zone::None,   Zone::Eafz, Zone::GeoJson,
                         Zone::Circle, Zone::Rect, Zone::Polygon};
  o->selection.zone = zones[std::clamp(zone_->currentIndex(), 0, 5)];
  o->selection.polygons = polygons_;
  o->selection.areaName = areaName_;
  if (o->selection.zone == Zone::Polygon && polygons_.empty()) {
    *err = tr("No polygon area: send one from the Map page through the "
              "Catalog step.");
    return false;
  }
  o->selection.zoneFile = zoneFile_->text().trimmed();
  if (o->selection.zone == Zone::GeoJson && o->selection.zoneFile.isEmpty()) {
    *err = tr("Choose the fault GeoJSON file.");
    return false;
  }
  o->selection.strands.clear();
  for (const QString &s : strands_->text().split(QLatin1Char(',')))
    if (!s.trimmed().isEmpty())
      o->selection.strands << s.trimmed();
  o->selection.bufferKm = buffer_->value();
  o->selection.centerLat = lat_->value();
  o->selection.centerLon = lon_->value();
  o->selection.radiusKm = radius_->value();
  o->selection.latMin = std::min(latMin_->value(), latMax_->value());
  o->selection.latMax = std::max(latMin_->value(), latMax_->value());
  o->selection.lonMin = std::min(lonMin_->value(), lonMax_->value());
  o->selection.lonMax = std::max(lonMin_->value(), lonMax_->value());
  if (useStart_->isChecked())
    o->selection.start =
        QDateTime(start_->date(), QTime(0, 0), QTimeZone::utc());
  else
    o->selection.start.reset();
  o->selection.homogenize = homogenize_->isChecked();
  o->selection.conversionFile = conversion_->text().trimmed();
  o->selection.decluster = decluster_->isChecked();
  o->config.mc = mc_->value();
  o->config.magBin = magBin_->value();
  o->config.window = cbi::Duration{window_->value(), unitAt(windowUnit_)};
  o->config.step = cbi::Duration{step_->value(), unitAt(stepUnit_)};
  o->config.halfGaussSigma = sigma_->value();
  o->maWindows.clear();
  for (const QString &s : ma_->text().split(QLatin1Char(','))) {
    if (s.trimmed().isEmpty())
      continue;
    bool ok = false;
    const int w = s.trimmed().toInt(&ok);
    if (!ok || w <= 0) {
      *err = tr("Moving averages: comma-separated positive counts, e.g. "
                "7,15,23.");
      return false;
    }
    o->maWindows.push_back(w);
  }
  o->maCombined = maCombined_->isChecked();
  o->bollinger = bollinger_->isChecked();
  o->bbWindow = bbWindow_->value();
  o->bbK = bbK_->value();
  o->labelMag = labelMag_->value();
  o->labelDays = labelDays_->value();
  o->outRoot = outRoot_->text().trimmed();
  if (o->outRoot.isEmpty()) {
    *err = tr("Choose the output root folder.");
    return false;
  }
  o->plots = plots_->isChecked();
  o->dpi = dpi_->value();
  o->lang = defaults::figureLanguage(ctx_.settings);
  return true;
}

void IndicatorsWidget::browse(QLineEdit *edit, const QString &filter,
                              bool dir) {
  const QString startAt = edit->text().isEmpty()
                              ? QDir::homePath()
                              : QFileInfo(edit->text()).path();
  const QString path =
      dir ? QFileDialog::getExistingDirectory(this, QString(), startAt)
          : QFileDialog::getOpenFileName(this, QString(), startAt, filter);
  if (!path.isEmpty()) {
    edit->setText(path);
    saveSettings();
  }
}

void IndicatorsWidget::describeCatalog() {
  cbi::RunOptions o;
  QString err;
  if (!options(&o, &err)) {
    say(err, true);
    return;
  }
  saveSettings();
  // Reading a national catalog takes seconds: not on the interface's thread.
  say(tr("Reading the catalog…"));
  QPointer<IndicatorsWidget> self(this);
  ctx_.jobs->add(new TaskJob(
      tr("Describe the catalog"), QStringLiteral("cbi"),
      QFileInfo(o.catalogPath).fileName(), [self, o](TaskContext &ctx) -> int {
        QStringList lines;
        QString summary;
        bool failed = false;
        try {
          QStringList log;
          const cbi::Catalog all = cbi::loadCatalog(o.catalogPath);
          const cbi::Catalog sel = o.selection.apply(all, &log);
          lines << tr("Catalog: %n event(s)", nullptr, int(all.size()));
          lines << log << cbi::describeCatalog(sel, o.lang);
          summary = tr("%n event(s) selected.", nullptr, int(sel.size()));
        } catch (const std::exception &e) {
          summary = QString::fromUtf8(e.what());
          failed = true;
        }
        for (const QString &l : lines)
          ctx.log(l);
        ctx.log(summary);
        QMetaObject::invokeMethod(
            self.data(),
            [self, lines, summary, failed] {
              if (!self)
                return;
              for (const QString &l : lines)
                self->log_->appendPlainText(l);
              self->say(summary, failed);
            },
            Qt::QueuedConnection);
        return failed ? 1 : 0;
      }));
}

void IndicatorsWidget::estimateMc() {
  cbi::RunOptions o;
  QString err;
  if (!options(&o, &err)) {
    say(err, true);
    return;
  }
  say(tr("Reading the catalog…"));
  QPointer<IndicatorsWidget> self(this);
  ctx_.jobs->add(new TaskJob(
      tr("Estimate Mc"), QStringLiteral("cbi"),
      QFileInfo(o.catalogPath).fileName(), [self, o](TaskContext &ctx) -> int {
        QString summary;
        bool failed = false;
        double mc = 0;
        try {
          const cbi::Catalog sel =
              o.selection.apply(cbi::loadCatalog(o.catalogPath));
          if (sel.empty()) {
            summary = tr("No event matches the selection.");
            failed = true;
          } else {
            mc = cbi::maxCurvatureMc(sel.magnitudes(), o.config.magBin);
            summary = tr("Mc by maximum curvature + 0.2: %1 (%n event(s))",
                         nullptr, int(sel.size()))
                          .arg(QString::number(mc, 'f', 2));
          }
        } catch (const std::exception &e) {
          summary = QString::fromUtf8(e.what());
          failed = true;
        }
        ctx.log(summary);
        QMetaObject::invokeMethod(
            self.data(),
            [self, summary, failed, mc] {
              if (!self)
                return;
              if (!failed) {
                self->mc_->setValue(mc);
                self->saveSettings();
              }
              self->say(summary, failed);
            },
            Qt::QueuedConnection);
        return failed ? 1 : 0;
      }));
}

void IndicatorsWidget::fitConversion() {
  if (running_)
    return;
  const QString national = QFileDialog::getOpenFileName(
      this, tr("National AFAD catalog to calibrate on"),
      QFileInfo(catalog_->text()).path(),
      tr("Catalogs (*.csv *.csv.gz);;All files (*)"));
  if (national.isEmpty())
    return;
  const QString out = QFileDialog::getSaveFileName(
      this, tr("Save the conversion as"),
      QFileInfo(national).path() + QStringLiteral("/afad_magnitude_map.json"),
      tr("JSON (*.json)"));
  if (out.isEmpty())
    return;
  log_->clear();
  auto *job =
      new TaskJob(tr("Magnitude calibration"), QStringLiteral("cbi"),
                  tr("Rate matching on %1").arg(QFileInfo(national).fileName()),
                  [national, out](TaskContext &ctx) -> int {
                    try {
                      QStringList log;
                      const cbi::MagnitudeConversion conv =
                          cbi::calibrateAfadConversion(
                              cbi::loadCatalog(national), 20, &log);
                      for (const QString &l : log)
                        ctx.log(l);
                      if (!conv.save(out)) {
                        ctx.log(QStringLiteral("cannot write ") + out);
                        return 1;
                      }
                      ctx.log(QStringLiteral("[OK] ") + out);
                      return 0;
                    } catch (const std::exception &e) {
                      ctx.log(QString::fromUtf8(e.what()));
                      return 1;
                    }
                  });
  running_ = ctx_.jobs->add(job);
  connect(running_, &Job::lineReceived, this,
          [this](const QString &l) { log_->appendPlainText(l); });
  connect(running_, &Job::stateChanged, this, [this, out] {
    if (running_ && running_->state() != Job::State::Running) {
      if (running_->state() == Job::State::Done) {
        conversion_->setText(out);
        homogenize_->setChecked(true);
        saveSettings();
      }
      running_ = nullptr;
      updateControls();
    }
  });
  updateControls();
}

void IndicatorsWidget::startRun() {
  if (running_)
    return;
  cbi::RunOptions o;
  QString err;
  if (!options(&o, &err)) {
    say(err, true);
    return;
  }
  saveSettings();
  log_->clear();
  std::shared_ptr<IndicatorsState> state = state_;
  auto *job = new TaskJob(
      tr("Indicators %1").arg(QFileInfo(o.catalogPath).completeBaseName()),
      QStringLiteral("cbi"),
      tr("%1, window %2, step %3")
          .arg(o.selection.tag(), o.config.window.text(), o.config.step.text()),
      [o, state](TaskContext &ctx) -> int {
        cbi::RunHooks hooks;
        hooks.log = [&](const QString &m) { ctx.log(m); };
        hooks.shouldStop = [&] { return ctx.cancelled(); };
        hooks.progress = [&](int done, int total, const QString &what) {
          if (total > 0)
            ctx.progress(double(done) / total, what);
        };
        try {
          state->result = cbi::runIndicators(o, hooks);
          state->hasResult = true;
          return state->result.stopped ? 1 : 0;
        } catch (const std::exception &e) {
          ctx.log(QStringLiteral("[ERROR] ") + QString::fromUtf8(e.what()));
          return 1;
        }
      });
  running_ = ctx_.jobs->add(job);
  connect(running_, &Job::lineReceived, this,
          [this](const QString &l) { log_->appendPlainText(l); });
  connect(running_, &Job::stateChanged, this, [this] {
    if (running_ && running_->state() != Job::State::Running) {
      const bool ok = running_->state() == Job::State::Done;
      running_ = nullptr;
      if (state_->hasResult) {
        results_->refresh();
      }
      say(ok ? tr("Done: %1").arg(state_->result.outDir)
             : tr("The run did not finish; see the log."),
          !ok);
      updateControls();
      showStatus();
    }
  });
  say(tr("Running…"));
  updateControls();
  showStatus();
}

void IndicatorsWidget::stop() {
  if (running_)
    running_->cancel();
}

void IndicatorsWidget::updateControls() {
  const bool idle = running_ == nullptr;
  run_->setEnabled(idle);
  fit_->setEnabled(idle);
  stop_->setEnabled(!idle);
  const int z = zone_->currentIndex();
  zoneFile_->setEnabled(z == 2);
  zoneBrowse_->setEnabled(z == 2);
  strands_->setEnabled(z == 1 || z == 2);
  buffer_->setEnabled(z == 1 || z == 2);
  circleRow_->setEnabled(z == 3);
  areaRow_->setVisible(z == 4);
  areaLabel_->setVisible(z == 4);
  polyText_->setVisible(z == 5);
  polyLabel_->setVisible(z == 5);
  polyText_->setText(
      polygons_.empty()
          ? tr("None: pick provinces or draw a polygon on the Map page and "
               "use it as the catalog filter.")
          : tr("%1 (%n ring(s))", nullptr, int(polygons_.size()))
                .arg(areaName_.isEmpty() ? tr("drawn area") : areaName_));
  regionNote_->setVisible(!regionCatalog_.isEmpty());
  regionText_->setText(
      tr("Catalog: %1, the region's own events (%2). The catalog field "
         "below is not read meanwhile.")
          .arg(regionName_, QFileInfo(regionCatalog_).fileName()));
  start_->setEnabled(useStart_->isChecked());
  conversion_->setEnabled(homogenize_->isChecked());
  conversionBrowse_->setEnabled(homogenize_->isChecked());
  bbRow_->setEnabled(bollinger_->isChecked());
  dpi_->setEnabled(plots_->isChecked());
}

void IndicatorsWidget::say(const QString &message, bool warning) {
  status_->setText(message);
  status_->setProperty("warning", warning);
  status_->style()->unpolish(status_);
  status_->style()->polish(status_);
}

} // namespace skg
