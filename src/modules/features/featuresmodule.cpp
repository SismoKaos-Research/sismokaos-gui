#include "studyui/studyinputs.h"
#include "study/store.h"
#include "study/runs.h"
#include "study/runinfo.h"
#include "study/activecase.h"
#include "studyui/contextbar.h"
#include "modules/features/featuresmodule.h"

#include "core/card.h"
#include "core/pill.h"
#include "core/stepstrip.h"
#include "core/ui.h"

#include <QCheckBox>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSplitter>
#include <QTabWidget>
#include <QVBoxLayout>

#include <stdexcept>

#include "fx/engine.h"
#include "fx/features.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/features/configpane.h"
#include "modules/features/previewpane.h"
#include "modules/features/resultspane.h"
#include "study/waveindex.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

namespace skg {

namespace {
const QString kSettingsData = QStringLiteral("features/dataDir");
const QString kSettingsOut = QStringLiteral("features/outDir");
const QString kSettingsConfig = QStringLiteral("features/configPath");
const QString kSettingsCalibration = QStringLiteral("features/calibrationFile");

// A column of cards that scrolls when the window is short.
QScrollArea *scrolling(QWidget *inner, QWidget *parent) {
  auto *scroll = new QScrollArea(parent);
  scroll->setWidget(inner);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  return scroll;
}

QWidget *column(QWidget *parent, std::initializer_list<QWidget *> cards,
                bool stretch = true) {
  auto *w = new QWidget(parent);
  auto *l = new QVBoxLayout(w);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(14);
  for (QWidget *c : cards)
    l->addWidget(c);
  if (stretch)
    l->addStretch(1);
  return w;
}

QSplitter *sideBySide(QWidget *parent, QWidget *left, QWidget *right) {
  auto *split = new QSplitter(Qt::Horizontal, parent);
  split->addWidget(left);
  split->addWidget(right);
  split->setChildrenCollapsible(false);
  split->setHandleWidth(14);
  split->setStretchFactor(0, 1);
  split->setStretchFactor(1, 1);
  return split;
}
} // namespace

QWidget *FeaturesModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new FeaturesWidget(ctx, parent);
}

QList<Step> FeaturesModule::createSteps(AppContext &ctx, QWidget *parent) {
  auto *w = new FeaturesWidget(ctx, parent, true);
  Step pre;
  pre.id = QStringLiteral("features.preprocess");
  pre.group = group();
  pre.title = [] { return tr("Filter and window"); };
  pre.description = [] {
    return tr("Preprocessing: the station, the period read, the filter, "
              "the windows and the bands");
  };
  pre.widget = w;
  pre.order = 30;
  Step chaos;
  chaos.id = QStringLiteral("features.chaos");
  chaos.group = group();
  chaos.title = [] { return tr("Chaos features"); };
  chaos.description = [] {
    return tr("The chaos parameters, calibrated on quiet periods, and the "
              "feature extraction");
  };
  chaos.widget = w->chaosPage();
  chaos.order = 35;
  return {pre, chaos};
}

