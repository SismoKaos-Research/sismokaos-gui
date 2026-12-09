#include "modules/classification/classificationsteps.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStyle>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>
#include <cmath>

#include "core/card.h"
#include "core/stattile.h"
#include "core/stepstrip.h"
#include "core/theme.h"
#include "core/ui.h"
#include "modules/classification/experimentspane.h"
#include "modules/study/comparepage.h"
#include "sfc/experiments.h"
#include "sfc/run.h"
#include "study/activecase.h"
#include "study/runs.h"
#include "study/store.h"
#include "studyui/contextbar.h"
#include "studyui/studyinputs.h"

namespace skg {

namespace {

// A column of cards that scrolls when the window is short.
QScrollArea *scrolling(QWidget *content, QWidget *parent) {
  auto *scroll = new QScrollArea(parent);
  scroll->setWidget(content);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  return scroll;
}

QWidget *column(QWidget *parent, QVBoxLayout **layout) {
  auto *w = new QWidget(parent);
  auto *l = new QVBoxLayout(w);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(12);
  *layout = l;
  return w;
}

// Two columns side by side, the splitter kept where the user left it.
QSplitter *sideBySide(QWidget *left, QWidget *right, int leftStretch,
                      int rightStretch, QSettings *settings,
                      const QString &key, QWidget *parent) {
  auto *split = new QSplitter(Qt::Horizontal, parent);
  split->setChildrenCollapsible(false);
  split->addWidget(left);
  split->addWidget(right);
  split->setStretchFactor(0, leftStretch);
  split->setStretchFactor(1, rightStretch);
  ui::persistSplitter(split, settings, key);
  return split;
}

// A form for a card's body, with the labels kept for retranslate().
QFormLayout *formOn(QVBoxLayout *body) {
  auto *form = new QFormLayout;
  form->setHorizontalSpacing(14);
  form->setVerticalSpacing(10);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  body->addLayout(form);
  return form;
}

QWidget *inRow(QWidget *parent, std::initializer_list<QWidget *> widgets) {
  auto *w = new QWidget(parent);
  auto *l = new QHBoxLayout(w);
  l->setContentsMargins(0, 0, 0, 0);
  for (QWidget *x : widgets)
    l->addWidget(x);
  l->addStretch(1);
  return w;
}

// The days of one class in training, validation and test, as sfc's split
// draws them (sfc/split.cpp): validation and training each at least one.
struct DaySplit {
  int train = 0, val = 0, test = 0;
};
DaySplit splitDays(int n, double train, double val) {
  DaySplit d;
  if (n <= 0)
    return d;
  d.val = std::max(1, int(std::lround(n * val)));
  d.train = std::max(1, int(std::lround(n * train)));
  d.test = std::max(0, n - d.train - d.val);
  return d;
}

} // namespace

// -------------------------------------------------------------- the base

MlStep::MlStep(ClassificationController *c, QWidget *parent)
    : QWidget(parent), c_(c) {
  strip_ = new StepStrip(this);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(12);
  layout->addWidget(strip_);
  body_ = new QVBoxLayout;
  body_->setContentsMargins(0, 0, 0, 0);
  body_->setSpacing(12);
  layout->addLayout(body_, 1);
  connect(c_, &ClassificationController::cellsChanged, this,
          &MlStep::updateCells);
}

QPushButton *MlStep::addStudyRun(bool oneCell) {
  QPushButton *b =
      strip_->addButton(QString(), oneCell ? ui::Look::Outline
                                           : ui::Look::Primary);
  b->setObjectName(oneCell ? QStringLiteral("runCell")
                           : QStringLiteral("runRecipe"));
  b->hide();
  connect(b, &QPushButton::clicked, this,
          [this, oneCell] { c_->runRecipe(oneCell); });
  runs_ << RunButton{b, oneCell};
  return b;
}

QPushButton *MlStep::addNext(const QString &stepId) {
  next_ = strip_->addButton(QString(), ui::Look::Dark);
  next_->setObjectName(QStringLiteral("nextStep"));
  nextId_ = stepId;
  next_->setVisible(c_->ctx().nav != nullptr);
  connect(next_, &QPushButton::clicked, this, [this] {
    if (c_->ctx().nav)
      c_->ctx().nav->show(nextId_);
  });
  return next_;
}

void MlStep::retranslateCommon() {
  if (next_) {
    const QString to = nextId_ == QLatin1String("classification.models")
                           ? tr("Next: models →")
                       : nextId_ == QLatin1String("classification.tuning")
                           ? tr("Next: tuning →")
                           : tr("Next: results →");
    next_->setText(to);
  }
  for (const RunButton &r : std::as_const(runs_))
    r.button->setToolTip(ui::helpText(
        r.oneCell
            ? tr("Runs the classification recipe on the active case's "
                 "station, through the Runs page; you stay here, and the "
                 "strip at the bottom shows the run.")
            : tr("Runs the classification recipe on every case and station "
                 "where it is missing, stale or failed, through the Runs "
                 "page (as its \"Run missing and stale\" does); you stay "
                 "here, and the strip at the bottom shows the runs.")));
  updateCells();
}

void MlStep::updateCells() {
  if (!isVisible())
    return;
  Pill::Kind kind = Pill::Kind::Missing;
  const QString status = c_->cellStatus(&kind);
  if (ContextBar *bar = ContextBar::forWidget(this))
    bar->setStatus(status, kind);
  // The study's buttons while its inputs are used; behind the "without a
  // study" switch the hand-made project is run instead.
  const bool study = c_->usingStudy() &&
                     !c_->recipeId().isEmpty() && c_->ctx().nav;
  const int todo = study ? c_->cellsToRun() : 0;
  for (const RunButton &r : std::as_const(runs_)) {
    r.button->setVisible(study);
    if (r.oneCell) {
      r.button->setText(tr("Run this cell"));
      r.button->setEnabled(kind == Pill::Kind::Missing ||
                           kind == Pill::Kind::Stale ||
                           kind == Pill::Kind::Failed);
    } else {
      r.button->setText(tr("Run missing and stale (%1)").arg(todo));
      r.button->setEnabled(todo > 0);
    }
  }
}

void MlStep::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  c_->shown();
  updateCells();
}

void MlStep::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    retranslateCommon();
  }
  QWidget::changeEvent(e);
}

// ------------------------------------------------------------ model card

ModelCard::ModelCard(const QString &model, QWidget *parent)
    : QFrame(parent), model_(model) {
  setObjectName(QStringLiteral("modelCard"));
  setCursor(Qt::PointingHandCursor);
  box_ = new QCheckBox(this);
  box_->setObjectName(QStringLiteral("modelName"));
  box_->setProperty("model", model);
  id_ = new QLabel(model, this);
  id_->setObjectName(QStringLiteral("modelId"));
  id_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  text_ = new QLabel(this);
  text_->setObjectName(QStringLiteral("modelText"));
  text_->setWordWrap(true);
  auto *l = new QVBoxLayout(this);
  l->setContentsMargins(14, 12, 14, 12);
  l->setSpacing(4);
  l->addWidget(box_);
  l->addWidget(id_);
  l->addWidget(text_);
  connect(box_, &QCheckBox::toggled, this, [this](bool on) {
    restyle();
    emit toggled(on);
  });
  restyle();
}

bool ModelCard::isOn() const { return box_->isChecked(); }

void ModelCard::setOn(bool on) {
  const QSignalBlocker block(box_);
  box_->setChecked(on);
  restyle();
}

void ModelCard::setTexts(const QString &name, const QString &description) {
  box_->setText(name);
  text_->setText(description);
}

void ModelCard::mousePressEvent(QMouseEvent *e) {
  if (e->button() == Qt::LeftButton)
    box_->toggle();
  QFrame::mousePressEvent(e);
}

void ModelCard::restyle() {
  setProperty("on", box_->isChecked());
  style()->unpolish(this);
  style()->polish(this);
}

// ------------------------------------------------------------- split bar

SplitBar::SplitBar(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("splitBar"));
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  if (Theme *t = Theme::current())
    connect(t, &Theme::changed, this, qOverload<>(&QWidget::update));
}

void SplitBar::setDays(int train, int validation, int test) {
  train_ = std::max(0, train);
  val_ = std::max(0, validation);
  test_ = std::max(0, test);
  update();
}

void SplitBar::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  Theme *theme = Theme::current();
  const auto col = [theme](const char *t) {
    return theme ? theme->color(QLatin1String(t)) : QColor(Qt::gray);
  };
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  QPainterPath clip;
  clip.addRoundedRect(r, 8, 8);
  p.setClipPath(clip);
  const int total = train_ + val_ + test_;
  if (total <= 0) {
    p.fillRect(r, col("neutralBg"));
    return;
  }
  // Each set in a state's colours, with its name and its days in it.
  const struct {
    int days;
    const char *bg, *fg;
    QString text;
  } parts[] = {{train_, "okBg", "okText", tr("Train · %n day(s)", nullptr, train_)},
               {val_, "infoBg", "infoText", tr("Val. · %1").arg(val_)},
               {test_, "warnBg", "warnText", tr("Test · %1").arg(test_)}};
  double x = r.left();
  QFont f = font();
  f.setWeight(QFont::DemiBold);
  p.setFont(f);
  for (const auto &part : parts) {
    if (part.days <= 0)
      continue;
    const double w = r.width() * part.days / total;
    const QRectF seg(x, r.top(), w, r.height());
    p.fillRect(seg, col(part.bg));
    p.setPen(col(part.fg));
    p.drawText(seg.adjusted(6, 0, -6, 0), Qt::AlignCenter,
               p.fontMetrics().elidedText(part.text, Qt::ElideRight,
                                          int(seg.width() - 12)));
    x += w;
  }
  p.setClipping(false);
  p.setPen(col("border"));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(r, 8, 8);
}

