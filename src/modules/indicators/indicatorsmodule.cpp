#include "modules/indicators/indicatorsmodule.h"
#include "api/backend.h"
#include "core/defaults.h"
#include "study/runs.h"
#include "study/store.h"
#include "studyui/studyinputs.h"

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
#include <QGridLayout>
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
#include <QTimeZone>
#include <QVBoxLayout>

#include <exception>

#include "cbi/catalog.h"
#include "cbi/decluster.h"
#include "cbi/magnitudes.h"
#include "cbi/zones.h"
#include "core/card.h"
#include "core/pill.h"
#include "core/stepstrip.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/indicators/resultspane.h"
#include "studyui/contextbar.h"
#include <QMessageBox>
#include <QStyle>

namespace skg {

namespace {
QChar unitAt(const QComboBox *c) {
  return QLatin1Char("DWMY"[std::clamp(c->currentIndex(), 0, 3)]);
}
} // namespace

QWidget *IndicatorsModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new IndicatorsWidget(ctx, parent);
}

IndicatorsWidget::IndicatorsWidget(AppContext ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx), svc_(&ctx.api->indicators()) {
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
  studyBar_ = new StudyInputsBar(
      ctx_.study, ctx_.settings, QStringLiteral("indicators/useStudy"),
      StudyInputsBar::Needs::Case, study::kToolIndicators, catalogCard_);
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
  // While the study is followed and names no catalog, the file above is
  // the user's own choice: said, with the way to a catalog for the study.
  catalogNote_ = new QLabel(this);
  catalogNote_->setObjectName(QStringLiteral("cardText"));
  catalogNote_->setWordWrap(true);
  catalogNote_->setVisible(false);
  connect(catalogNote_, &QLabel::linkActivated, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("analysis.catalog"));
  });
  cf->addRow(catalogNote_);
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
  results_ = new IndicatorsResultsPane(svc_, resultsCard_);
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
  connect(regionClear_, &QPushButton::clicked, svc_,
          &api::IndicatorsService::clearRegion);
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
  // What the service holds, shown.
  connect(svc_, &api::IndicatorsService::settingsChanged, this,
          &IndicatorsWidget::loadSettings);
  connect(svc_, &api::IndicatorsService::changed, this, [this] {
    updateControls();
    showStatus();
  });
  connect(svc_, &api::IndicatorsService::said, this, &IndicatorsWidget::say);
  connect(svc_, &api::IndicatorsService::logCleared, log_,
          &QPlainTextEdit::clear);
  connect(svc_, &api::IndicatorsService::logLines, this,
          [this](const QStringList &lines) {
            for (const QString &l : lines)
              log_->appendPlainText(l);
          });
  connect(svc_, &api::IndicatorsService::shownChanged, results_,
          &IndicatorsResultsPane::refresh);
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
  // The fields follow the service's settings (settingsChanged).
  svc_->take(args);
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
    for (const study::Recipe *r : svc_->recipes())
      recipe_->addItem(r->name, r->id);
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
  const study::Case *active = studyBar_->currentCase();
  // Counted only while the step is on screen (it reads run records).
  const api::IndicatorsService::Status st =
      svc_->status(recipeId(), active ? active->id : QString(), isVisible());
  const study::Recipe *r = st.recipe;
  strip_->setCaption(r ? ui::caps(tr("Current step · recipe \"%1\" revision %2")
                                      .arg(r->name)
                                      .arg(r->revision))
                       : QString());
  if (!r) {
    done_->setVisible(false);
  } else {
    done_->set(st.done == st.all && st.all > 0 ? Pill::Kind::Ok
                                               : Pill::Kind::Missing,
               tr("%1 / %2 cases done").arg(st.done).arg(st.all));
    done_->setVisible(isVisible() && st.all > 0);
  }
  if (!isVisible())
    return;
  if (ContextBar *bar = ContextBar::forWidget(this)) {
    bar->setStationVisible(false);
    if (svc_->running())
      bar->setStatus(tr("running"), Pill::Kind::Running);
    else if (svc_->hasResult())
      bar->setStatus(tr("%n window(s)", nullptr, svc_->shown().table.rows()),
                     Pill::Kind::Ok);
    else {
      // Nothing on the page yet: the active case's cell of the recipe.
      QString text;
      Pill::Kind kind = Pill::Kind::Missing;
      if (r && st.caseState)
        switch (*st.caseState) {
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
  // With the study's inputs used: the active case's finished run of the
  // chosen recipe (the service keeps a run made here, or one opened by
  // hand, where it is).
  const study::Case *c =
      studyBar_->active() ? studyBar_->currentCase() : nullptr;
  svc_->showCaseRun(c ? recipeId() : QString(), c ? c->id : QString());
}

void IndicatorsWidget::applyStudyInputs() {
  const bool held =
      svc_->followCase(studyBar_->study(), studyBar_->currentCase());
  catalog_->setReadOnly(held);
  catalogBrowse_->setEnabled(!held);
  const study::Study *followed =
      studyBar_->active() ? studyBar_->study() : nullptr;
  catalogNote_->setVisible(followed && followed->catalog.isEmpty());
  updateControls();
  if (isVisible())
    showCaseRun();
}

QVariantMap IndicatorsWidget::recipeSettings(QString *error) const {
  // The fields as they stand, not remembered.
  svc_->setSettings(fields(), false);
  return svc_->recipeSettings(error);
}

void IndicatorsWidget::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void IndicatorsWidget::retranslate() {
  catalogLabel_->setText(tr("Earthquake catalog"));
  catalogNote_->setText(
      tr("The study names no catalog of its own, so this file is your own "
         "choice and not the study's. <a href=\"#\">Get a catalog for the "
         "study on the Catalog step →</a>"));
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
  ui::setHelp(mc_, tr("The completeness magnitude: the magnitude above which "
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
  const api::IndicatorsService::Settings x = svc_->settings();
  const auto unit = [](QChar u) {
    return std::max(0, int(QStringLiteral("DWMY").indexOf(u)));
  };
  const QSignalBlocker b1(zone_), b2(useStart_), b3(homogenize_),
      b4(bollinger_), b5(plots_);
  catalog_->setText(x.catalog);
  zone_->setCurrentIndex(std::clamp(int(x.zone), 0, 5));
  latMin_->setValue(x.latMin);
  latMax_->setValue(x.latMax);
  lonMin_->setValue(x.lonMin);
  lonMax_->setValue(x.lonMax);
  zoneFile_->setText(x.zoneFile);
  strands_->setText(x.strands);
  buffer_->setValue(x.bufferKm);
  lat_->setValue(x.lat);
  lon_->setValue(x.lon);
  radius_->setValue(x.radiusKm);
  useStart_->setChecked(x.useStart);
  start_->setDate(x.start);
  homogenize_->setChecked(x.homogenize);
  conversion_->setText(x.conversion);
  decluster_->setChecked(x.decluster);
  mc_->setValue(x.mc);
  magBin_->setValue(x.magBin);
  window_->setValue(x.window);
  windowUnit_->setCurrentIndex(unit(x.windowUnit));
  step_->setValue(x.step);
  stepUnit_->setCurrentIndex(unit(x.stepUnit));
  sigma_->setValue(x.sigma);
  ma_->setText(x.ma);
  maCombined_->setChecked(x.maCombined);
  bollinger_->setChecked(x.bollinger);
  bbWindow_->setValue(x.bbWindow);
  bbK_->setValue(x.bbK);
  labelMag_->setValue(x.labelMag);
  labelDays_->setValue(x.labelDays);
  outRoot_->setText(x.outRoot);
  plots_->setChecked(x.plots);
  dpi_->setValue(x.dpi);
  updateControls();
}

api::IndicatorsService::Settings IndicatorsWidget::fields() const {
  using Zone = cbi::CatalogSelection::Zone;
  const Zone zones[6] = {Zone::None,   Zone::Eafz, Zone::GeoJson,
                         Zone::Circle, Zone::Rect, Zone::Polygon};
  api::IndicatorsService::Settings x;
  x.catalog = catalog_->text();
  x.zone = zones[std::clamp(zone_->currentIndex(), 0, 5)];
  // The polygon area has no fields: it is what the Catalog step handed on.
  {
    const api::IndicatorsService::Settings kept = svc_->settings();
    x.polygons = kept.polygons;
    x.areaName = kept.areaName;
  }
  x.latMin = latMin_->value();
  x.latMax = latMax_->value();
  x.lonMin = lonMin_->value();
  x.lonMax = lonMax_->value();
  x.zoneFile = zoneFile_->text();
  x.strands = strands_->text();
  x.bufferKm = buffer_->value();
  x.lat = lat_->value();
  x.lon = lon_->value();
  x.radiusKm = radius_->value();
  x.useStart = useStart_->isChecked();
  x.start = start_->date();
  x.homogenize = homogenize_->isChecked();
  x.conversion = conversion_->text();
  x.decluster = decluster_->isChecked();
  x.mc = mc_->value();
  x.magBin = magBin_->value();
  x.window = window_->value();
  x.windowUnit = unitAt(windowUnit_);
  x.step = step_->value();
  x.stepUnit = unitAt(stepUnit_);
  x.sigma = sigma_->value();
  x.ma = ma_->text();
  x.maCombined = maCombined_->isChecked();
  x.bollinger = bollinger_->isChecked();
  x.bbWindow = bbWindow_->value();
  x.bbK = bbK_->value();
  x.labelMag = labelMag_->value();
  x.labelDays = labelDays_->value();
  x.outRoot = outRoot_->text();
  x.plots = plots_->isChecked();
  x.dpi = dpi_->value();
  return x;
}

void IndicatorsWidget::saveSettings(bool remember) {
  svc_->setSettings(fields(), remember);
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
  saveSettings(false);
  svc_->describe(nullptr); // its end comes as said() and logLines()
}

void IndicatorsWidget::estimateMc() {
  saveSettings(false);
  svc_->estimateMc(nullptr);
}

void IndicatorsWidget::fitConversion() {
  if (svc_->running())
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
  saveSettings(false);
  svc_->fitConversion(national, out, nullptr);
}

void IndicatorsWidget::startRun() {
  if (svc_->running())
    return;
  saveSettings(false); // the service remembers them when the run starts
  svc_->run(nullptr);
  showStatus();
}

void IndicatorsWidget::stop() { svc_->stop(); }

void IndicatorsWidget::updateControls() {
  const bool idle = !svc_->running();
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
  {
    const api::IndicatorsService::Settings kept = svc_->settings();
    polyText_->setText(
        kept.polygons.empty()
            ? tr("None: pick provinces or draw a polygon on the Map page and "
                 "use it as the catalog filter.")
            : tr("%1 (%n ring(s))", nullptr, int(kept.polygons.size()))
                  .arg(kept.areaName.isEmpty() ? tr("drawn area")
                                               : kept.areaName));
  }
  const QString region = svc_->regionCatalog();
  regionNote_->setVisible(!region.isEmpty());
  regionText_->setText(
      tr("Catalog: %1, the region's own events (%2). The catalog field "
         "below is not read meanwhile.")
          .arg(svc_->regionName(), QFileInfo(region).fileName()));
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