FeaturesWidget::FeaturesWidget(AppContext ctx, QWidget *parent, bool split)
    : QWidget(parent), ctx_(ctx) {
  config_ = new ConfigPane(this);
  studyBar_ = new StudyInputsBar(ctx_.study, ctx_.settings,
                                 QStringLiteral("features/useStudy"),
                                 StudyInputsBar::Needs::CaseAndStation,
                                 study::kToolFeatures, this);

  // ===== Filter and window ==================================================
  prepStrip_ = new StepStrip(this);
  prepPill_ = new Pill(this);
  prepPill_->hide();
  prepStrip_->addWidget(prepPill_);
  preprocess_ = prepStrip_->addButton(QString(), ui::Look::Outline);
  preprocess_->setObjectName(QStringLiteral("preprocessOnly"));
  nextChaos_ = prepStrip_->addButton(QString(), ui::Look::Dark);
  nextChaos_->setObjectName(QStringLiteral("nextChaos"));

  // Where the data, the output and the config are: the data and the
  // output come from the case while the study's inputs are used.
  dataDir_ = new QLineEdit(this);
  dataBrowse_ = new QPushButton(QStringLiteral("…"), this);
  dataBrowse_->setFixedWidth(32);
  outDir_ = new QLineEdit(this);
  outBrowse_ = new QPushButton(QStringLiteral("…"), this);
  outBrowse_->setFixedWidth(32);
  configPath_ = new QLineEdit(this);
  configLoad_ = new QPushButton(this);
  configSave_ = new QPushButton(this);
  dataLabel_ = new QLabel(this);
  outLabel_ = new QLabel(this);
  configLabel_ = new QLabel(this);
  auto line = [this](QWidget *a, QWidget *b, QWidget *c = nullptr) {
    auto *w = new QWidget(this);
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(a, 1);
    l->addWidget(b);
    if (c)
      l->addWidget(c);
    return w;
  };
  paths_ = new QWidget(this);
  paths_->setObjectName(QStringLiteral("featuresPaths"));
  auto *top = new QFormLayout(paths_);
  top->setContentsMargins(0, 0, 0, 0);
  top->addRow(dataLabel_, line(dataDir_, dataBrowse_));
  top->addRow(outLabel_, line(outDir_, outBrowse_));
  top->addRow(configLabel_, line(configPath_, configLoad_, configSave_));

  // The filter on the left; an hour of the signal and the bands on the
  // right.
  preview_ = new PreviewPane(this);
  preview_->setSource([this] {
    fx::Config cfg = assemble();
    // With the study's case, the files a run of the case would read.
    const study::Study *s = studyBar_->study();
    const study::Case *c = studyBar_->currentCase();
    const study::StationRef *st = studyBar_->currentStation();
    if (s && c && st)
      cfg.inputFiles = study::chooseWaveFiles(*s,
                                              *study::WaveIndex::shared(s->dir),
                                              *st, c->spanStart(), c->time)
                           .files;
    return cfg;
  });
  auto *prepLeft = scrolling(column(this, {config_->filterCard()}), this);
  auto *prepSplit = new QSplitter(Qt::Vertical, this);
  prepSplit->addWidget(preview_->card());
  prepSplit->addWidget(config_->bandsCard());
  prepSplit->setChildrenCollapsible(false);
  prepSplit->setHandleWidth(14);
  preview_->card()->setMinimumHeight(240);
  config_->bandsCard()->setMinimumHeight(200);
  auto *prepRight = prepSplit;
  auto *prepBody = sideBySide(this, prepLeft, prepRight);
  ui::persistSplitter(prepBody, ctx_.settings,
                      QStringLiteral("features/preprocessSplit"));

  // ===== Chaos features =====================================================
  auto *chaos = new QWidget(split ? nullptr : this);
  chaos->setObjectName(QStringLiteral("featuresChaos"));
  chaosPage_ = chaos;
  chaosStrip_ = new StepStrip(chaos);
  chaosPill_ = new Pill(chaos);
  chaosPill_->hide();
  chaosStrip_->addWidget(chaosPill_);
  saveRecipe_ = chaosStrip_->addButton(QString(), ui::Look::Outline);
  saveRecipe_->setObjectName(QStringLiteral("featuresSaveRecipe"));
  runCase_ = chaosStrip_->addButton(QString(), ui::Look::Outline);
  runCase_->setObjectName(QStringLiteral("runThisCase"));
  runMissing_ = chaosStrip_->addButton(QString(), ui::Look::Primary);
  runMissing_->setObjectName(QStringLiteral("runMissing"));
  folders_ = new QLabel(chaos);
  folders_->setObjectName(QStringLiteral("featuresFolders"));
  folders_->setProperty("role", QStringLiteral("hint"));
  folders_->setWordWrap(true);

  // The calibration card also holds the reuse of an earlier one.
  reuseCalibration_ = new QCheckBox(chaos);
  calibrationFile_ = new QLineEdit(chaos);
  calibrationBrowse_ = new QPushButton(QStringLiteral("…"), chaos);
  calibrationBrowse_->setFixedWidth(32);
  config_->calibrationCard()->body()->addWidget(reuseCalibration_);
  {
    auto *w = new QWidget(chaos);
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(calibrationFile_, 1);
    l->addWidget(calibrationBrowse_);
    config_->calibrationCard()->body()->addWidget(w);
  }

  // The run: which bands, the buttons, and its log and results.
  runCard_ = new Card(chaos);
  runCard_->setObjectName(QStringLiteral("runCard"));
  runCard_->setIcon(QStringLiteral("runs"));
  bandFilter_ = new QLineEdit(chaos);
  bandsLabel_ = new QLabel(chaos);
  run_ = new QPushButton(chaos);
  run_->setObjectName(QStringLiteral("featuresRun"));
  dryRun_ = new QPushButton(chaos);
  stop_ = new QPushButton(chaos);
  runNote_ = new QLabel(chaos);
  runNote_->setProperty("role", QStringLiteral("hint"));
  runNote_->setWordWrap(true);
  auto *form = new QFormLayout;
  form->addRow(bandsLabel_, bandFilter_);
  runCard_->body()->addLayout(form);
  auto *buttons = new QHBoxLayout;
  buttons->addWidget(run_);
  buttons->addWidget(dryRun_);
  buttons->addStretch(1);
  buttons->addWidget(stop_);
  runCard_->body()->addLayout(buttons);
  runCard_->body()->addWidget(runNote_);
  status_ = new QPlainTextEdit(chaos);
  status_->setReadOnly(true);
  status_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  results_ = new ResultsPane(chaos);
  tabs_ = new QTabWidget(chaos);
  tabs_->addTab(status_, QString());
  tabs_->addTab(results_, QString());
  tabs_->setMinimumHeight(260);
  runCard_->body()->addWidget(tabs_, 1);

  // The columns a run writes, from the extraction itself.
  columnsCard_ = new Card(chaos);
  columnsCard_->setObjectName(QStringLiteral("columnsCard"));
  columnsCard_->setIcon(QStringLiteral("analysis"));
  columns_ = new QLabel(chaos);
  columns_->setObjectName(QStringLiteral("featureColumns"));
  columns_->setWordWrap(true);
  columns_->setTextFormat(Qt::RichText);
  columnsCard_->body()->addWidget(columns_);

  auto *chaosLeft = scrolling(
      column(chaos, {config_->chaosCard(), config_->calibrationCard()}),
      chaos);
  auto *chaosRight = scrolling(column(chaos, {runCard_, columnsCard_}, false),
                               chaos);
  runCard_->setMinimumHeight(420);
  auto *chaosBody = sideBySide(chaos, chaosLeft, chaosRight);
  ui::persistSplitter(chaosBody, ctx_.settings,
                      QStringLiteral("features/chaosSplit"));
  auto *chaosLayout = new QVBoxLayout(chaos);
  chaosLayout->setContentsMargins(0, 0, 0, 0);
  chaosLayout->setSpacing(12);
  chaosLayout->addWidget(chaosStrip_);
  chaosLayout->addWidget(folders_);
  chaosLayout->addWidget(chaosBody, 1);
  chaos->installEventFilter(this);

  // ===== this page ==========================================================
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(12);
  layout->addWidget(prepStrip_);
  layout->addWidget(studyBar_);
  layout->addWidget(paths_);
  layout->addWidget(prepBody, split ? 1 : 2);
  if (!split) {
    // Both steps on one page: the chaos step under the filter.
    prepBody->setMinimumHeight(420);
    chaos->setMinimumHeight(560);
    layout->addWidget(chaos, 3);
  }

  // --- behaviour ------------------------------------------------------------
  connect(dataBrowse_, &QPushButton::clicked, this,
          [this] { chooseDir(dataDir_); });
  connect(outBrowse_, &QPushButton::clicked, this,
          [this] { chooseDir(outDir_); });
  connect(dataDir_, &QLineEdit::editingFinished, this, [this] {
    ctx_.settings->setValue(kSettingsData, dataDir_->text());
    if (outDir_->text().isEmpty() && !dataDir_->text().isEmpty()) {
      outDir_->setText(
          QDir(dataDir_->text()).filePath(QStringLiteral("results")));
      emit outDir_->editingFinished();
    }
    updateStudyActions();
  });
  connect(outDir_, &QLineEdit::editingFinished, this, [this] {
    ctx_.settings->setValue(kSettingsOut, outDir_->text());
    results_->setDirectory(outDir_->text());
    updateStudyActions();
  });
  connect(configLoad_, &QPushButton::clicked, this,
          &FeaturesWidget::loadConfig);
  connect(configSave_, &QPushButton::clicked, this,
          &FeaturesWidget::saveConfig);
  connect(calibrationBrowse_, &QPushButton::clicked, this, [this] {
    const QString start =
        outDir_->text().isEmpty() ? QDir::homePath() : outDir_->text();
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a calibration"), start,
        tr("Calibrations (*_calibration.json);;All files (*)"));
    if (!path.isEmpty()) {
      calibrationFile_->setText(path);
      reuseCalibration_->setChecked(true);
      ctx_.settings->setValue(kSettingsCalibration, path);
    }
  });
  connect(reuseCalibration_, &QCheckBox::toggled, this,
          &FeaturesWidget::updateControls);
  connect(run_, &QPushButton::clicked, this, [this] { start(Mode::Run); });
  connect(preprocess_, &QPushButton::clicked, this,
          [this] { start(Mode::PreprocessOnly); });
  connect(dryRun_, &QPushButton::clicked, this,
          [this] { start(Mode::DryRun); });
  connect(stop_, &QPushButton::clicked, this, &FeaturesWidget::stop);
  connect(nextChaos_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("features.chaos"));
  });
  connect(runCase_, &QPushButton::clicked, this,
          [this] { runOnRunsPage(true); });
  connect(runMissing_, &QPushButton::clicked, this,
          [this] { runOnRunsPage(false); });
  connect(saveRecipe_, &QPushButton::clicked, this,
          [this] { studyBar_->saveRecipe(recipeSettings()); });
  // The columns written follow "chaos features only".
  connect(config_, &ConfigPane::edited, this, &FeaturesWidget::updateColumns);

  retranslate();
  dataDir_->setText(ctx_.settings->value(kSettingsData).toString());
  outDir_->setText(ctx_.settings->value(kSettingsOut).toString());
  configPath_->setText(ctx_.settings->value(kSettingsConfig).toString());
  calibrationFile_->setText(
      ctx_.settings->value(kSettingsCalibration).toString());
  if (!configPath_->text().isEmpty() && QFileInfo::exists(configPath_->text()))
    config_->setConfig(fx::Config::load(configPath_->text()));
  results_->setDirectory(outDir_->text());
  connect(studyBar_, &StudyInputsBar::inputsChanged, this,
          &FeaturesWidget::applyStudyInputs);
  connect(studyBar_, &StudyInputsBar::recipeRequested, this,
          [this] { studyBar_->saveRecipe(recipeSettings()); });
  // The recipe, its cells and the active case are the study's: follow it.
  if (ctx_.study)
    connect(ctx_.study, &study::StudyStore::changed, this,
            &FeaturesWidget::updateStudyActions);
  if (study::ActiveCase *a =
          ctx_.active ? ctx_.active : study::ActiveCase::of(ctx_.study))
    connect(a, &study::ActiveCase::changed, this,
            &FeaturesWidget::updateStudyActions);
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if ((id == QLatin1String("features") ||
                   id == QLatin1String("features.preprocess")) &&
                  args.contains(QStringLiteral("station")))
                takeStation(args);
            });
  applyStudyInputs();
  updateControls();
  updateColumns();
}