// ---------------------------------------------------------------- dataset

DatasetStep::DatasetStep(ClassificationController *c, QWidget *parent)
    : MlStep(c, parent) {
  const AppContext &ctx = c_->ctx();
  addStudyRun(false);
  addNext(QStringLiteral("classification.models"));
  const auto label = [this](QFormLayout *form, const char *text,
                            QWidget *field) {
    auto *l = new QLabel(this);
    form->addRow(l, field);
    rows_.append({l, text});
  };

  // --- The source: the study's feature tables, or a project by hand.
  sourceCard_ = new Card(this);
  sourceCard_->setObjectName(QStringLiteral("sourceCard"));
  sourceCard_->setIcon(QStringLiteral("features"));
  studyBar_ = new StudyInputsBar(ctx.study, ctx.settings,
                                 QStringLiteral("classification/useStudy"),
                                 StudyInputsBar::Needs::CaseAndStation,
                                 study::kToolClassification, this);
  // The context bar over the page has the case and the station.
  studyBar_->setPickersVisible(ctx.active == nullptr);
  c_->setStudyBar(studyBar_);
  // The switch over the whole step, under the strip (its text names the
  // study, which can be long).
  body_->addWidget(studyBar_);

  studyBox_ = new QWidget(sourceCard_);
  {
    auto *l = new QVBoxLayout(studyBox_);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(8);
    studySource_ = new QLabel(studyBox_);
    studySource_->setWordWrap(true);
    studySource_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->addWidget(studySource_);
    auto *form = new QFormLayout;
    band_ = new QComboBox(studyBox_);
    band_->setObjectName(QStringLiteral("band"));
    auto *bandLabel = new QLabel(studyBox_);
    form->addRow(bandLabel, band_);
    rows_.append({bandLabel, QT_TR_NOOP("Band")});
    l->addLayout(form);
  }
  sourceCard_->body()->addWidget(studyBox_);

  handBox_ = new QWidget(sourceCard_);
  {
    auto *form = new QFormLayout(handBox_);
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    project_ = new QLineEdit(handBox_);
    project_->setObjectName(QStringLiteral("projectFolder"));
    projectBrowse_ = new QPushButton(QStringLiteral("…"), handBox_);
    ui::setCompact(projectBrowse_);
    source_ = new QLineEdit(handBox_);
    source_->setObjectName(QStringLiteral("labelledWindows"));
    sourceBrowse_ = new QPushButton(QStringLiteral("…"), handBox_);
    ui::setCompact(sourceBrowse_);
    const auto line = [this](QWidget *a, QWidget *b) {
      auto *w = new QWidget(handBox_);
      auto *l = new QHBoxLayout(w);
      l->setContentsMargins(0, 0, 0, 0);
      l->addWidget(a, 1);
      l->addWidget(b);
      return w;
    };
    station_ = new QLineEdit(handBox_);
    eventName_ = new QLineEdit(handBox_);
    eqTime_ = new QDateTimeEdit(handBox_);
    eqTime_->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm"));
    eqTime_->setTimeZone(QTimeZone::utc());
    eqTime_->setCalendarPopup(true);
    label(form, QT_TR_NOOP("Project folder"), line(project_, projectBrowse_));
    label(form, QT_TR_NOOP("Labelled windows"), line(source_, sourceBrowse_));
    label(form, QT_TR_NOOP("Station"), station_);
    label(form, QT_TR_NOOP("Event name"), eventName_);
    label(form, QT_TR_NOOP("Event time (UTC)"), eqTime_);
  }
  sourceCard_->body()->addWidget(handBox_);
  dataInfo_ = new QLabel(sourceCard_);
  dataInfo_->setObjectName(QStringLiteral("dataInfo"));
  dataInfo_->setWordWrap(true);
  message_ = new QLabel(sourceCard_);
  message_->setObjectName(QStringLiteral("fieldLabel"));
  message_->setWordWrap(true);
  sourceCard_->body()->addWidget(dataInfo_);
  sourceCard_->body()->addWidget(message_);

  // --- The classes.
  classCard_ = new Card(this);
  classCard_->setObjectName(QStringLiteral("classCard"));
  classTable_ = new QTableWidget(0, 5, classCard_);
  classTable_->setObjectName(QStringLiteral("classTable"));
  classTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  classTable_->verticalHeader()->hide();
  classTable_->setMinimumHeight(150);
  classTable_->setMaximumHeight(190);
  addRow_ = new QPushButton(classCard_);
  removeRow_ = new QPushButton(classCard_);
  labelMerge_ = new QLineEdit(classCard_);
  classMonths_ = new QLineEdit(classCard_);
  classCard_->body()->setSpacing(10);
  classCard_->body()->addWidget(classTable_);
  classCard_->body()->addWidget(inRow(classCard_, {addRow_, removeRow_}));
  {
    QFormLayout *form = formOn(classCard_->body());
    label(form, QT_TR_NOOP("Merge labels into classes"), labelMerge_);
    label(form, QT_TR_NOOP("Months per class"), classMonths_);
  }
  featureCard_ = new Card(this);
  featureCard_->setObjectName(QStringLiteral("featureCard"));
  features_ = new QListWidget(featureCard_);
  features_->setObjectName(QStringLiteral("featureColumns"));
  features_->setMinimumHeight(120);
  features_->setMaximumHeight(200);
  featureCard_->body()->addWidget(features_);

  // --- What the data is, and the split by day.
  summaryCard_ = new Card(this);
  summaryCard_->setObjectName(QStringLiteral("summaryCard"));
  windows_ = new StatTile(QStringLiteral("waveform"), Pill::Kind::Running,
                          summaryCard_);
  featureCount_ = new StatTile(QStringLiteral("features"), Pill::Kind::Running,
                               summaryCard_);
  days_ = new StatTile(QStringLiteral("done"), Pill::Kind::Ok, summaryCard_);
  stations_ = new StatTile(QStringLiteral("station"), Pill::Kind::Stale,
                           summaryCard_);
  windows_->setObjectName(QStringLiteral("tileWindows"));
  featureCount_->setObjectName(QStringLiteral("tileFeatures"));
  days_->setObjectName(QStringLiteral("tileDays"));
  stations_->setObjectName(QStringLiteral("tileStations"));
  auto *tiles = new QGridLayout;
  tiles->setSpacing(10);
  tiles->addWidget(windows_, 0, 0);
  tiles->addWidget(featureCount_, 0, 1);
  tiles->addWidget(days_, 1, 0);
  tiles->addWidget(stations_, 1, 1);
  summaryCard_->body()->addLayout(tiles);
  balance_ = new QLabel(summaryCard_);
  balance_->setObjectName(QStringLiteral("classBalance"));
  balance_->setWordWrap(true);
  summaryCard_->body()->addWidget(balance_);

  splitCard_ = new Card(this);
  splitCard_->setObjectName(QStringLiteral("splitCard"));
  trainSize_ = new QDoubleSpinBox(splitCard_);
  trainSize_->setObjectName(QStringLiteral("trainShare"));
  trainSize_->setRange(0.05, 0.9);
  trainSize_->setSingleStep(0.05);
  valSize_ = new QDoubleSpinBox(splitCard_);
  valSize_->setObjectName(QStringLiteral("valShare"));
  valSize_->setRange(0.05, 0.9);
  valSize_->setSingleStep(0.05);
  testShare_ = new QLabel(splitCard_);
  testShare_->setObjectName(QStringLiteral("testShare"));
  splitBar_ = new SplitBar(splitCard_);
  splitText_ = new QLabel(splitCard_);
  splitText_->setObjectName(QStringLiteral("splitText"));
  splitText_->setWordWrap(true);
  splitNote_ = new QLabel(splitCard_);
  splitNote_->setObjectName(QStringLiteral("fieldLabel"));
  splitNote_->setWordWrap(true);
  {
    QFormLayout *form = formOn(splitCard_->body());
    label(form, QT_TR_NOOP("Train share of days"), trainSize_);
    label(form, QT_TR_NOOP("Validation share of days"), valSize_);
    label(form, QT_TR_NOOP("Test (the rest)"), testShare_);
  }
  splitCard_->body()->addWidget(splitBar_);
  splitCard_->body()->addWidget(splitText_);
  splitCard_->body()->addWidget(splitNote_);

  for (Card *card :
       {sourceCard_, classCard_, featureCard_, summaryCard_, splitCard_})
    card->setBodyMargins(14);
  QVBoxLayout *ll = nullptr, *rl = nullptr;
  QWidget *left = column(this, &ll);
  ll->addWidget(sourceCard_);
  ll->addWidget(classCard_);
  ll->addWidget(featureCard_);
  ll->addStretch(1);
  QWidget *right = column(this, &rl);
  rl->addWidget(summaryCard_);
  rl->addWidget(splitCard_);
  rl->addStretch(1);
  body_->addWidget(sideBySide(scrolling(left, this), scrolling(right, this), 3,
                              2, ctx.settings,
                              QStringLiteral("classification/datasetSplit"),
                              this),
                   1);

  // The fields are one part of the shared settings.
  c_->addPart(
      this, [this](const sfc::Settings &s) { fillFields(s); },
      [this](sfc::Settings &s, QString *e) { return readFields(s, e); });
  const auto edited = [this] {
    if (!filling_)
      c_->edited();
  };
  for (QLineEdit *w : {labelMerge_, classMonths_, station_, eventName_})
    connect(w, &QLineEdit::editingFinished, this, edited);
  connect(eqTime_, &QDateTimeEdit::editingFinished, this, edited);
  connect(classTable_, &QTableWidget::itemChanged, this, edited);
  connect(features_, &QListWidget::itemChanged, this, edited);
  // The shares are read with the other fields (a run, a save); the split
  // is drawn again at once.
  for (QDoubleSpinBox *w : {trainSize_, valSize_})
    connect(w, &QDoubleSpinBox::valueChanged, this, &DatasetStep::showSplit);
  connect(addRow_, &QPushButton::clicked, this, [this, edited] {
    const int r = classTable_->rowCount();
    {
      const QSignalBlocker block(classTable_);
      classTable_->insertRow(r);
      for (int col = 0; col < 5; ++col)
        classTable_->setItem(r, col,
                             new QTableWidgetItem(col == 0 ? QString::number(r)
                                                           : QString()));
    }
    edited();
  });
  connect(removeRow_, &QPushButton::clicked, this, [this, edited] {
    if (classTable_->currentRow() >= 0)
      classTable_->removeRow(classTable_->currentRow());
    edited();
  });
  connect(projectBrowse_, &QPushButton::clicked, this, [this] {
    const QString start =
        project_->text().isEmpty() ? QDir::homePath() : project_->text();
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("Project folder (project.toml lives here)"), start);
    if (!dir.isEmpty())
      c_->setProject(dir);
  });
  connect(project_, &QLineEdit::editingFinished, this, [this] {
    if (project_->text().trimmed() != c_->state()->projectDir)
      c_->setProject(project_->text());
  });
  connect(sourceBrowse_, &QPushButton::clicked, this, [this] {
    const QString start =
        source_->text().isEmpty()
            ? (c_->state()->projectDir.isEmpty() ? QDir::homePath()
                                                 : c_->state()->projectDir)
            : QFileInfo(source_->text()).absolutePath();
    const QString p = QFileDialog::getOpenFileName(
        this, tr("Labelled windows or a feature table"), start,
        tr("sfc feature tables (*_features_labeled.csv);;fx feature tables "
           "(*.npy *.csv);;All files (*)"));
    if (!p.isEmpty())
      c_->setSource(p);
  });
  connect(source_, &QLineEdit::editingFinished, this, [this] {
    if (source_->text().trimmed() != c_->sourceText())
      c_->setSource(source_->text());
  });
  connect(band_, &QComboBox::activated, this,
          [this] { c_->setBand(band_->currentData().toString()); });
  connect(c_, &ClassificationController::projectChanged, this,
          &DatasetStep::showProject);
  connect(c_, &ClassificationController::datasetChanged, this, [this] {
    showSummary();
    showSplit();
    fillFeatures();
  });
  connect(c_, &ClassificationController::messageChanged, this, [this] {
    message_->setText(c_->message());
    message_->setProperty("warn", c_->messageWarns());
    message_->style()->unpolish(message_);
    message_->style()->polish(message_);
  });
  connect(c_, &ClassificationController::cellsChanged, this, [this] {
    if (isVisible())
      showStudy();
  });
  connect(studyBar_, &StudyInputsBar::inputsChanged, this,
          &DatasetStep::showStudy);
  retranslate();
  retranslateCommon();
  showProject();
  showStudy();
  showSummary();
  showSplit();
}

