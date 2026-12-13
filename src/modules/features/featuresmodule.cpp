#include "modules/features/featuresmodule.h"
#include "api/backend.h"
#include "api/jobsservice.h"
#include "study/activecase.h"
#include "study/runs.h"
#include "study/store.h"
#include "studyui/contextbar.h"
#include "studyui/studyinputs.h"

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

#include "jobs/job.h"
#include "modules/features/configpane.h"
#include "modules/features/previewpane.h"
#include "modules/features/resultspane.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

namespace skg {

namespace {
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
  config_ = new ConfigPane(&svc(), this);
  studyBar_ = new StudyInputsBar(
      ctx_.study, ctx_.settings, QStringLiteral("features/useStudy"),
      StudyInputsBar::Needs::CaseAndStation, study::kToolFeatures, this);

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
  preview_ = new PreviewPane(&svc(), this);
  preview_->setSource([this] {
    // With the study's case, the files a run of the case would read.
    const study::Case *c =
        studyBar_->study() ? studyBar_->currentCase() : nullptr;
    const study::StationRef *st = studyBar_->currentStation();
    return svc().previewConfig(c && st ? c->id : QString(),
                               st ? st->code : QString());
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
      column(chaos, {config_->chaosCard(), config_->calibrationCard()}), chaos);
  auto *chaosRight =
      scrolling(column(chaos, {runCard_, columnsCard_}, false), chaos);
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
  // The folders are the service's; it fills in the output folder when
  // there is none.
  connect(dataDir_, &QLineEdit::editingFinished, this, [this] {
    const QString out = svc().outDir();
    svc().setDataDir(dataDir_->text());
    if (svc().outDir() != out)
      results_->setDirectory(svc().outDir());
    updateStudyActions();
  });
  connect(outDir_, &QLineEdit::editingFinished, this, [this] {
    svc().setOutDir(outDir_->text());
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
      svc().setCalibrationFile(path);
      reuseCalibration_->setChecked(true);
    }
  });
  connect(calibrationFile_, &QLineEdit::editingFinished, this,
          [this] { svc().setCalibrationFile(calibrationFile_->text()); });
  connect(reuseCalibration_, &QCheckBox::toggled, this, [this](bool on) {
    svc().setReuseCalibration(on);
    updateControls();
  });
  connect(bandFilter_, &QLineEdit::textEdited, this,
          [this](const QString &text) { svc().setBandFilter(text); });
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
  // The folders changed elsewhere (a case, the other step); a run started
  // or ended, or wrote.
  connect(&svc(), &api::FeaturesService::changed, this,
          &FeaturesWidget::showPaths);
  connect(&svc(), &api::FeaturesService::runChanged, this, [this] {
    const quint64 id = svc().runningJob();
    if (id && id != shownJob_)
      if (Job *job = ctx_.api->jobs().find(id))
        connect(job, &Job::lineReceived, this, &FeaturesWidget::say);
    shownJob_ = id;
    updateControls();
  });
  connect(&svc(), &api::FeaturesService::resultsChanged, results_,
          &ResultsPane::refresh);