void FeaturesWidget::takeStation(const QVariantMap &args) {
  const QString code =
      args.value(QStringLiteral("station")).toString().trimmed().toUpper();
  if (code.isEmpty())
    return;
  if (studyBar_->active()) {
    // The bar follows the active case and refills the page from it.
    if (study::ActiveCase *a = studyBar_->activeCase();
        a && a->selectStation(code))
      return;
    if (held()) {
      say(tr("%1 is in none of the study's cases, so this page, which works "
             "on the active case, cannot take it. Tick it in a case on the "
             "Cases step, or untick \"Use the inputs of the study\" to work "
             "on it without the study.")
              .arg(code));
      return;
    }
  }
  fx::Config cfg = config_->config();
  cfg.station = code;
  if (args.contains(QStringLiteral("lat")) &&
      args.contains(QStringLiteral("lon"))) {
    cfg.calibration.stationLat = args.value(QStringLiteral("lat")).toDouble();
    cfg.calibration.stationLon = args.value(QStringLiteral("lon")).toDouble();
  }
  config_->setConfig(cfg);
  updateControls();
}

void FeaturesWidget::chooseDir(QLineEdit *target) {
  const QString start =
      target->text().isEmpty() ? QDir::homePath() : target->text();
  const QString dir =
      QFileDialog::getExistingDirectory(this, tr("Choose a directory"), start);
  if (dir.isEmpty())
    return;
  target->setText(dir);
  emit target->editingFinished();
}