void DatasetStep::fillFields(const sfc::Settings &s) {
  filling_ = true;
  station_->setText(s.station);
  eventName_->setText(s.earthquakeName);
  eqTime_->setDateTime(
      QDateTime(s.eqDate, QTime(s.eqCutoffHour, 0), QTimeZone::utc()));
  {
    const QSignalBlocker block(classTable_);
    classTable_->setRowCount(0);
    for (const sfc::ClassRow &r : s.classTable) {
      const int row = classTable_->rowCount();
      classTable_->insertRow(row);
      classTable_->setItem(row, 0,
                           new QTableWidgetItem(QString::number(r.label)));
      classTable_->setItem(row, 1,
                           new QTableWidgetItem(QString::number(r.firstDay)));
      classTable_->setItem(row, 2,
                           new QTableWidgetItem(QString::number(r.lastDay)));
      classTable_->setItem(
          row, 3,
          new QTableWidgetItem(r.step ? QString::number(*r.step)
                                      : QStringLiteral("none")));
      classTable_->setItem(row, 4,
                           new QTableWidgetItem(QString::number(r.count)));
    }
  }
  QStringList merge;
  if (s.labelMerge)
    for (const sfc::ClassRow &r : s.classTable)
      merge << QString::number(s.labelMerge->value(r.label));
  labelMerge_->setText(merge.join(','));
  QStringList months;
  for (auto it = s.classMonths.begin(); it != s.classMonths.end(); ++it) {
    QStringList m;
    for (int mo : it.value())
      m << QString::number(mo);
    months << QStringLiteral("%1: %2").arg(it.key()).arg(m.join(' '));
  }
  classMonths_->setText(months.join("; "));
  fillFeatures();
  {
    const QSignalBlocker a(trainSize_), b(valSize_);
    trainSize_->setValue(s.trainSize);
    valSize_->setValue(s.valSize);
  }
  filling_ = false;
  showSplit();
}

void DatasetStep::fillFeatures() {
  // The source's numeric columns, the settings' ones ticked.
  const ClassificationState &st = *c_->state();
  const sfc::Settings &s = st.settings;
  QStringList candidates = st.tableColumns;
  if (st.dataset)
    for (const QString &col :
         st.dataset->featureNames + st.dataset->extraColumns)
      if (!candidates.contains(col))
        candidates << col;
  for (const QString &f : s.featureColumns)
    if (!candidates.contains(f))
      candidates << f;
  QStringList now;
  for (int i = 0; i < features_->count(); ++i)
    now << features_->item(i)->text();
  QStringList ticked;
  for (int i = 0; i < features_->count(); ++i)
    if (features_->item(i)->checkState() == Qt::Checked)
      ticked << features_->item(i)->text();
  if (now == candidates && ticked == s.featureColumns)
    return;
  const QSignalBlocker block(features_);
  features_->clear();
  for (const QString &col : candidates) {
    auto *item = new QListWidgetItem(col, features_);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(s.featureColumns.contains(col) ? Qt::Checked
                                                       : Qt::Unchecked);
  }
  featureCard_->setHint(tr("%1 of %2 ticked")
                            .arg(s.featureColumns.size())
                            .arg(candidates.size()));
}

bool DatasetStep::readFields(sfc::Settings &s, QString *error) {
  s.station = station_->text().trimmed().toUpper();
  s.earthquakeName = eventName_->text().trimmed();
  const QDateTime t = eqTime_->dateTime().toUTC();
  s.eqDate = t.date();
  s.eqCutoffHour = t.time().hour();
  s.classTable.clear();
  for (int r = 0; r < classTable_->rowCount(); ++r) {
    auto cell = [&](int col) {
      return classTable_->item(r, col)
                 ? classTable_->item(r, col)->text().trimmed()
                 : QString();
    };
    bool ok1, ok2, ok3, ok5;
    sfc::ClassRow row{cell(0).toInt(&ok1), cell(1).toInt(&ok2),
                      cell(2).toInt(&ok3), std::nullopt, cell(4).toInt(&ok5)};
    if (!(ok1 && ok2 && ok3 && ok5)) {
      if (error)
        *error = tr("class table row %1: label, first day, last day and days "
                    "must be numbers")
                     .arg(r + 1);
      return false;
    }
    if (cell(3) != QLatin1String("none") && !cell(3).isEmpty())
      row.step = cell(3).toInt();
    s.classTable << row;
  }
  const QString merge = labelMerge_->text().trimmed();
  if (merge.isEmpty())
    s.labelMerge.reset();
  else {
    const QStringList parts = merge.split(',', Qt::SkipEmptyParts);
    if (parts.size() != s.classTable.size()) {
      if (error)
        *error =
            tr("merge: one class per label of the class table (%1 numbers)")
                .arg(s.classTable.size());
      return false;
    }
    QMap<int, int> m;
    for (int i = 0; i < parts.size(); ++i)
      m.insert(s.classTable[i].label, parts[i].trimmed().toInt());
    s.labelMerge = m;
  }
  s.classMonths.clear();
  for (const QString &part :
       classMonths_->text().split(';', Qt::SkipEmptyParts)) {
    const QStringList kv = part.split(':');
    if (kv.size() != 2)
      continue;
    QList<int> months;
    for (const QString &m :
         kv[1].split(QRegularExpression("[ ,]+"), Qt::SkipEmptyParts))
      months << m.toInt();
    s.classMonths.insert(kv[0].trimmed().toInt(), months);
  }
  QStringList features;
  for (int i = 0; i < features_->count(); ++i)
    if (features_->item(i)->checkState() == Qt::Checked)
      features << features_->item(i)->text();
  if (features.isEmpty()) {
    if (error)
      *error = tr("choose at least one feature column");
    return false;
  }
  s.featureColumns = features;
  s.trainSize = trainSize_->value();
  s.valSize = valSize_->value();
  return true;
}