  retranslate();
  showPaths();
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

api::FeaturesService &FeaturesWidget::svc() const {
  return ctx_.api->features();
}

// The service's folders into the fields, except one being typed in.
void FeaturesWidget::showPaths() {
  const auto put = [](QLineEdit *e, const QString &text) {
    if (!e->hasFocus() && e->text() != text)
      e->setText(text);
  };
  put(dataDir_, svc().dataDir());
  put(outDir_, svc().outDir());
  put(configPath_, svc().configPath());
  put(calibrationFile_, svc().calibrationFile());
  if (bandFilter_->text() != svc().bandFilter() && !bandFilter_->hasFocus())
    bandFilter_->setText(svc().bandFilter());
  if (reuseCalibration_->isChecked() != svc().reuseCalibration()) {
    const QSignalBlocker block(reuseCalibration_);
    reuseCalibration_->setChecked(svc().reuseCalibration());
  }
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
  api::Error e;
  if (!svc().loadConfig(path, &e)) {
    QMessageBox::warning(this, tr("Config"), e.message);
    return;
  }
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
  QString saved;
  api::Error e;
  if (!svc().saveConfig(path, &saved, &e)) {
    QMessageBox::warning(this, tr("Config"), e.message);
    return;
  }
  say(tr("Saved %1").arg(saved));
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
  if (s) {
    // The station, its folder and position, the period read and the
    // study's catalogue: the case's.
    const study::Case *c = studyBar_->currentCase();
    api::Error e;
    svc().applyCase(c ? c->id : QString(), st ? st->code : QString(), &e);
  }
  updateStudyActions();
}

QVariantMap FeaturesWidget::recipeSettings() const {
  return svc().recipeSettings();
}

const study::Recipe *FeaturesWidget::recipe() const { return svc().recipe(); }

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

api::FeaturesRecipeState FeaturesWidget::recipeState() const {
  if (!studyBar_->active())
    return {};
  const study::Case *c = studyBar_->currentCase();
  const study::StationRef *st = studyBar_->currentStation();
  return svc().recipeState(c ? c->id : QString(), st ? st->code : QString());
}

void FeaturesWidget::updateStudyActions() {
  // The recipe the strips speak of, and what is still to run of it.
  const api::FeaturesRecipeState rs = recipeState();
  const bool r = !rs.recipeId.isEmpty();
  const bool study = studyBar_->active();
  QString caption;
  if (r)
    caption = tr("Current step · recipe \"%1\" revision %2")
                  .arg(rs.recipeName)
                  .arg(rs.revision);
  prepStrip_->setCaption(caption);
  chaosStrip_->setCaption(caption);
  prepStrip_->setHint(
      r ? tr("The settings are part of the recipe: changing them and saving "
             "the recipe again makes the runs made with it stale.")
        : QString());
  const int toRun = rs.toRun;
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
  Job *job = runningJob();
  for (Pill *p : {prepPill_, chaosPill_}) {
    p->setVisible(job != nullptr);
    if (job)
      p->set(Pill::Kind::Running, tr("running: %1").arg(job->name()));
  }
  QWidget *shown = isVisible() ? static_cast<QWidget *>(this)
                   : chaosPage_ && chaosPage_->isVisible() ? chaosPage_.data()
                                                           : nullptr;
  ContextBar *bar = shown ? ContextBar::forWidget(shown) : nullptr;
  if (!bar)
    return;
  const study::Case *c = studyBar_->currentCase();
  const study::StationRef *st = studyBar_->currentStation();
  if (!studyBar_->active() || !c) {
    bar->setStatus(QString());
    return;
  }
  const api::FeaturesRecipeState rs = recipeState();
  if (rs.recipeId.isEmpty()) {
    bar->setStatus(tr("no features recipe yet"), Pill::Kind::Missing);
    return;
  }
  if (!st) {
    bar->setStatus(tr("no station ticked"), Pill::Kind::Missing);
    return;
  }
  if (rs.running) {
    bar->setStatus(tr("features running"), Pill::Kind::Running);
    return;
  }
  const QString &cell = rs.cell;
  if (cell == QLatin1String("done"))
    bar->setStatus(tr("features done"), Pill::Kind::Ok);
  else if (cell == QLatin1String("stale"))
    bar->setStatus(tr("features stale"), Pill::Kind::Stale);
  else if (cell == QLatin1String("failed"))
    bar->setStatus(tr("features failed"), Pill::Kind::Failed);
  else if (cell == QLatin1String("blocked"))
    bar->setStatus(tr("features cannot run yet"), Pill::Kind::Missing);
  else if (cell == QLatin1String("missing"))
    bar->setStatus(tr("features not run yet"), Pill::Kind::Missing);
  else
    bar->setStatus(QString());
}

void FeaturesWidget::updateColumns() {
  const api::FeaturesColumns cols =
      api::FeaturesService::columns(svc().config().chaosOnly);
  const auto group = [](const QString &caption, const QStringList &names) {
    return names.isEmpty()
               ? QString()
               : QStringLiteral("<p><b>%1</b><br>%2</p>")
                     .arg(caption.toHtmlEscaped(),
                          names.join(QStringLiteral(" · ")).toHtmlEscaped());
  };
  columns_->setText(
      group(ui::caps(tr("Chaos, for E, N and Z")), cols.chaos) +
      group(ui::caps(tr("Statistics and spectrum, for E, N and Z")),
            cols.stats) +
      group(ui::caps(tr("Between the components")), cols.cross) +
      QStringLiteral("<p>%1</p>")
          .arg(tr("Each column also has a _DEV twin (its first "
                  "differences), and *_INTERP_FRAC says how much of a "
                  "window was filled in over gaps. A run writes "
                  "_features.csv and .npy, _run_metadata.json and "
                  "_calibration.json.")
                   .toHtmlEscaped()));
}

void FeaturesWidget::say(const QString &line) {
  status_->appendPlainText(line);
  tabs_->setCurrentWidget(status_);
}

void FeaturesWidget::start(Mode mode) {
  if (runningJob())
    return;
  // What is typed and not yet left is what is meant.
  svc().setBandFilter(bandFilter_->text());
  if (calibrationFile_->text() != svc().calibrationFile())
    svc().setCalibrationFile(calibrationFile_->text());
  // With the study's inputs the folders are put away: running here means
  // choosing them, without the study; the study runs on the Runs page.
  const QString withoutStudy =
      studyBar_->active()
          ? QLatin1Char(' ') +
                tr("The folders are set with the study's inputs unticked; "
                   "with them, \"Run for this case\" runs the study's "
                   "recipe on the Runs page.")
          : QString();
  api::Error e;
  QStringList warnings;
  if (mode == Mode::DryRun) {
    const QStringList lines = svc().dryRun(&e);
    for (const QString &line : lines)
      say(line);
  } else {
    svc().run(mode == Mode::PreprocessOnly, &warnings, &e);
    for (const QString &w : warnings)
      say(tr("Warning: %1").arg(w));
  }
  if (e.code.isEmpty())
    return;
  // Why it did not start.
  if (e.code == QLatin1String("features.noDataDir") ||
      e.code == QLatin1String("features.noOutDir"))
    QMessageBox::warning(this, tr("Features"), e.message + withoutStudy);
  else if (e.code == QLatin1String("features.invalid"))
    QMessageBox::warning(this, tr("Invalid configuration"), e.message);
  else
    QMessageBox::warning(this, tr("Features"), e.message);
}

void FeaturesWidget::stop() { svc().stop(); }

Job *FeaturesWidget::runningJob() const {
  const quint64 id = svc().runningJob();
  return id ? ctx_.api->jobs().find(id) : nullptr;
}

void FeaturesWidget::updateControls() {
  const bool idle = runningJob() == nullptr;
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