void FeaturesWidget::loadConfig() {
  const QString start =
      configPath_->text().isEmpty()
          ? (dataDir_->text().isEmpty() ? QDir::homePath() : dataDir_->text())
          : QFileInfo(configPath_->text()).absolutePath();
  const QString path =
      QFileDialog::getOpenFileName(this, tr("Load a config"), start,
                                   tr("Config files (*.json);;All files (*)"));
  if (path.isEmpty())
    return;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    QMessageBox::warning(this, tr("Config"), tr("Cannot read %1.").arg(path));
    return;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isObject()) {
    QMessageBox::warning(this, tr("Config"),
                         tr("%1 is not a JSON object.").arg(path));
    return;
  }
  config_->setConfig(fx::Config::fromJson(doc.object()));
  configPath_->setText(path);
  ctx_.settings->setValue(kSettingsConfig, path);
  say(tr("Loaded %1").arg(path));
  // What belongs to the case stays the case's.
  applyStudyInputs();
  updateColumns();
}

void FeaturesWidget::saveConfig() {
  QString path = configPath_->text();
  if (path.isEmpty()) {
    const QString start =
        outDir_->text().isEmpty() ? QDir::homePath() : outDir_->text();
    path = QFileDialog::getSaveFileName(this, tr("Save the config"),
                                        QDir(start).filePath("config.json"),
                                        tr("Config files (*.json)"));
    if (path.isEmpty())
      return;
  }
  if (!config_->config().save(path)) {
    QMessageBox::warning(this, tr("Config"), tr("Cannot write %1.").arg(path));
    return;
  }
  configPath_->setText(path);
  ctx_.settings->setValue(kSettingsConfig, path);
  say(tr("Saved %1").arg(path));
}

bool FeaturesWidget::held() const {
  return studyBar_->study() && studyBar_->currentStation();
}

void FeaturesWidget::applyStudyInputs() {
  const study::Study *s = studyBar_->study();
  const study::StationRef *st = studyBar_->currentStation();
  // Held to the study: the station's folder, the station and the period
  // are the case's, not edited here, and the folder fields are put away
  // (unticking the bar's box brings them back).
  const bool isHeld = s && st;
  dataDir_->setReadOnly(isHeld);
  dataBrowse_->setEnabled(!isHeld);
  dataLabel_->setVisible(!studyBar_->active());
  dataDir_->parentWidget()->setVisible(!studyBar_->active());
  outLabel_->setVisible(!studyBar_->active());
  outDir_->parentWidget()->setVisible(!studyBar_->active());
  config_->setHeld(isHeld);
  preview_->clear(); // another station, another case
  if (!s) {
    updateStudyActions();
    return;
  }
  fx::Config cfg = config_->config();
  // A study with no catalog of its own leaves the page's catalog alone:
  // the built-in list of large earthquakes cannot calibrate anything.
  if (!s->catalog.isEmpty())
    cfg.calibration.catalog = s->catalogPath();
  if (st) {
    cfg.station = st->code;
    cfg.calibration.stationLat = st->lat;
    cfg.calibration.stationLon = st->lon;
    const QString dir = s->dataDirFor(*st);
    if (dataDir_->text() != dir) {
      dataDir_->setText(dir);
      ctx_.settings->setValue(kSettingsData, dir);
    }
  }
  // The period read is the case's span, as a run of the recipe reads it:
  // [span start, the event).
  if (const study::Case *c = studyBar_->currentCase()) {
    cfg.startEpoch = double(c->spanStart().toSecsSinceEpoch());
    cfg.endEpoch = double(c->time.toSecsSinceEpoch());
  }
  config_->setConfig(cfg);
  updateStudyActions();
}