void DatasetStep::showProject() {
  if (!project_->hasFocus())
    project_->setText(c_->projectText());
  if (!source_->hasFocus())
    source_->setText(c_->sourceText());
}

void DatasetStep::fillBands() {
  // The bands the features run of the active station has tables for.
  QStringList bands;
  const study::Study *s = studyBar_->study();
  const study::Case *c = studyBar_->currentCase();
  const study::StationRef *st = studyBar_->currentStation();
  if (s && c && st)
    for (const study::Recipe &r : s->recipes) {
      if (r.tool != study::kToolFeatures)
        continue;
      const study::Cell cell = study::cellOf(*s, *c, st->code, r);
      if (!cell.record)
        continue;
      for (auto it = cell.record->outputs.cbegin();
           it != cell.record->outputs.cend(); ++it)
        if (it.key().startsWith(QLatin1String("features_")))
          bands << it.key().mid(9);
    }
  bands.removeDuplicates();
  bands.sort();
  if (!c_->band().isEmpty() && !bands.contains(c_->band()))
    bands.prepend(c_->band());
  const QSignalBlocker block(band_);
  band_->clear();
  band_->addItem(tr("every band"), QString());
  for (const QString &b : std::as_const(bands))
    band_->addItem(b, b);
  band_->setCurrentIndex(std::max(0, band_->findData(c_->band())));
}

void DatasetStep::showStudy() {
  const bool study = c_->usingStudy();
  handBox_->setVisible(!study);
  studyBox_->setVisible(study);
  if (!study) {
    stations_->hide();
    return;
  }
  fillBands();
  // Which features recipe the tables come from, and how many case-stations
  // have one.
  const study::Study *s = studyBar_->study();
  QString fid;
  if (const study::Recipe *r = s->findRecipe(c_->recipeId()))
    fid = r->settings.value(QStringLiteral("features_recipe")).toString();
  const study::Recipe *features = s->findRecipe(fid);
  if (!features)
    for (const study::Recipe &r : s->recipes)
      if (r.tool == study::kToolFeatures) {
        features = &r;
        break;
      }
  int rows = 0, done = 0;
  if (features)
    for (const study::Case &c : s->cases)
      for (const study::StationRef &st : c.stations) {
        ++rows;
        done += study::cellOf(*s, c, st.code, *features).state ==
                        study::CellState::Done
                    ? 1
                    : 0;
      }
  stations_->setVisible(true);
  stations_->setValue(QStringLiteral("%1 / %2").arg(done).arg(rows));
  stations_->setCaption(rows > done
                            ? tr("Case-stations · %n without features",
                                 nullptr, rows - done)
                            : tr("Case-stations with feature tables"));
  stations_->setTone(rows > done ? Pill::Kind::Stale : Pill::Kind::Ok);
  QString text =
      features
          ? tr("The feature tables of the features recipe \"%1\" (revision "
               "%2), one for each case and station; the active case's "
               "station is read here.")
                .arg(features->name)
                .arg(features->revision)
          : tr("The study has no features recipe yet: add one on Home's Runs "
               "tab, run it, and its tables are read here.");
  if (!c_->sourceText().isEmpty())
    text += QLatin1Char('\n') +
            tr("Table: %1").arg(QDir::toNativeSeparators(c_->sourceText()));
  studySource_->setText(text);
}

void DatasetStep::showSummary() {
  dataInfo_->setText(c_->dataInfo());
  const ClassificationState &st = *c_->state();
  if (!st.dataLog.isEmpty())
    dataInfo_->setToolTip(st.dataLog.join('\n'));
  const auto &d = st.dataset;
  windows_->setValue(d ? QLocale().toString(d->rows()) : QStringLiteral("–"));
  featureCount_->setValue(d ? QString::number(d->nFeatures())
                            : QStringLiteral("–"));
  windows_->setTone(d ? Pill::Kind::Ok : Pill::Kind::Running);
  // Days per class, as they are in the data (or as planned in the class
  // table while there is none).
  const sfc::Settings &s = st.settings;
  QMap<int, int> classOf;
  try {
    classOf = s.labelToClass();
  } catch (...) {
  }
  QMap<int, QSet<QDate>> daysOf;
  QMap<int, int> windowsOf;
  if (d)
    for (int r = 0; r < d->rows(); ++r) {
      const int k = classOf.value(d->label[size_t(r)], d->label[size_t(r)]);
      daysOf[k].insert(d->date[size_t(r)]);
      ++windowsOf[k];
    }
  QStringList perClass;
  int total = 0;
  if (d) {
    for (auto it = daysOf.cbegin(); it != daysOf.cend(); ++it) {
      perClass << QString::number(it.value().size());
      total += int(it.value().size());
    }
  } else {
    QMap<int, int> planned;
    for (const sfc::ClassRow &r : s.classTable)
      planned[classOf.value(r.label, r.label)] += r.count;
    for (int n : planned) {
      perClass << QString::number(n);
      total += n;
    }
  }
  days_->setValue(QString::number(total));
  days_->setCaption(
      d ? tr("Days · per class %1").arg(perClass.join(QStringLiteral(" / ")))
        : tr("Days planned · per class %1")
              .arg(perClass.join(QStringLiteral(" / "))));
  windows_->setCaption(
      d && total > 0
          ? tr("Windows · about %1 a day").arg(qRound(double(d->rows()) / total))
          : tr("Windows"));
  featureCount_->setCaption(tr("Features"));
  // Whether the classes are balanced, from the counts.
  if (!d || windowsOf.isEmpty()) {
    balance_->setText(tr("The class balance is known once the windows are "
                         "read."));
    return;
  }
  int least = INT_MAX, most = 0;
  QStringList counts;
  for (auto it = windowsOf.cbegin(); it != windowsOf.cend(); ++it) {
    least = std::min(least, it.value());
    most = std::max(most, it.value());
    counts << tr("class %1: %2").arg(it.key()).arg(it.value());
  }
  const bool weighted = s.classWeight.has_value();
  const QString weights = weighted
                              ? tr("Balanced class weights are on.")
                              : tr("Balanced class weights are off (Models).");
  if (most <= least * 1.2)
    balance_->setText(tr("The classes are about the same size (%1). %2")
                          .arg(counts.join(QStringLiteral(", ")), weights));
  else
    balance_->setText(tr("⚠ The classes differ in size: the largest has %1 "
                         "times the windows of the smallest (%2). %3")
                          .arg(QString::number(double(most) / least, 'f', 1),
                               counts.join(QStringLiteral(", ")), weights));
}

void DatasetStep::showSplit() {
  const double train = trainSize_->value(), val = valSize_->value();
  const double test = 1.0 - train - val;
  testShare_->setText(QString::number(std::max(0.0, test), 'f', 2));
  const ClassificationState &st = *c_->state();
  const sfc::Settings &s = st.settings;
  QMap<int, int> classOf;
  try {
    classOf = s.labelToClass();
  } catch (...) {
  }
  // The days of each class: in the data when it is read (sfc splits the
  // days each label has), else as the class table plans them.
  QMap<int, int> days;
  bool real = false;
  if (st.dataset) {
    QMap<int, QSet<QDate>> byLabel;
    for (int r = 0; r < st.dataset->rows(); ++r)
      byLabel[st.dataset->label[size_t(r)]].insert(
          st.dataset->date[size_t(r)]);
    for (auto it = byLabel.cbegin(); it != byLabel.cend(); ++it)
      days[it.key()] = int(it.value().size());
    real = true;
  } else {
    for (const sfc::ClassRow &r : s.classTable)
      days[r.label] = r.count;
  }
  DaySplit all;
  QMap<int, DaySplit> perClass;
  for (auto it = days.cbegin(); it != days.cend(); ++it) {
    const DaySplit one = splitDays(it.value(), train, val);
    DaySplit &k = perClass[classOf.value(it.key(), it.key())];
    k.train += one.train;
    k.val += one.val;
    k.test += one.test;
    all.train += one.train;
    all.val += one.val;
    all.test += one.test;
  }
  splitBar_->setDays(all.train, all.val, all.test);
  QStringList lines;
  for (auto it = perClass.cbegin(); it != perClass.cend(); ++it)
    lines << tr("class %1: %2 / %3 / %4")
                 .arg(it.key())
                 .arg(it->train)
                 .arg(it->val)
                 .arg(it->test);
  splitText_->setText(
      (real ? tr("Days in training / validation / test, from the windows "
                 "read: %1. Per station %2 / %3 / %4 days.")
            : tr("Days in training / validation / test, as the class table "
                 "plans them: %1. Per station %2 / %3 / %4 days."))
          .arg(lines.join(QStringLiteral("; ")))
          .arg(all.train)
          .arg(all.val)
          .arg(all.test));
  QString note =
      tr("A day's windows always stay in one set: days are never split, and "
         "windows are not shuffled across the sets. Which days go to which "
         "set is drawn within each label with the random seed (Tuning), the "
         "same shares from every label.");
  if (test <= 0.0)
    note = tr("⚠ Training and validation take every day: no test day is "
              "left. Lower one of the shares.") +
           QLatin1Char(' ') + note;
  splitNote_->setText(note);
}

void DatasetStep::retranslate() {
  for (const auto &r : rows_)
    r.first->setText(tr(r.second));
  strip_->setTitle(tr("Dataset and classes"));
  strip_->setHint(tr("Choose what the models learn from and the classes; "
                     "training, validation and test are split by day."));
  sourceCard_->setTitle(tr("Data source"));
  classCard_->setTitle(tr("Classes (days before the event)"));
  featureCard_->setTitle(tr("Feature columns"));
  summaryCard_->setTitle(tr("The dataset"));
  splitCard_->setTitle(tr("Split by day"));
  classTable_->setHorizontalHeaderLabels(
      {tr("Label"), tr("First day"), tr("Last day"), tr("Step"), tr("Days")});
  addRow_->setText(tr("Add label"));
  removeRow_->setText(tr("Remove label"));
  labelMerge_->setPlaceholderText(
      tr("class per label, e.g. 0,1,1,2; empty = no merging"));
  classMonths_->setPlaceholderText(
      tr("e.g. 1: 10 11 12 1 2 3; empty = all months"));
  project_->setPlaceholderText(
      tr("the folder with project.toml; results/ is written under it"));
  source_->setPlaceholderText(tr("<STATION>_N_features_labeled.csv from sfc, "
                                 "or an fx feature table (.npy/.csv)"));
  ui::setHelp({project_, projectBrowse_},
              tr("The folder that holds project.toml. Results are written "
                 "under results/<station>/<event>/ inside it. A new folder "
                 "starts from the defaults."));
  ui::setHelp({source_, sourceBrowse_},
              tr("The table of windows to classify: sfc's labelled CSV, or "
                 "a feature table from the Features page, which is then "
                 "labelled by the class table."));
  ui::setHelp(band_,
              tr("Which table of the features run is read: every band's "
                 "features together, or one band's. A recipe saved from "
                 "here keeps the choice."));
  ui::setHelp(station_, tr("The station code. It names the results folder "
                           "and the labelled table."));
  ui::setHelp(eventName_, tr("A short name for the earthquake. It names "
                             "the results folder."));
  ui::setHelp(eqTime_,
              tr("The earthquake's origin time in UTC. Days are counted "
                 "back from it, and on the event day only the hours before "
                 "it are used."));
  classTable_->setToolTip(ui::helpText(
      tr("How the days before the event become classes. Each row is one "
         "label: the range of days before the event (first to last), the "
         "step (1 = every day, 2 = every second day) and how many days "
         "are taken. A planned day without data is replaced by the "
         "nearest day that has some.")));
  addRow_->setToolTip(
      ui::helpText(tr("Adds a label row to the class table.")));
  removeRow_->setToolTip(
      ui::helpText(tr("Removes the selected label row.")));
  ui::setHelp(labelMerge_,
              tr("Joins labels into fewer classes: one class number per "
                 "label, in label order. 0,1,1,2 puts labels 1 and 2 into "
                 "one class. Empty keeps every label a class of its own."));
  ui::setHelp(classMonths_,
              tr("A seasonal control: restricts a class to windows "
                 "recorded in the listed calendar months, written as "
                 "class: months, e.g. 1: 10 11 12 1 2 3. Empty uses all "
                 "months."));
  features_->setToolTip(ui::helpText(
      tr("The columns of the table given to the models. Tick the ones to "
         "use; the list is the source's numeric columns.")));
  ui::setHelp(trainSize_,
              tr("Share of each label's days used to train the models "
                 "(0 to 1). Whole days go to one set, never single "
                 "windows."));
  ui::setHelp(valSize_,
              tr("Share of each label's days used to choose parameters and "
                 "compare models. What remains after training and "
                 "validation is the test set."));
  ui::setHelp(testShare_, tr("What is left for the test: the days no model "
                             "sees until the scores are made."));
  showSummary();
  showSplit();
  showStudy();
}

// ----------------------------------------------------------------- models

namespace {
struct ModelInfo {
  const char *id;
  int group; // 0 baseline, 1 trees, 2 network
};
const ModelInfo kModels[] = {
    {"logistic", 0},      {"svm_linear", 0},        {"svm_poly", 0},
    {"svm_rbf", 0},       {"random_forest", 1},     {"gradient_boosting", 1},
    {"xgboost", 1},       {"ann", 2}};
} // namespace

ModelsStep::ModelsStep(ClassificationController *c, QWidget *parent)
    : MlStep(c, parent) {
  addStudyRun(false);
  addNext(QStringLiteral("classification.tuning"));
  modelsCard_ = new Card(this);
  modelsCard_->setObjectName(QStringLiteral("modelsCard"));
  modelsCard_->setIcon(QStringLiteral("ml"));
  modelsCard_->body()->setSpacing(10);
  for (int g = 0; g < 3; ++g) {
    auto *title = new QLabel(modelsCard_);
    title->setObjectName(QStringLiteral("cardTitle"));
    auto *note = new QLabel(modelsCard_);
    note->setObjectName(QStringLiteral("fieldLabel"));
    note->setWordWrap(true);
    groupTitles_ << title;
    groupNotes_ << note;
    auto *head = new QHBoxLayout;
    head->addWidget(title);
    head->addWidget(note, 1);
    modelsCard_->body()->addLayout(head);
    auto *grid = new QGridLayout;
    grid->setSpacing(10);
    int i = 0;
    for (const ModelInfo &m : kModels) {
      if (m.group != g)
        continue;
      auto *card = new ModelCard(QLatin1String(m.id), modelsCard_);
      cards_ << card;
      grid->addWidget(card, i / 2, i % 2);
      ++i;
      connect(card, &ModelCard::toggled, this, [this, card](bool on) {
        if (filling_)
          return;
        if (card->model() == QLatin1String("ann"))
          c_->setStepOn(QStringLiteral("ann"), on);
        else
          c_->edited();
        count();
      });
    }
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    modelsCard_->body()->addLayout(grid);
  }
  baselineNote_ = new QLabel(modelsCard_);
  baselineNote_->setObjectName(QStringLiteral("fieldLabel"));
  baselineNote_->setWordWrap(true);
  modelsCard_->body()->addWidget(baselineNote_);

  prepCard_ = new Card(this);
  prepCard_->setObjectName(QStringLiteral("prepCard"));
  scaler_ = new QComboBox(prepCard_);
  scaler_->addItems({"robust", "standard", "minmax"});
  clip_ = new QCheckBox(prepCard_);
  clipValue_ = new QDoubleSpinBox(prepCard_);
  clipValue_->setRange(0.1, 1000);
  clipValue_->setValue(5);
  balanced_ = new QCheckBox(prepCard_);
  saveModels_ = new QCheckBox(prepCard_);
  QFormLayout *form = formOn(prepCard_->body());
  scalerLabel_ = new QLabel(prepCard_);
  form->addRow(scalerLabel_, scaler_);
  form->addRow(QString(), inRow(prepCard_, {clip_, clipValue_}));
  form->addRow(QString(), balanced_);
  form->addRow(QString(), saveModels_);

  QVBoxLayout *ll = nullptr, *rl = nullptr;
  QWidget *left = column(this, &ll);
  ll->addWidget(modelsCard_);
  ll->addStretch(1);
  QWidget *right = column(this, &rl);
  rl->addWidget(prepCard_);
  rl->addStretch(1);
  body_->addWidget(sideBySide(scrolling(left, this), scrolling(right, this), 3,
                              2, c_->ctx().settings,
                              QStringLiteral("classification/modelsSplit"),
                              this),
                   1);

  c_->addPart(
      this, [this](const sfc::Settings &s) { fillFields(s); },
      [this](sfc::Settings &s, QString *e) { return readFields(s, e); });
  for (QCheckBox *w : {clip_, balanced_, saveModels_})
    connect(w, &QCheckBox::toggled, this, [this] {
      if (!filling_)
        c_->edited();
    });
  connect(clip_, &QCheckBox::toggled, clipValue_, &QWidget::setEnabled);
  connect(c_, &ClassificationController::stepsChanged, this, [this] {
    const bool ann = c_->steps().contains(QStringLiteral("ann"));
    for (ModelCard *card : std::as_const(cards_))
      if (card->model() == QLatin1String("ann"))
        card->setOn(ann);
    count();
  });
  retranslate();
  retranslateCommon();
}