QVariantMap FeaturesWidget::recipeSettings() const {
  fx::Config cfg = config_->config();
  cfg.dataDir.clear();
  cfg.outputRoot.clear();
  cfg.calibrationFile.clear();
  cfg.calibration.catalog.clear(); // a run uses the study's
  cfg.calibration.stationCoords.clear();
  cfg.calibration.stationLat.reset();
  cfg.calibration.stationLon.reset();
  // A run reads its case's span.
  cfg.startEpoch.reset();
  cfg.endEpoch.reset();
  return {{QStringLiteral("config_json"),
           QString::fromUtf8(
               QJsonDocument(cfg.toJson()).toJson(QJsonDocument::Indented))}};
}

const study::Recipe *FeaturesWidget::recipe() const {
  if (!ctx_.study || !ctx_.study->isOpen())
    return nullptr;
  for (const study::Recipe &r : ctx_.study->study().recipes)
    if (r.tool == study::kToolFeatures)
      return &r;
  return nullptr;
}

void FeaturesWidget::runOnRunsPage(bool thisCase) {
  const study::Recipe *r = recipe();
  if (!r || !ctx_.nav)
    return;
  // The Runs page runs the missing and stale cells of the recipe: all of
  // them, or the active case's station only; the user stays on the step.
  QVariantMap args{{QStringLiteral("runRecipe"), r->id}, {kNavShow, false}};
  if (thisCase) {
    const study::Case *c = studyBar_->currentCase();
    const study::StationRef *st = studyBar_->currentStation();
    if (!c || !st)
      return;
    args.insert(QStringLiteral("case"), c->id);
    args.insert(QStringLiteral("station"), st->code);
  }
  ctx_.nav->show(QStringLiteral("runs"), args);
}

void FeaturesWidget::updateStudyActions() {
  // The recipe the strips speak of, and what is still to run of it.
  const study::Recipe *r = studyBar_->active() ? recipe() : nullptr;
  const bool study = studyBar_->active();
  QString caption;
  if (r)
    caption = tr("Current step · recipe \"%1\" revision %2")
                  .arg(r->name)
                  .arg(r->revision);
  prepStrip_->setCaption(caption);
  chaosStrip_->setCaption(caption);
  prepStrip_->setHint(
      r ? tr("The settings are part of the recipe: changing them and saving "
             "the recipe again makes the runs made with it stale.")
        : QString());
  int toRun = 0;
  if (r) {
    const study::Study &s = ctx_.study->study();
    for (const study::Case &c : s.cases)
      for (const study::StationRef &st : c.stations) {
        const study::CellState state = study::cellOf(s, c, st.code, *r).state;
        toRun += state == study::CellState::Missing ||
                         state == study::CellState::Stale
                     ? 1
                     : 0;
      }
  }
  saveRecipe_->setVisible(study && !r);
  runCase_->setVisible(study && r);
  runMissing_->setVisible(study && r);
  runCase_->setEnabled(ctx_.nav && studyBar_->currentStation());
  runMissing_->setEnabled(ctx_.nav && toRun > 0);
  runMissing_->setText(tr("Run missing for every case (%1)").arg(toRun));
  ui::setLook(saveRecipe_, study && !r ? ui::Look::Primary : ui::Look::Outline);
  // Where a run of this page reads and writes, when the folders are on the
  // other step.
  folders_->setVisible(!study);
  folders_->setText(
      tr("Reads %1 and writes into %2; the folders are set on the Filter and "
         "window step.")
          .arg(dataDir_->text().isEmpty() ? tr("(no waveform folder yet)")
                                          : dataDir_->text(),
               outDir_->text().isEmpty() ? tr("(no output folder yet)")
                                         : outDir_->text()));
  updateStatus();
}

void FeaturesWidget::updateStatus() {
  // The state of the active cell, as the Runs page shows it; and this
  // page's own run while it goes on.
  const bool running = running_ != nullptr;
  for (Pill *p : {prepPill_, chaosPill_}) {
    p->setVisible(running);
    if (running)
      p->set(Pill::Kind::Running, tr("running: %1").arg(running_->name()));
  }
  QWidget *shown = isVisible() ? static_cast<QWidget *>(this)
                   : chaosPage_ && chaosPage_->isVisible() ? chaosPage_.data()
                                                           : nullptr;
  ContextBar *bar = shown ? ContextBar::forWidget(shown) : nullptr;
  if (!bar)
    return;
  const study::Recipe *r = studyBar_->active() ? recipe() : nullptr;
  const study::Case *c = studyBar_->currentCase();
  const study::StationRef *st = studyBar_->currentStation();
  if (!studyBar_->active() || !c) {
    bar->setStatus(QString());
    return;
  }
  if (!r) {
    bar->setStatus(tr("no features recipe yet"), Pill::Kind::Missing);
    return;
  }
  if (!st) {
    bar->setStatus(tr("no station ticked"), Pill::Kind::Missing);
    return;
  }
  const study::Cell cell = study::cellOf(ctx_.study->study(), *c, st->code, *r);
  if (study::LiveRuns::contains(cell.dir)) {
    bar->setStatus(tr("features running"), Pill::Kind::Running);
    return;
  }
  switch (cell.state) {
  case study::CellState::Done:
    bar->setStatus(tr("features done"), Pill::Kind::Ok);
    break;
  case study::CellState::Stale:
    bar->setStatus(tr("features stale"), Pill::Kind::Stale);
    break;
  case study::CellState::Failed:
    bar->setStatus(tr("features failed"), Pill::Kind::Failed);
    break;
  case study::CellState::Blocked:
    bar->setStatus(tr("features cannot run yet"), Pill::Kind::Missing);
    break;
  case study::CellState::NotApplicable:
    bar->setStatus(QString());
    break;
  case study::CellState::Missing:
    bar->setStatus(tr("features not run yet"), Pill::Kind::Missing);
    break;
  }
}