void ModelsStep::fillFields(const sfc::Settings &s) {
  filling_ = true;
  for (ModelCard *card : std::as_const(cards_)) {
    const QString m = card->model();
    card->setOn(m == QLatin1String("ann")
                    ? c_->steps().contains(QStringLiteral("ann"))
                    : s.modelsToRun.contains(m) || s.treeModelsToRun.contains(m));
  }
  scaler_->setCurrentText(s.scaler);
  clip_->setChecked(s.clipAfterScaling.has_value());
  clipValue_->setEnabled(s.clipAfterScaling.has_value());
  if (s.clipAfterScaling)
    clipValue_->setValue(*s.clipAfterScaling);
  balanced_->setChecked(s.classWeight.has_value());
  saveModels_->setChecked(s.saveModels);
  filling_ = false;
  count();
}

bool ModelsStep::readFields(sfc::Settings &s, QString *) {
  // In the order sfc lists them, whatever the order of the cards.
  QStringList baseline, trees;
  for (ModelCard *card : std::as_const(cards_)) {
    if (!card->isOn())
      continue;
    for (const ModelInfo &m : kModels)
      if (card->model() == QLatin1String(m.id)) {
        if (m.group == 0)
          baseline << card->model();
        else if (m.group == 1)
          trees << card->model();
      }
  }
  s.modelsToRun = baseline;
  s.treeModelsToRun = trees;
  s.scaler = scaler_->currentText();
  s.clipAfterScaling = clip_->isChecked()
                           ? std::optional<double>(clipValue_->value())
                           : std::nullopt;
  s.classWeight = balanced_->isChecked()
                      ? std::optional<QString>(QStringLiteral("balanced"))
                      : std::nullopt;
  s.saveModels = saveModels_->isChecked();
  return true;
}

void ModelsStep::count() {
  int n = 0;
  for (ModelCard *card : std::as_const(cards_))
    n += card->isOn() ? 1 : 0;
  strip_->setTitle(tr("Models · %n selected", nullptr, n));
  modelsCard_->setHint(tr("%1 of %2").arg(n).arg(cards_.size()));
}

void ModelsStep::retranslate() {
  strip_->setHint(tr("The baseline in the scores is the best of logistic "
                     "regression and the SVMs on the validation days."));
  modelsCard_->setTitle(tr("Models to train"));
  prepCard_->setTitle(tr("Scaling and weights"));
  groupTitles_[0]->setText(tr("Baseline models"));
  groupNotes_[0]->setText(tr("the scores' baseline is chosen from these"));
  groupTitles_[1]->setText(tr("Tree models"));
  groupNotes_[1]->setText(tr("XGBoost through its C library, built in"));
  groupTitles_[2]->setText(tr("Neural network"));
  groupNotes_[2]->setText(
      tr("the application's own small network; no GPU needed"));
  for (ModelCard *card : std::as_const(cards_)) {
    const QString m = card->model();
    if (m == QLatin1String("logistic"))
      card->setTexts(tr("Logistic regression"),
                     tr("Linear and fast: the first line to look at."));
    else if (m == QLatin1String("svm_linear"))
      card->setTexts(tr("Linear SVM"),
                     tr("A linear boundary with a wide margin."));
    else if (m == QLatin1String("svm_poly"))
      card->setTexts(tr("Polynomial SVM"), tr("A kernel of degree 3."));
    else if (m == QLatin1String("svm_rbf"))
      card->setTexts(tr("RBF SVM"), tr("Boundaries that bend; libsvm."));
    else if (m == QLatin1String("random_forest"))
      card->setTexts(tr("Random forest"),
                     tr("Many deep trees; robust to noise."));
    else if (m == QLatin1String("gradient_boosting"))
      card->setTexts(tr("Gradient boosting"), tr("Shallow trees in sequence."));
    else if (m == QLatin1String("xgboost"))
      card->setTexts(tr("XGBoost"), tr("Regularized gradient boosting."));
    else if (m == QLatin1String("ann"))
      card->setTexts(tr("Multilayer perceptron"),
                     tr("Hidden layers (16) or (32, 16); stops early. Its "
                        "step (ann) is ticked on Tuning too."));
  }
  baselineNote_->setText(
      tr("Baseline models are trained in the baseline step, tree models in "
         "the trees step, the network in the ann step."));
  const QString baseline =
      tr("Baseline models trained in the baseline step: logistic "
         "regression and support vector machines with a linear, "
         "polynomial or RBF kernel. Tick the ones to train.");
  const QString trees =
      tr("Tree models trained in the trees step: random forest, gradient "
         "boosting and XGBoost. Tick the ones to train.");
  for (ModelCard *card : std::as_const(cards_)) {
    const QString m = card->model();
    card->box()->setToolTip(ui::helpText(
        m == QLatin1String("ann")
            ? tr("The neural network, trained in the ann step. Ticking it "
                 "here ticks that step.")
        : m.startsWith(QLatin1String("svm")) || m == QLatin1String("logistic")
            ? baseline
            : trees));
    card->setToolTip(card->box()->toolTip());
  }
  scalerLabel_->setText(tr("Scaler"));
  clip_->setText(tr("limit scaled values to ±"));
  balanced_->setText(tr("balanced class weights"));
  saveModels_->setText(tr("save the trained models"));
  ui::setHelp(scaler_,
              tr("How feature values are brought to a common scale, fitted "
                 "on the training days only: robust (median and "
                 "quartiles, least affected by outliers), standard (mean "
                 "and standard deviation) or minmax (smallest to "
                 "largest)."));
  ui::setHelp({clip_, clipValue_},
              tr("After scaling, cuts every value off at plus and minus "
                 "this limit, so that a few extreme windows do not "
                 "dominate."));
  ui::setHelp(balanced_,
              tr("Weights each class inversely to its number of windows, "
                 "so that a class with few windows counts as much as a "
                 "large one."));
  ui::setHelp(saveModels_, tr("Also writes the trained models into the "
                              "run's folder. Unticked, only the scores, "
                              "reports and figures are kept."));
  count();
}

// ----------------------------------------------------------------- tuning

namespace {

// A grid in a line: "C ∈ {1, 10} · gamma ∈ {scale, 1}".
QString gridText(const sfc::Grid &g, const QVariantMap &fixed = {}) {
  const auto value = [](const QVariant &v) -> QString {
    if (v.metaType().id() == QMetaType::QVariantList) {
      QStringList parts;
      for (const QVariant &e : v.toList())
        parts << e.toString();
      return QStringLiteral("(") + parts.join(QStringLiteral(", ")) +
             QStringLiteral(")");
    }
    return v.toString();
  };
  QStringList parts;
  for (auto it = g.cbegin(); it != g.cend(); ++it) {
    QStringList values;
    for (const QVariant &v : it.value())
      values << value(v);
    parts << (values.size() == 1
                  ? QStringLiteral("%1 %2").arg(it.key(), values.first())
                  : QStringLiteral("%1 ∈ {%2}")
                        .arg(it.key(), values.join(QStringLiteral(", "))));
  }
  for (auto it = fixed.cbegin(); it != fixed.cend(); ++it)
    parts << it.value().toString();
  return parts.join(QStringLiteral(" · "));
}

} // namespace