void FeaturesWidget::updateColumns() {
  // fx::featureNames() per component, the component taken off: the same
  // names for E, N and Z.
  const bool chaosOnly = config_->config().chaosOnly;
  const QStringList all = fx::featureNames(chaosOnly);
  QStringList chaos, stats, cross;
  const QStringList chaosKeys{QStringLiteral("WOLF_LYE"),
                              QStringLiteral("ROS_SHORT"),
                              QStringLiteral("ROS_LONG"),
                              QStringLiteral("SAMP_ENT"),
                              QStringLiteral("CORR_DIM")};
  for (const QString &n : all) {
    if (n.size() > 2 && n.at(1) == QLatin1Char('_') &&
        QStringLiteral("ENZ").contains(n.at(0))) {
      const QString key = n.mid(2);
      QStringList &into = chaosKeys.contains(key) ? chaos : stats;
      if (!into.contains(key))
        into << key;
    } else {
      cross << n;
    }
  }
  const auto group = [](const QString &caption, const QStringList &names) {
    return names.isEmpty()
               ? QString()
               : QStringLiteral("<p><b>%1</b><br>%2</p>")
                     .arg(caption.toHtmlEscaped(),
                          names.join(QStringLiteral(" · ")).toHtmlEscaped());
  };
  columns_->setText(
      group(ui::caps(tr("Chaos, for E, N and Z")), chaos) +
      group(ui::caps(tr("Statistics and spectrum, for E, N and Z")), stats) +
      group(ui::caps(tr("Between the components")), cross) +
      QStringLiteral("<p>%1</p>")
          .arg(tr("Each column also has a _DEV twin (its first "
                  "differences), and *_INTERP_FRAC says how much of a "
                  "window was filled in over gaps. A run writes "
                  "_features.csv and .npy, _run_metadata.json and "
                  "_calibration.json.")
                   .toHtmlEscaped()));
}

fx::Config FeaturesWidget::assemble() const {
  fx::Config cfg = config_->config();
  cfg.dataDir = dataDir_->text().trimmed();
  cfg.outputRoot = outDir_->text().trimmed();
  if (reuseCalibration_->isChecked())
    cfg.calibrationFile = calibrationFile_->text().trimmed();
  // The station list embedded with the tdvms port (AFAD's) stands in when
  // none is given and the position is not set directly.
  if (cfg.calibration.stationCoords.isEmpty() &&
      !(cfg.calibration.stationLat && cfg.calibration.stationLon))
    cfg.calibration.stationCoords = QStringLiteral(":/tdvms/data/stations.csv");
  cfg.bandFilter.clear();
  for (const QString &b : bandFilter_->text().split(',', Qt::SkipEmptyParts))
    cfg.bandFilter << b.trimmed();
  return cfg;
}

void FeaturesWidget::say(const QString &line) {
  status_->appendPlainText(line);
  tabs_->setCurrentWidget(status_);
}

void FeaturesWidget::start(Mode mode) {
  if (running_)
    return;
  const fx::Config cfg = assemble();
  // With the study's inputs the folders are put away: running here means
  // choosing them, without the study; the study runs on the Runs page.
  const QString withoutStudy =
      studyBar_->active()
          ? QLatin1Char(' ') +
                tr("The folders are set with the study's inputs unticked; "
                   "with them, \"Run for this case\" runs the study's "
                   "recipe on the Runs page.")
          : QString();
  if (cfg.dataDir.isEmpty() || !QDir(cfg.dataDir).exists()) {
    QMessageBox::warning(this, tr("Features"),
                         tr("Choose the data directory first.") +
                             withoutStudy);
    return;
  }
  if (cfg.outputRoot.isEmpty()) {
    QMessageBox::warning(this, tr("Features"),
                         tr("Choose the output directory first.") +
                             withoutStudy);
    return;
  }
  QList<fx::Config> runs;
  try {
    runs = cfg.bandRuns();
  } catch (const std::invalid_argument &e) {
    QMessageBox::warning(this, tr("Features"), QString::fromUtf8(e.what()));
    return;
  }
  QStringList problems = cfg.validate();
  if (!cfg.bands.isEmpty())
    for (const fx::Config &run : runs)
      for (const QString &p : run.validate())
        problems << tr("band %1: %2").arg(run.band, p);
  if (!problems.isEmpty()) {
    QMessageBox::warning(this, tr("Invalid configuration"),
                         problems.join('\n'));
    return;
  }
  for (const QString &w : cfg.warnings())
    say(tr("Warning: %1").arg(w));
  if (mode == Mode::DryRun) {
    say(tr("Dry run: %n run(s)", nullptr, runs.size()));
    for (const fx::Config &run : runs)
      say(QStringLiteral(
              "  %1: %2-%3 Hz at %4 Hz, %5 s windows every %6 s -> %7")
              .arg(run.band.isEmpty() ? tr("(single run)") : run.band)
              .arg(run.freqmin)
              .arg(run.freqmax)
              .arg(run.fs)
              .arg(run.winSec)
              .arg(run.stepSec)
              .arg(run.outputRoot));
    return;
  }
  if (mode == Mode::Run && cfg.calibrationFile.isEmpty() &&
      cfg.calibration.catalog.isEmpty()) {
    QMessageBox::warning(
        this, tr("Features"),
        tr("A full run calibrates the chaos parameters on quiet periods, which "
           "needs the "
           "earthquake catalog (and the station list or position). Set them in "
           "the "
           "calibration group, or reuse a previous run's calibration."));
    return;
  }

  const bool preprocessOnly = mode == Mode::PreprocessOnly;
  const QString name =
      (preprocessOnly ? tr("preprocess %1") : tr("features %1"))
          .arg(cfg.station);
  const QString desc = tr("%n run(s) over %1 into %2", nullptr, runs.size())
                           .arg(cfg.dataDir, cfg.outputRoot);
  QPointer<FeaturesWidget> self(this);
  auto *job = new TaskJob(
      name, QStringLiteral("sismokaos"), desc, [=](TaskContext &ctx) -> int {
        QStringList failed;
        const int total = runs.size();
        for (int i = 0; i < total; ++i) {
          if (ctx.cancelled())
            break;
          const fx::Config &run = runs[i];
          if (!run.band.isEmpty())
            ctx.log(QStringLiteral("=== %1 (%2/%3): %4-%5 Hz at %6 Hz ===")
                        .arg(run.band)
                        .arg(i + 1)
                        .arg(total)
                        .arg(run.freqmin)
                        .arg(run.freqmax)
                        .arg(run.fs));
          fx::RunHooks hooks;
          hooks.log = [&](const QString &m) { ctx.log(m); };
          hooks.shouldStop = [&] { return ctx.cancelled(); };
          hooks.phase = [&](const QString &p) {
            ctx.log(QStringLiteral(" %1").arg(p));
          };
          // One bar over the phases of every band; it never goes back.
          hooks.overall = [&, i](const fx::RunProgress &p) {
            const QString band =
                total > 1 ? QStringLiteral("%1 (%2/%3) · ")
                                .arg(run.band)
                                .arg(i + 1)
                                .arg(total)
                          : QString();
            ctx.progress((i + p.fraction) / double(total), band + p.text);
          };
          try {
            const fx::RunResult r = preprocessOnly
                                        ? fx::runPreprocessOnly(run, hooks)
                                        : fx::runPipeline(run, hooks);
            if (r.stopped)
              ctx.log(tr("stopped"));
            else if (preprocessOnly)
              ctx.log(tr("wrote %1").arg(r.rawF32));
            else if (!r.featuresNpy.isEmpty())
              ctx.log(tr("wrote %1 (%n window(s))", nullptr, r.windows)
                          .arg(r.featuresNpy));
          } catch (const std::exception &e) {
            ctx.log(tr("Pipeline error: %1").arg(QString::fromUtf8(e.what())));
            failed << (run.band.isEmpty() ? tr("run") : run.band);
          }
          QMetaObject::invokeMethod(
              self.data(),
              [self] {
                if (self)
                  self->results_->refresh();
              },
              Qt::QueuedConnection);
        }
        if (!failed.isEmpty()) {
          ctx.log(tr("Failed: %1").arg(failed.join(", ")));
          return 1;
        }
        return 0;
      });
  running_ = ctx_.jobs->add(job);
  connect(running_, &Job::lineReceived, this, &FeaturesWidget::say);
  connect(running_, &Job::stateChanged, this, [this] {
    if (running_ && running_->state() != Job::State::Running) {
      running_ = nullptr;
      results_->refresh();
      updateControls();
    }
  });
  updateControls();
}

void FeaturesWidget::stop() {
  if (running_)
    running_->cancel();
}

void FeaturesWidget::updateControls() {
  const bool idle = running_ == nullptr;
  run_->setEnabled(idle);
  preprocess_->setEnabled(idle);
  dryRun_->setEnabled(idle);
  stop_->setEnabled(!idle);
  calibrationFile_->setEnabled(reuseCalibration_->isChecked());
  calibrationBrowse_->setEnabled(reuseCalibration_->isChecked());
  runNote_->setText(idle ? tr("Run: calibrate on quiet periods, then extract "
                              "features per band. "
                              "Preprocess: filtered, decimated E/N/Z as "
                              "float32 only. The log goes to "
                              "the jobs panel and the Status tab.")
                         : tr("Running. Stop finishes the window in progress "
                              "and writes nothing."));
  updateStatus();
}