TuningStep::TuningStep(ClassificationController *c, QWidget *parent)
    : MlStep(c, parent) {
  addStudyRun(false);
  addNext(QStringLiteral("classification.results"));
  const auto label = [this](QFormLayout *form, const char *text,
                            QWidget *field) {
    auto *l = new QLabel(this);
    form->addRow(l, field);
    rows_.append({l, text});
  };
  tuningCard_ = new Card(this);
  tuningCard_->setObjectName(QStringLiteral("tuningCard"));
  tuningCard_->setIcon(QStringLiteral("settings"));
  runName_ = new QLineEdit(tuningCard_);
  selectBy_ = new QComboBox(tuningCard_);
  selectBy_->addItems({"f1_macro", "accuracy"});
  cv_ = new QCheckBox(tuningCard_);
  cvFolds_ = new QSpinBox(tuningCard_);
  cvFolds_->setRange(2, 20);
  cvFolds_->setValue(5);
  seed_ = new QSpinBox(tuningCard_);
  seed_->setRange(0, 1000000);
  foldsNote_ = new QLabel(tuningCard_);
  foldsNote_->setObjectName(QStringLiteral("fieldLabel"));
  foldsNote_->setWordWrap(true);
  annEpochs_ = new QSpinBox(tuningCard_);
  annEpochs_->setRange(1, 10000);
  annPatience_ = new QSpinBox(tuningCard_);
  annPatience_->setRange(1, 1000);
  annBalance_ = new QCheckBox(tuningCard_);
  quick_ = new QCheckBox(tuningCard_);
  quick_->setObjectName(QStringLiteral("quick"));
  steps_ = new QListWidget(tuningCard_);
  steps_->setObjectName(QStringLiteral("runSteps"));
  steps_->setFlow(QListView::LeftToRight);
  steps_->setWrapping(true);
  steps_->setResizeMode(QListView::Adjust);
  steps_->setSpacing(2);
  steps_->setMinimumHeight(64);
  steps_->setMaximumHeight(96);
  for (const QString &st : sfc::allSteps()) {
    auto *item = new QListWidgetItem(st, steps_);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(Qt::Checked);
  }
  QFormLayout *form = formOn(tuningCard_->body());
  label(form, QT_TR_NOOP("Run name"), runName_);
  label(form, QT_TR_NOOP("Select the best by"), selectBy_);
  label(form, QT_TR_NOOP("Cross-validation"), inRow(tuningCard_, {cv_, cvFolds_}));
  label(form, QT_TR_NOOP("Random seed"), seed_);
  form->addRow(QString(), foldsNote_);
  label(form, QT_TR_NOOP("Network: max epochs"), annEpochs_);
  label(form, QT_TR_NOOP("Network: patience"), annPatience_);
  form->addRow(QString(), annBalance_);
  form->addRow(QString(), quick_);
  label(form, QT_TR_NOOP("Steps"), steps_);

  gridCard_ = new Card(this);
  gridCard_->setObjectName(QStringLiteral("gridCard"));
  toml_ = new QPushButton(gridCard_);
  toml_->setObjectName(QStringLiteral("editToml"));
  gridCard_->addAction(toml_);
  grids_ = new QTableWidget(0, 3, gridCard_);
  grids_->setObjectName(QStringLiteral("gridTable"));
  grids_->verticalHeader()->hide();
  grids_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  grids_->setSelectionMode(QAbstractItemView::NoSelection);
  grids_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  grids_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  grids_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  grids_->setWordWrap(false);
  gridNote_ = new QLabel(gridCard_);
  gridNote_->setObjectName(QStringLiteral("fieldLabel"));
  gridNote_->setWordWrap(true);
  gridCard_->setBodyMargins(12);
  gridCard_->body()->addWidget(grids_, 1);
  gridCard_->body()->addWidget(gridNote_);

  QVBoxLayout *ll = nullptr;
  QWidget *left = column(this, &ll);
  ll->addWidget(tuningCard_);
  ll->addStretch(1);
  body_->addWidget(sideBySide(scrolling(left, this), gridCard_, 2, 3,
                              c_->ctx().settings,
                              QStringLiteral("classification/tuningSplit"),
                              this),
                   1);

  c_->addPart(
      this, [this](const sfc::Settings &s) { fillFields(s); },
      [this](sfc::Settings &s, QString *e) { return readFields(s, e); });
  for (QCheckBox *w : {cv_, annBalance_})
    connect(w, &QCheckBox::toggled, this, [this] {
      if (!filling_)
        c_->edited();
    });
  connect(cv_, &QCheckBox::toggled, cvFolds_, &QWidget::setEnabled);
  connect(quick_, &QCheckBox::toggled, this, [this](bool on) {
    if (!filling_)
      c_->setQuick(on);
  });
  connect(runName_, &QLineEdit::editingFinished, this, [this] {
    if (!filling_)
      c_->edited();
  });
  connect(cvFolds_, &QSpinBox::valueChanged, this, &TuningStep::showGrids);
  connect(steps_, &QListWidget::itemChanged, this,
          [this](QListWidgetItem *item) {
            c_->setStepOn(item->text(), item->checkState() == Qt::Checked);
          });
  connect(toml_, &QPushButton::clicked, this, &TuningStep::editToml);
  connect(c_, &ClassificationController::stepsChanged, this,
          &TuningStep::showSteps);
  connect(c_, &ClassificationController::settingsFilled, this,
          &TuningStep::showGrids);
  connect(c_, &ClassificationController::datasetChanged, this,
          &TuningStep::showGrids);
  retranslate();
  retranslateCommon();
}

void TuningStep::fillFields(const sfc::Settings &s) {
  filling_ = true;
  runName_->setText(s.runName);
  selectBy_->setCurrentText(s.selectBy);
  cv_->setChecked(s.cvFolds.has_value());
  cvFolds_->setEnabled(s.cvFolds.has_value());
  if (s.cvFolds)
    cvFolds_->setValue(*s.cvFolds);
  seed_->setValue(s.randomSeed);
  annEpochs_->setValue(s.annMaxEpochs);
  annPatience_->setValue(s.annPatience);
  annBalance_->setChecked(s.annBalanceClasses);
  quick_->setChecked(c_->quick());
  filling_ = false;
  showSteps();
}

bool TuningStep::readFields(sfc::Settings &s, QString *) {
  s.runName = runName_->text().trimmed().isEmpty() ? QStringLiteral("run_01")
                                                   : runName_->text().trimmed();
  s.selectBy = selectBy_->currentText();
  s.cvFolds =
      cv_->isChecked() ? std::optional<int>(cvFolds_->value()) : std::nullopt;
  s.randomSeed = seed_->value();
  s.annMaxEpochs = annEpochs_->value();
  s.annPatience = annPatience_->value();
  s.annBalanceClasses = annBalance_->isChecked();
  return true;
}

void TuningStep::showSteps() {
  const QSignalBlocker block(steps_);
  for (int i = 0; i < steps_->count(); ++i)
    steps_->item(i)->setCheckState(
        c_->steps().contains(steps_->item(i)->text()) ? Qt::Checked
                                                      : Qt::Unchecked);
  showGrids();
}

void TuningStep::showGrids() {
  // The grids a run is made with (Quick's when it is on), every model, the
  // ones not trained in grey.
  const sfc::Settings s = c_->effectiveSettings();
  struct Line {
    QString model;
    sfc::Grid grid;
    QVariantMap fixed;
    bool on;
  };
  QList<Line> lines;
  lines << Line{QStringLiteral("logistic"), s.logisticGrid, {},
                s.modelsToRun.contains(QStringLiteral("logistic"))};
  for (const char *m : {"svm_linear", "svm_poly", "svm_rbf"})
    lines << Line{QLatin1String(m), s.svmGrids.value(QLatin1String(m)), {},
                  s.modelsToRun.contains(QLatin1String(m))};
  lines << Line{QStringLiteral("ann"), s.annGrid, s.annFixed,
                c_->steps().contains(QStringLiteral("ann"))};
  for (const char *m : {"random_forest", "gradient_boosting", "xgboost"})
    lines << Line{QLatin1String(m), s.treeGrids.value(QLatin1String(m)), {},
                  s.treeModelsToRun.contains(QLatin1String(m))};
  grids_->setRowCount(int(lines.size()));
  const QColor muted = palette().color(QPalette::PlaceholderText);
  int candidates = 0;
  for (int i = 0; i < int(lines.size()); ++i) {
    const Line &l = lines[i];
    const int n = int(sfc::expandGrid(l.grid).size());
    candidates += l.on ? n : 0;
    const QStringList cells{l.model, gridText(l.grid, l.fixed),
                            QString::number(n)};
    for (int j = 0; j < 3; ++j) {
      auto *item = new QTableWidgetItem(cells[j]);
      if (!l.on) {
        item->setForeground(muted);
        item->setToolTip(tr("Not trained: tick it on Models to train it"));
      }
      if (j == 1)
        item->setToolTip(cells[j]); // the grid in full, when cut short
      grids_->setItem(i, j, item);
    }
  }
  gridCard_->setHint(tr("%n candidate(s) to train", nullptr, candidates));
  // The fold count as the field has it now (read into the settings with the
  // other fields).
  const QString folds =
      cv_->isChecked()
          ? tr("Each candidate is trained %n time(s), once per fold of "
               "the training and validation days; the best is chosen "
               "by the mean over the folds.",
               nullptr, cvFolds_->value())
                : tr("Each candidate is trained on the training days and "
                     "scored on the validation days; the best is chosen "
                     "there.");
  gridNote_->setText(
      folds + QLatin1Char(' ') +
      tr("The test days are not seen until the end.") +
      (c_->quick() ? QStringLiteral("\n") +
                         tr("Quick is on: one small setting per model in "
                            "place of the grids of project.toml.")
                   : QString()));
}

void TuningStep::editToml() {
  // The whole of project.toml as text: the grids and the scatter lists are
  // edited here; the fields cover the rest.
  QString err;
  if (!c_->apply(&err)) {
    c_->edited(); // says what is wrong
    return;
  }
  QDialog d(this);
  d.setWindowTitle(tr("Settings as TOML"));
  d.resize(720, 640);
  auto *note = new QLabel(&d);
  note->setWordWrap(true);
  note->setText(tr("Every setting as TOML, the layout of sfc's project.toml. "
                   "Grids and the scatter lists are edited here; the steps' "
                   "fields cover the rest."));
  auto *text = new QPlainTextEdit(&d);
  text->setObjectName(QStringLiteral("tomlText"));
  text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  text->setPlainText(c_->state()->settings.toToml());
  ui::setHelp(text, tr("Every setting as text in the layout of sfc's "
                       "project.toml. Edit the parameter grids and the "
                       "scatter lists here, then Apply."));
  auto *error = new QLabel(&d);
  error->setObjectName(QStringLiteral("fieldLabel"));
  error->setWordWrap(true);
  auto *buttons =
      new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close, &d);
  buttons->button(QDialogButtonBox::Apply)->setToolTip(ui::helpText(
      tr("Reads the text into the steps' fields. An error in the text is "
         "reported and nothing changes.")));
  auto *l = new QVBoxLayout(&d);
  l->addWidget(note);
  l->addWidget(text, 1);
  l->addWidget(error);
  l->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, &d,
          [this, text, error] {
            try {
              c_->state()->settings = sfc::Settings::fromToml(text->toPlainText());
            } catch (const std::exception &e) {
              error->setText(
                  tr("Not applied: %1").arg(QString::fromUtf8(e.what())));
              return;
            }
            error->setText(tr("Applied."));
            c_->fill();
            c_->edited();
            text->setPlainText(c_->state()->settings.toToml());
          });
  d.exec();
}