void FeaturesWidget::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void FeaturesWidget::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  // Over a page with a context bar the case and the station are chosen
  // there; the bar here keeps its tick and the recipe button.
  if (ContextBar::forWidget(this))
    studyBar_->setPickersVisible(false);
  updateStudyActions();
}

bool FeaturesWidget::eventFilter(QObject *o, QEvent *e) {
  // The chaos step shown: the context bar over it says how its cell is.
  if (o == chaosPage_ && e->type() == QEvent::Show) {
    if (ContextBar::forWidget(chaosPage_))
      studyBar_->setPickersVisible(false);
    updateStudyActions();
  }
  return QWidget::eventFilter(o, e);
}

void FeaturesWidget::retranslate() {
  prepStrip_->setTitle(tr("Signal preprocessing and windowing"));
  chaosStrip_->setTitle(tr("Chaos features and quiet-period calibration"));
  nextChaos_->setText(tr("Next: chaos features →"));
  nextChaos_->setToolTip(ui::helpText(
      tr("The chaos parameters, their calibration on quiet periods, and "
         "the run.")));
  saveRecipe_->setText(tr("Save as recipe…"));
  saveRecipe_->setToolTip(ui::helpText(
      tr("The study has no features recipe yet. This saves the settings of "
         "both steps as one, to run on every case from the Runs page.")));
  runCase_->setText(tr("Run for this case"));
  runCase_->setToolTip(ui::helpText(
      tr("Runs the study's features recipe on the active case and station, "
         "on the Runs page, where its progress and its log are.")));
  runMissing_->setToolTip(ui::helpText(
      tr("Runs the study's features recipe on every case and station where "
         "it is missing or stale, on the Runs page.")));
  preview_->retranslate();
  runCard_->setTitle(tr("Run"));
  columnsCard_->setTitle(tr("Output columns"));
  dataLabel_->setText(tr("Waveform folder"));
  outLabel_->setText(tr("Output directory"));
  configLabel_->setText(tr("Config"));
  configLoad_->setText(tr("Load…"));
  configSave_->setText(tr("Save"));
  dataDir_->setPlaceholderText(tr("miniSEED files and zips of one station"));
  outDir_->setPlaceholderText(tr("where the results go"));
  configPath_->setPlaceholderText(tr("config.json (Rust or Python layout)"));
  reuseCalibration_->setText(tr("reuse a previous run's calibration"));
  bandsLabel_->setText(tr("Bands to run"));
  bandFilter_->setPlaceholderText(tr("comma-separated names; empty = all"));
  run_->setText(tr("Run"));
  ui::setPrimary(run_);
  status_->setPlaceholderText(tr("The run log appears here."));
  preprocess_->setText(tr("Preprocess only"));
  dryRun_->setText(tr("Dry run"));
  stop_->setText(tr("Stop"));
  tabs_->setTabText(0, tr("Status"));
  tabs_->setTabText(1, tr("Results"));

  ui::setHelp({dataLabel_, dataDir_, dataBrowse_},
              tr("The folder with the miniSEED files of one station (E, N "
                 "and Z components). Zip archives in it are unpacked for "
                 "the run; other files are skipped."));
  ui::setHelp({outLabel_, outDir_, outBrowse_},
              tr("Where the feature tables and the run's records are "
                 "written. Empty: a folder named results under the data "
                 "directory."));
  ui::setHelp({configLabel_, configPath_},
              tr("A config.json holding all the settings on this page. "
                 "Load… reads one, Save writes the settings shown. Without "
                 "a file the defaults are used."));
  configLoad_->setToolTip(ui::helpText(
      tr("Reads a config.json into the settings, in the layout of the "
         "Rust tool or of the Python tool.")));
  configSave_->setToolTip(ui::helpText(
      tr("Writes the settings currently shown to the config file.")));
  ui::setHelp(reuseCalibration_,
              tr("Takes the chaos parameters from the calibration file of "
                 "an earlier run (same station, same sampling rate) "
                 "instead of calibrating again. The catalog is then not "
                 "needed."));
  ui::setHelp({calibrationFile_, calibrationBrowse_},
              tr("The <name>_calibration.json of the earlier run whose "
                 "calibration is reused."));
  ui::setHelp(bandFilter_,
              tr("With bands in the settings: run only the bands named "
                 "here, separated by commas. Empty runs all of them."));
  run_->setToolTip(ui::helpText(
      tr("Calibrates the chaos parameters on quiet periods, then extracts "
         "the features window by window, for each band.")));
  preprocess_->setToolTip(ui::helpText(
      tr("Only filters and decimates the three components and writes them "
         "as one float32 stream, for training on waveforms instead of "
         "features.")));
  dryRun_->setToolTip(ui::helpText(
      tr("Checks the settings and lists the runs that would happen, "
         "without reading the data.")));
  stop_->setToolTip(ui::helpText(
      tr("Ends the job after the window in progress. Nothing partial is "
         "written.")));
  updateControls();
  updateColumns();
  updateStudyActions();
}

} // namespace skg