void TuningStep::retranslate() {
  for (const auto &r : rows_)
    r.first->setText(tr(r.second));
  strip_->setTitle(tr("Tuning"));
  strip_->setHint(tr("How the best parameters of each model are chosen, and "
                     "which steps a run makes."));
  tuningCard_->setTitle(tr("Tuning"));
  gridCard_->setTitle(tr("Parameter grids"));
  toml_->setText(tr("Edit as TOML…"));
  toml_->setToolTip(ui::helpText(
      tr("The whole project.toml as text: the grids and the scatter lists "
         "are changed there.")));
  grids_->setHorizontalHeaderLabels({tr("Model"), tr("Grid"), tr("Candidates")});
  cv_->setText(tr("k-fold over train + validation days"));
  annBalance_->setText(tr("network: oversample the rarer classes"));
  quick_->setText(tr("Quick (small grids)"));
  foldsNote_->setText(tr("Folds are grouped by day and stratified by class: "
                         "a day is never split between two folds."));
  ui::setHelp(runName_,
              tr("Names this experiment; its files go to models/<run name>. "
                 "Running a name again adds rows to experiments.csv and "
                 "the latest per model counts."));
  ui::setHelp(selectBy_,
              tr("The score that picks the best parameters of each model: "
                 "f1_macro (F1 averaged over the classes, each class "
                 "counting the same) or accuracy (share of windows "
                 "classified correctly)."));
  ui::setHelp({cv_, cvFolds_},
              tr("Tunes parameters by k-fold cross-validation over the "
                 "training and validation days together (the number is k, "
                 "the number of folds) instead of the fixed validation "
                 "days. Slower, steadier."));
  ui::setHelp(seed_, tr("Starting value of the random numbers (the split "
                        "of days, the models). The same seed repeats the "
                        "same run."));
  ui::setHelp(annEpochs_, tr("The neural network: the most passes over the "
                             "training data in one training."));
  ui::setHelp(annPatience_,
              tr("The neural network: training stops early when the "
                 "result on the validation days has not improved for this many "
                 "epochs."));
  ui::setHelp(annBalance_,
              tr("The neural network: repeats windows of the rarer classes "
                 "in the training data until the classes are the same "
                 "size."));
  ui::setHelp(quick_,
              tr("One small setting per model in place of the grids, and a "
                 "short network training: for a first look. A study recipe "
                 "saved from here is quick too."));
  steps_->setToolTip(ui::helpText(
      tr("The steps of a run, in fixed order; tick the ones to do. split "
         "divides the days into training, validation and test; baseline, "
         "ann and trees train the models; compare puts their scores side "
         "by side; the others write figures.")));
  if (QLabel *l = ui::helpLabel(steps_))
    l->setToolTip(steps_->toolTip());
  showGrids();
}

// ---------------------------------------------------------------- results

ResultsStep::ResultsStep(ClassificationController *c, QWidget *parent)
    : MlStep(c, parent) {
  AppContext ctx = c_->ctx();
  // With a study: its classification runs; without: the project by hand.
  addStudyRun(true);
  addStudyRun(false);
  save_ = strip_->addButton(QString(), ui::Look::Plain);
  save_->setObjectName(QStringLiteral("saveProject"));
  stop_ = strip_->addButton(QString(), ui::Look::Plain);
  stop_->setObjectName(QStringLiteral("stopRun"));
  run_ = strip_->addButton(QString(), ui::Look::Primary);
  run_->setObjectName(QStringLiteral("runProject"));

  message_ = new QLabel(this);
  message_->setObjectName(QStringLiteral("fieldLabel"));
  message_->setWordWrap(true);
  message_->hide();
  body_->addWidget(message_);

  auto *split = new QSplitter(Qt::Vertical, this);
  split->setObjectName(QStringLiteral("resultsSplit"));
  split->setChildrenCollapsible(true);
  if (ctx.study) {
    scores_ = new CompareScores(ctx, CompareModel::of(ctx), split);
    split->addWidget(scores_);
  }
  experiments_ = new ExperimentsPane(split);
  split->addWidget(experiments_);
  logCard_ = new Card(split);
  logCard_->setObjectName(QStringLiteral("logCard"));
  log_ = new QPlainTextEdit(logCard_);
  log_->setReadOnly(true);
  log_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  logCard_->setBodyMargins(8);
  logCard_->body()->addWidget(log_);
  split->addWidget(logCard_);
  split->setStretchFactor(split->indexOf(experiments_), 3);
  ui::persistSplitter(split, ctx.settings,
                      QStringLiteral("classification/resultsSplit"));
  // On a short window the parts keep their size and the step scrolls.
  auto *scroll = new QScrollArea(this);
  scroll->setWidget(split);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  body_->addWidget(scroll, 1);

  connect(save_, &QPushButton::clicked, c_,
          &ClassificationController::saveProject);
  connect(run_, &QPushButton::clicked, c_, &ClassificationController::startRun);
  connect(stop_, &QPushButton::clicked, c_, &ClassificationController::stop);
  connect(c_, &ClassificationController::runningChanged, this,
          &ResultsStep::updateControls);
  connect(c_, &ClassificationController::logCleared, log_,
          &QPlainTextEdit::clear);
  connect(c_, &ClassificationController::logLine, log_,
          &QPlainTextEdit::appendPlainText);
  connect(c_, &ClassificationController::experimentsChanged, this,
          &ResultsStep::showExperiments);
  connect(c_, &ClassificationController::cellsChanged, this, [this] {
    if (isVisible())
      showMode();
  });
  connect(c_, &ClassificationController::messageChanged, this, [this] {
    message_->setText(c_->message());
    message_->setVisible(!c_->message().isEmpty());
  });
  if (StudyInputsBar *bar = c_->studyBar())
    connect(bar, &StudyInputsBar::inputsChanged, this, &ResultsStep::showMode);
  retranslate();
  retranslateCommon();
  showMode();
}

void ResultsStep::showEvent(QShowEvent *e) {
  MlStep::showEvent(e);
  showMode();
}

void ResultsStep::showMode() {
  const bool open = c_->ctx().study && c_->ctx().study->isOpen();
  const bool study = c_->usingStudy();
  if (scores_)
    scores_->setVisible(open);
  // The hand-made project's buttons, without the study.
  save_->setVisible(!study);
  run_->setVisible(!study);
  stop_->setVisible(!study);
  logCard_->setVisible(!study);
  showExperiments();
  updateControls();
}

void ResultsStep::showExperiments() {
  // With the study: the run of the active case's station, read as it is.
  if (c_->usingStudy()) {
    const study::Study &s = c_->ctx().study->study();
    const study::Recipe *r = s.findRecipe(c_->recipeId());
    study::ActiveCase *a = c_->ctx().active
                               ? c_->ctx().active
                               : study::ActiveCase::of(c_->ctx().study);
    const study::Case *cs = a ? a->currentCase() : nullptr;
    if (r && cs && !a->station().isEmpty()) {
      const QString dir = study::runDir(s, *cs, a->station(), *r);
      sfc::Settings st;
      st.station = a->station();
      st.earthquakeName = cs->id;
      st.runName = QStringLiteral("run");
      // The run's own settings, so the table shows no differences of its
      // own making.
      const QString own =
          sfc::modelsDir(dir, st) + QStringLiteral("/run/settings.toml");
      if (QFileInfo::exists(own)) {
        try {
          st = sfc::Settings::load(own, st);
          st.station = a->station();
          st.earthquakeName = cs->id;
        } catch (...) {
        }
      }
      experiments_->setProject(dir, st, true,
                               QStringLiteral("%1 · %2").arg(cs->name,
                                                             a->station()));
      return;
    }
    experiments_->setProject(QString(), sfc::Settings(), true);
    return;
  }
  const ClassificationState &st = *c_->state();
  experiments_->setProject(st.projectDir, st.settings, false,
                           st.settings.station);
}

void ResultsStep::updateControls() {
  run_->setEnabled(c_->canRun());
  stop_->setEnabled(c_->running());
  save_->setEnabled(!c_->state()->projectDir.isEmpty());
}

void ResultsStep::retranslate() {
  strip_->setTitle(tr("Results and comparison"));
  strip_->setHint(tr("Every case's test scores beside the baseline, then the "
                     "experiments with their models, figures and report."));
  save_->setText(tr("Save project.toml"));
  run_->setText(tr("Run"));
  stop_->setText(tr("Stop"));
  logCard_->setTitle(tr("Run log"));
  log_->setPlaceholderText(tr("The run log appears here."));
  save_->setToolTip(ui::helpText(
      tr("Writes the settings of the four steps to project.toml in the "
         "project folder.")));
  run_->setToolTip(ui::helpText(
      tr("Runs the ticked steps (Tuning) as a job. The log shows every "
         "parameter combination with its validation score.")));
  stop_->setToolTip(ui::helpText(tr("Stops the run.")));
}

} // namespace skg
