#include "modules/study/casespage.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFormLayout>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QUrl>
#include <QCryptographicHash>
#include <QDoubleSpinBox>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHash>
#include <QHBoxLayout>
#include <QPointer>
#include <QFontMetrics>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QScrollArea>
#include <QShowEvent>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QTimeZone>
#include <QVBoxLayout>

#include <cmath>
#include <exception>
#include <memory>

#include "api/backend.h"
#include "core/card.h"
#include "core/flowlayout.h"
#include "core/defaults.h"
#include "core/pill.h"
#include "core/theme.h"
#include "core/ui.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/study/casedialogs.h"
#include "modules/study/casemap.h"
#include "modules/study/coveragedialog.h"
#include "modules/study/studydisk.h"
#include "modules/study/studysetup.h"
#include "modules/study/studyswitcher.h"
#include "modules/study/waveforms.h"
#include "study/activecase.h"
#include "study/catalogs.h"
#include "study/runs.h"
#include "study/store.h"
#include "study/waveindex.h"
#include "studyui/contextbar.h"
#include "tdvms/catalog.h"
#include "text/text.h"

namespace skg {

using study::Case;
using study::Study;

namespace {

constexpr int kSortRole = Qt::UserRole + 1;     // what a cell sorts by
constexpr int kCoverageRole = Qt::UserRole + 2; // 0..1 of the span, or < 0

// A cell that sorts by a number or a folded text of its own, not by what it
// shows ("10 km" before "9 km", "Şırnak" after "Siirt").
class SortItem : public QTableWidgetItem {
public:
  SortItem(const QString &text, const QVariant &key) : QTableWidgetItem(text) {
    setData(kSortRole, key);
  }
  bool operator<(const QTableWidgetItem &other) const override {
    const QVariant a = data(kSortRole), b = other.data(kSortRole);
    if (a.userType() == QMetaType::Double && b.userType() == QMetaType::Double)
      return a.toDouble() < b.toDouble();
    return QString::compare(a.toString(), b.toString()) < 0;
  }
};

// The Waveforms cell of the station table: a small bar of how much of the
// span has data, before the words that say the same.
class CoverageDelegate : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;
  static constexpr int kBar = 44, kGap = 8;
  void paint(QPainter *p, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    const QVariant v = index.data(kCoverageRole);
    if (!v.isValid() || v.toDouble() < 0) {
      QStyledItemDelegate::paint(p, option, index);
      return;
    }
    // The cell as the style draws it, without its text; then the bar, and
    // the text to the right of it.
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    const QString words = opt.text;
    opt.text.clear();
    const QWidget *w = option.widget;
    QStyle *style = w ? w->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, p, w);
    const double f = qBound(0.0, v.toDouble(), 1.0);
    QRectF bar(option.rect.left() + 4, option.rect.center().y() - 3.0,
               kBar - 4, 7);
    const QColor ink = option.palette.color(
        option.state & QStyle::State_Selected ? QPalette::HighlightedText
                                              : QPalette::Text);
    p->save();
    p->setPen(ink);
    p->setFont(opt.font);
    const QRect textRect = option.rect.adjusted(kBar + kGap, 0, -4, 0);
    p->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                opt.fontMetrics.elidedText(words, Qt::ElideRight,
                                           textRect.width()));
    p->setRenderHint(QPainter::Antialiasing);
    QColor frame = ink;
    frame.setAlphaF(0.45f);
    p->setPen(QPen(frame, 1));
    p->setBrush(Qt::NoBrush);
    p->drawRoundedRect(bar, 2, 2);
    if (f > 0) {
      QRectF fill = bar.adjusted(1, 1, -1, -1);
      fill.setWidth(std::max(1.5, fill.width() * f));
      QColor solid = ink;
      solid.setAlphaF(0.75f);
      p->setPen(Qt::NoPen);
      p->setBrush(solid);
      p->drawRoundedRect(fill, 1.5, 1.5);
    }
    p->restore();
  }
  QSize sizeHint(const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override {
    QSize s = QStyledItemDelegate::sizeHint(option, index);
    if (index.data(kCoverageRole).isValid())
      s.rwidth() += kBar + kGap;
    return s;
  }
};

QString studyKey(const QString &dir) {
  return QString::fromLatin1(
      QCryptographicHash::hash(dir.toUtf8(), QCryptographicHash::Sha1)
          .toHex()
          .left(16));
}

} // namespace

std::function<bool(QWidget *, const QString &, const QString &)>
    CasesPage::confirm =
        [](QWidget *parent, const QString &title, const QString &text) {
          return QMessageBox::question(parent, title, text) == QMessageBox::Yes;
        };

int CasesPage::runsMadeStale(const Study &before, const Study &after,
                             const QString &caseId) {
  return api::CasesService::staleRuns(before, after, caseId);
}

namespace {

// Navigator arguments from the JSON the service answers: lists of strings
// become string lists and objects maps, as the pages that read them expect.
QVariant argOf(const QJsonValue &v) {
  if (v.isArray()) {
    const QJsonArray a = v.toArray();
    if (std::all_of(a.begin(), a.end(),
                    [](const QJsonValue &x) { return x.isString(); })) {
      QStringList out;
      for (const QJsonValue &x : a)
        out << x.toString();
      return out;
    }
    QVariantList out;
    for (const QJsonValue &x : a)
      out << argOf(x);
    return out;
  }
  if (v.isObject()) {
    QVariantMap out;
    const QJsonObject o = v.toObject();
    for (auto it = o.begin(); it != o.end(); ++it)
      out.insert(it.key(), argOf(it.value()));
    return out;
  }
  return v.toVariant();
}

} // namespace

api::CasesService &CasesPage::cases() const { return ctx_.api->cases(); }

bool CasesPage::failed(const api::Error &e) {
  // The study file changed elsewhere, or could not be saved: say so, and
  // put the page back to what is saved.
  if (e.code == QLatin1String("cases.changedOnDisk") ||
      e.code == QLatin1String("cases.saveFailed")) {
    banner_->setProperty("saveError", true);
    const bool elsewhere = e.code == QLatin1String("cases.changedOnDisk");
    showBanner(elsewhere
                   ? tr("⚠ The study file was changed on disk since this "
                        "window read it (by another window, or by hand), so "
                        "the change was not saved over it. Reload to see the "
                        "study as it is now, then make the change again.")
                   : tr("⚠ The study could not be saved, so the change was "
                        "not kept: %1")
                         .arg(e.message));
    reload_->setVisible(elsewhere);
    refresh(); // back to what this window knows
  } else if (!e.message.isEmpty()) {
    showBanner(QStringLiteral("⚠ ") + e.message);
  }
  return false;
}

void CasesPage::saved() {
  if (banner_->property("saveError").toBool()) {
    banner_->setProperty("saveError", false);
    showBanner(QString());
  }
  reload_->hide();
}

bool CasesPage::withStale(
    const std::function<bool(bool allowStale, api::Error *)> &call,
    const QString &title, const std::function<QString(int)> &question) {
  api::Error e;
  if (call(false, &e)) {
    saved();
    return true;
  }
  if (e.code != QLatin1String("cases.staleRuns"))
    return failed(e);
  const int stale = e.details.value(QStringLiteral("count")).toInt();
  if (!confirm(this, title, question(stale)))
    return false;
  e = {};
  if (call(true, &e)) {
    saved();
    return true;
  }
  return failed(e);
}

CasesPage::CasesPage(AppContext &ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx) {
  scan_ = &ctx_.api->cases().scan();
  stack_ = new QStackedWidget(this);

  // No study open.
  auto *empty = new QWidget(this);
  noStudy_ = new QLabel(empty);
  noStudy_->setObjectName(QStringLiteral("bigHint"));
  noStudy_->setAlignment(Qt::AlignCenter);
  noStudy_->setWordWrap(true);
  // New study and Open study are in the bar the window draws above every
  // study page; a second pair here would only be in the way.
  auto *emptyLayout = new QVBoxLayout(empty);
  emptyLayout->addStretch(2);
  emptyLayout->addWidget(noStudy_);
  emptyLayout->addStretch(3);
  stack_->addWidget(empty);

  // The study.
  auto *main = new QWidget(this);
  inputsCard_ = new Card(main);
  inputsCard_->setObjectName(QStringLiteral("studyInputsCard"));
  inputsCard_->setIcon(QStringLiteral("catalog"));
  inputsCard_->setBodyMargins(14);
  inputs_ = new QWidget(inputsCard_);
  inputsCard_->body()->addWidget(inputs_);
  catalogLabel_ = new QLabel(inputs_);
  dataLabel_ = new QLabel(inputs_);
  catalog_ = new QLineEdit(inputs_);
  catalog_->setObjectName(QStringLiteral("studyCatalog"));
  catalog_->setReadOnly(true);
  waveSummary_ = new QLabel(inputs_);
  waveSummary_->setObjectName(QStringLiteral("waveSummary"));
  waveSummary_->setWordWrap(true);
  catalogBrowse_ = new QPushButton(inputs_);
  catalogBrowse_->setObjectName(QStringLiteral("catalogOwn"));
  catalogGet_ = new QPushButton(inputs_);
  catalogGet_->setObjectName(QStringLiteral("catalogGet"));
  catalogUpdate_ = new QPushButton(inputs_);
  catalogUpdate_->setObjectName(QStringLiteral("catalogUpdate"));
  setup_ = new QPushButton(inputs_);
  setup_->setObjectName(QStringLiteral("studyInputs"));
  scanJob_ = new QPushButton(inputs_);
  scanJob_->setObjectName(QStringLiteral("scanJob"));
  scanJob_->setFlat(true);
  scanJob_->hide();
  waveButton_ = new QPushButton(inputs_);
  waveButton_->setObjectName(QStringLiteral("waveformsButton"));
  catalogTime_ = new QComboBox(inputs_);
  catalogTime_->setObjectName(QStringLiteral("catalogTime"));
  catalogTime_->addItem(QString(), 0.0);
  catalogTime_->addItem(QString(), 3.0);
  catalogTime_->addItem(QString(), QVariant()); // "Other…"
  auto *grid = new QGridLayout(inputs_);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->addWidget(catalogLabel_, 0, 0);
  catalogFacts_ = new QLabel(inputs_);
  catalogFacts_->setObjectName(QStringLiteral("catalogFacts"));
  catalogFacts_->setProperty("role", QStringLiteral("hint"));
  catalogFacts_->setWordWrap(true);
  auto *catalogColumn = new QVBoxLayout;
  catalogColumn->setSpacing(2);
  catalogColumn->addWidget(catalog_);
  catalogColumn->addWidget(catalogFacts_);
  grid->addLayout(catalogColumn, 0, 1);
  auto *catalogButtons = new QHBoxLayout;
  catalogButtons->addWidget(catalogUpdate_);
  catalogButtons->addWidget(catalogBrowse_);
  catalogButtons->addWidget(catalogGet_);
  catalogButtons->addWidget(catalogTime_);
  auto *waveButtons = new QHBoxLayout;
  waveButtons->addStretch(1);
  waveButtons->addWidget(scanJob_);
  waveButtons->addWidget(waveButton_);
  waveButtons->addWidget(setup_);
  grid->addLayout(catalogButtons, 0, 2);
  grid->addWidget(dataLabel_, 1, 0);
  grid->addWidget(waveSummary_, 1, 1);
  grid->addLayout(waveButtons, 1, 2);
  grid->setColumnStretch(1, 1);

  banner_ = new QLabel(main);
  banner_->setObjectName(QStringLiteral("banner"));
  banner_->setWordWrap(true);
  banner_->hide();
  reload_ = new QPushButton(main);
  reload_->setObjectName(QStringLiteral("reloadStudy"));
  reload_->hide();
  lockNote_ = new QLabel(main);
  lockNote_->setObjectName(QStringLiteral("lockNote"));
  lockNote_->setWordWrap(true);
  lockNote_->hide();

  // The toolbar: the ways to add a case, More, and the filter.
  fromMap_ = new QPushButton(main);
  fromMap_->setObjectName(QStringLiteral("addFromMap"));
  ui::setLook(fromMap_, ui::Look::Primary);
  add_ = new QPushButton(main);
  add_->setObjectName(QStringLiteral("addFromCatalog"));
  ui::setLook(add_, ui::Look::Outline);
  addRef_ = new QPushButton(main);
  addRef_->setObjectName(QStringLiteral("addReference"));
  ui::setLook(addRef_, ui::Look::Outline);
  remove_ = new QPushButton(main);
  remove_->setObjectName(QStringLiteral("removeCase"));
  auto *bar = new QHBoxLayout;
  bar->setSpacing(10);
  bar->addWidget(fromMap_);
  bar->addWidget(add_);
  bar->addWidget(addRef_);
  more_ = new QPushButton(main);
  more_->setObjectName(QStringLiteral("caseMore"));
  ui::setLook(more_, ui::Look::Outline);
  auto *moreMenu = new QMenu(more_);
  more_->setMenu(moreMenu);
  connect(moreMenu, &QMenu::aboutToShow, this,
          [this, moreMenu] { fillMenu(moreMenu); });
  bar->addWidget(more_);
  bar->addStretch(1);
  filter_ = new QLineEdit(main);
  filter_->setObjectName(QStringLiteral("caseFilter"));
  filter_->setClearButtonEnabled(true);
  filter_->setMinimumWidth(220);
  filter_->setMaximumWidth(320);
  bar->addWidget(filter_, 1);
  coverageButton_ = new QPushButton(main);
  coverageButton_->setObjectName(QStringLiteral("stationCoverage"));

  table_ = new QTableWidget(main);
  table_->setObjectName(QStringLiteral("caseTable"));
  table_->setColumnCount(9);
  table_->verticalHeader()->hide();
  table_->setShowGrid(false);
  table_->setAlternatingRowColors(true);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft |
                                                  Qt::AlignVCenter);
  // Sorted by a click on a heading; in the study's order until then.
  table_->horizontalHeader()->setSortIndicatorClearable(true);
  table_->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
  table_->setSortingEnabled(true);
  table_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(table_, &QWidget::customContextMenuRequested, this,
          [this](const QPoint &at) {
            QMenu menu(this);
            fillMenu(&menu);
            menu.exec(table_->viewport()->mapToGlobal(at));
          });
  connect(table_->horizontalHeader(), &QHeaderView::sectionResized, this,
          [this] { saveTableState(); });
  connect(table_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this,
          [this] { saveTableState(); });

  // The selected case: its headline, the stations near it, its catalog zone
  // and span, what is wrong, and the way on.
  detailCard_ = new Card(main);
  detailCard_->setObjectName(QStringLiteral("caseCard"));
  detailCard_->setIcon(QStringLiteral("cases"));
  QWidget *card = detailCard_;
  detail_ = card;
  name_ = new QLineEdit(card);
  name_->setObjectName(QStringLiteral("caseTitle"));
  facts_ = new QLabel(card);
  facts_->setObjectName(QStringLiteral("fieldLabel"));
  facts_->setWordWrap(true);
  stationsTitle_ = new QLabel(card);
  stationsTitle_->setObjectName(QStringLiteral("sectionCaption"));
  stationTable_ = new QTableWidget(card);
  stationTable_->setObjectName(QStringLiteral("stationTable"));
  stationTable_->verticalHeader()->hide();
  stationTable_->setShowGrid(false);
  stationTable_->setAlternatingRowColors(true);
  stationTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
  stationTable_->setSelectionMode(QAbstractItemView::SingleSelection);
  stationTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  stationTable_->horizontalHeader()->setStretchLastSection(true);
  stationTable_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft |
                                                         Qt::AlignVCenter);
  stationTable_->setMinimumHeight(120);
  stationTable_->setItemDelegateForColumn(4,
                                          new CoverageDelegate(stationTable_));
  stationTable_->horizontalHeader()->setSectionsClickable(true);
  // A click on Distance or Waveforms orders the candidates by it; a second
  // click goes back to the ticked ones first.
  connect(stationTable_->horizontalHeader(), &QHeaderView::sectionClicked,
          this, [this](int column) {
            if (column != 2 && column != 4)
              return;
            stationSort_ = stationSort_ == column ? 0 : column;
            showCase();
          });
  tickNearest_ = new QPushButton(card);
  tickNearest_->setObjectName(QStringLiteral("tickNearest"));
  ui::setLook(tickNearest_, ui::Look::Outline);
  untickAll_ = new QPushButton(card);
  untickAll_->setObjectName(QStringLiteral("untickAll"));
  ui::setLook(untickAll_, ui::Look::Outline);
  stationHint_ = new QLabel(card);
  stationHint_->setObjectName(QStringLiteral("stationHint"));
  stationHint_->setProperty("role", QStringLiteral("warning"));
  stationHint_->setWordWrap(true);
  folder_ = new QPushButton(card);
  folder_->setObjectName(QStringLiteral("stationFolder"));
  folderClear_ = new QPushButton(card);
  getWave_ = new QPushButton(card);
  getWave_->setObjectName(QStringLiteral("getWaveforms"));
  next_ = new QPushButton(card);
  next_->setObjectName(QStringLiteral("nextRecipes"));
  // They wrap onto a second line in a narrow card, where they used to be
  // cut off at both ends.
  auto *stationButtons = new FlowLayout(nullptr, 8, 8);
  stationButtons->addWidget(tickNearest_);
  stationButtons->addWidget(untickAll_);
  stationButtons->addWidget(folder_);
  stationButtons->addWidget(folderClear_);
  zoneLabel_ = new QLabel(card);
  zoneLabel_->setObjectName(QStringLiteral("fieldLabel"));
  zone_ = new QComboBox(card);
  zone_->addItem(QString(), int(study::Zone::Kind::Circle));
  zone_->addItem(QString(), int(study::Zone::Kind::Fault));
  radius_ = new QDoubleSpinBox(card);
  radius_->setObjectName(QStringLiteral("caseRadius"));
  radius_->setRange(1, 2000);
  radius_->setDecimals(0);
  spanLabel_ = new QLabel(card);
  spanLabel_->setObjectName(QStringLiteral("fieldLabel"));
  span_ = new QSpinBox(card);
  span_->setObjectName(QStringLiteral("caseSpan"));
  span_->setRange(1, 3650);
  auto *detailBody = detailCard_->body();
  detailBody->setSpacing(8);
  detailBody->addWidget(name_);
  detailBody->addWidget(facts_);
  detailBody->addSpacing(4);
  detailBody->addWidget(stationsTitle_);
  detailBody->addWidget(stationTable_, 1);
  detailBody->addLayout(stationButtons);
  auto *zoneRow = new QHBoxLayout;
  zoneRow->addWidget(zoneLabel_);
  zoneRow->addWidget(zone_, 1);
  zoneRow->addWidget(radius_);
  zoneRow->addSpacing(12);
  zoneRow->addWidget(spanLabel_);
  zoneRow->addWidget(span_);
  detailBody->addLayout(zoneRow);
  detailBody->addWidget(stationHint_);
  // The way on, beside the case's name: in sight however short the window.
  detailCard_->addAction(next_);
  detailCard_->addAction(getWave_);

  // The cases, and every case on one map under them.
  casesCard_ = new Card(main);
  casesCard_->setObjectName(QStringLiteral("casesCard"));
  casesCard_->setIcon(QStringLiteral("cases"));
  casesCard_->setBodyMargins(0);
  casesCard_->addAction(remove_);
  casesCard_->body()->addWidget(table_);
  table_->setFrameShape(QFrame::NoFrame);
  mapCard_ = new Card(main);
  mapCard_->setObjectName(QStringLiteral("whereCard"));
  mapCard_->setIcon(QStringLiteral("map"));
  mapCard_->setBodyMargins(12);
  map_ = new CaseMap(ctx_.theme, mapCard_);
  map_->embedIn(mapCard_);
  mapCard_->addAction(coverageButton_);
  mapCard_->body()->addWidget(map_);

  auto *left = new QSplitter(Qt::Vertical, main);
  left->setObjectName(QStringLiteral("casesLeft"));
  left->addWidget(casesCard_);
  left->addWidget(mapCard_);
  left->setStretchFactor(0, 1);
  left->setStretchFactor(1, 1);
  left->setChildrenCollapsible(false);
  left->setHandleWidth(14);
  casesCard_->setMinimumHeight(170);
  mapCard_->setMinimumHeight(240);
  left->setSizes({300, 380});
  auto *split = new QSplitter(Qt::Horizontal, main);
  split->setObjectName(QStringLiteral("casesSplit"));
  split->addWidget(left);
  split->addWidget(card);
  split->setStretchFactor(0, 1);
  split->setStretchFactor(1, 1);
  split->setChildrenCollapsible(false);
  split->setHandleWidth(14);
  table_->setMinimumWidth(380);
  detailCard_->setMinimumWidth(420);
  split->setSizes({560, 520});
  ui::persistSplitter(split, ctx_.settings, QStringLiteral("cases/split"));
  ui::persistSplitter(left, ctx_.settings, QStringLiteral("cases/leftSplit"));

  auto *content = new QWidget(main);
  content->setObjectName(QStringLiteral("casesContent"));
  auto *mainLayout = new QVBoxLayout(content);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(12);
  auto *bannerRow = new QHBoxLayout;
  bannerRow->addWidget(banner_, 1);
  bannerRow->addWidget(reload_, 0, Qt::AlignTop);
  mainLayout->addLayout(bannerRow);
  mainLayout->addWidget(lockNote_);
  mainLayout->addLayout(bar);
  mainLayout->addWidget(split, 1);
  // The study's inputs are set once: under the cases, a scroll away.
  mainLayout->addWidget(inputsCard_);
  // In a short window the page scrolls instead of squeezing the tables.
  content->setMinimumHeight(640);
  auto *scroll = new QScrollArea(main);
  scroll->setObjectName(QStringLiteral("casesScroll"));
  scroll->setWidget(content);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto *outer = new QVBoxLayout(main);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->addWidget(scroll);
  stack_->addWidget(main);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(stack_);

  connect(catalogBrowse_, &QPushButton::clicked, this,
          &CasesPage::chooseCatalog);
  connect(catalogGet_, &QPushButton::clicked, this, &CasesPage::getCatalog);
  connect(catalogUpdate_, &QPushButton::clicked, this,
          &CasesPage::updateBuiltIn);
  connect(setup_, &QPushButton::clicked, this, &CasesPage::openSetup);
  connect(waveButton_, &QPushButton::clicked, this, &CasesPage::openWaveforms);
  connect(catalogTime_, &QComboBox::activated, this, &CasesPage::offsetChosen);
  connect(folder_, &QPushButton::clicked, this,
          &CasesPage::chooseStationFolder);
  connect(folderClear_, &QPushButton::clicked, this,
          &CasesPage::clearStationFolder);
  connect(getWave_, &QPushButton::clicked, this, &CasesPage::getWaveforms);
  connect(next_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("runs"));
  });
  connect(stationTable_, &QTableWidget::itemSelectionChanged, this,
          &CasesPage::updateStationButtons);
  connect(scan_, &api::WaveScan::updated, this, [this] {
    updateWaveSummary();
    showCase();
  });
  connect(&cases(), &api::CasesService::builtInRefreshEnded, this,
          [this](quint64 id, bool ok, const QString &text) {
            if (id != refreshJob_)
              return;
            refreshJob_ = 0;
            catalogUpdate_->setEnabled(true);
            showBanner(ok ? QString() : text);
            if (ok)
              refresh();
          });
  connect(reload_, &QPushButton::clicked, this, [this] {
    QString error;
    reload_->hide();
    if (ctx_.study->reload(&error))
      showBanner(QString());
    else
      showBanner(tr("⚠ The study file could not be read again: %1").arg(error));
  });
  connect(scanJob_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(kNavJobsPanel);
  });
  connect(tickNearest_, &QPushButton::clicked, this, &CasesPage::tickNearest);
  connect(untickAll_, &QPushButton::clicked, this, &CasesPage::untickAll);
  connect(filter_, &QLineEdit::textChanged, this, &CasesPage::applyFilter);
  // Delete removes (after the question), Enter goes to the name to edit it,
  // Ctrl+F to the filter.
  table_->installEventFilter(this);
  auto *find = new QShortcut(QKeySequence::Find, this);
  find->setContext(Qt::WidgetWithChildrenShortcut);
  connect(find, &QShortcut::activated, this, [this] {
    filter_->setFocus(Qt::ShortcutFocusReason);
    filter_->selectAll();
  });
  setAcceptDrops(true);
  connect(add_, &QPushButton::clicked, this, &CasesPage::addFromCatalog);
  connect(addRef_, &QPushButton::clicked, this, &CasesPage::addReference);
  connect(remove_, &QPushButton::clicked, this, &CasesPage::removeCase);
  connect(table_, &QTableWidget::itemSelectionChanged, this,
          &CasesPage::showCase);
  connect(coverageButton_, &QPushButton::clicked, this, [this] {
    CoverageDialog dialog(ctx_, this);
    dialog.exec();
  });
  // The map and the tables select each other.
  connect(map_, &CaseMap::caseClicked, this, [this](const QString &id) {
    for (int i = 0; i < table_->rowCount(); ++i)
      if (table_->item(i, 0)->data(Qt::UserRole).toString() == id) {
        table_->selectRow(i);
        table_->scrollToItem(table_->item(i, 0));
      }
  });
  connect(map_, &CaseMap::stationClicked, this, [this](const QString &code) {
    for (int i = 0; i < stationTable_->rowCount(); ++i)
      if (stationTable_->item(i, 1) &&
          stationTable_->item(i, 1)->text() == code) {
        stationTable_->selectRow(i);
        stationTable_->scrollToItem(stationTable_->item(i, 1));
      }
  });
  // Another page can send the user here with a case (and a station) to fix.
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &page, const QVariantMap &args) {
              if (page != QLatin1String("cases"))
                return;
              // Earthquakes picked on the map: the add dialog on them, once
              // the window shows this page (not inside the request).
              if (args.contains(QStringLiteral("addEvents"))) {
                const std::vector<analysis::Event> events = eventsFromArgs(
                    args.value(QStringLiteral("addEvents")).toList());
                QPointer<CasesPage> self(this);
                if (!events.empty())
                  QTimer::singleShot(0, this, [self, events] {
                    if (self)
                      self->addEvents(events);
                  });
              }
              const QString id = args.value(QStringLiteral("case")).toString();
              const QString code =
                  args.value(QStringLiteral("station")).toString();
              selectCase(id);
              for (int i = 0; !code.isEmpty() && i < stationTable_->rowCount();
                   ++i)
                if (stationTable_->item(i, 1) &&
                    stationTable_->item(i, 1)->text() == code) {
                  stationTable_->selectRow(i);
                  stationTable_->scrollToItem(stationTable_->item(i, 1));
                }
            });
  connect(fromMap_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("map"));
  });
  // The selected case is the active case of every page, both ways.
  if (study::ActiveCase *a = active())
    connect(a, &study::ActiveCase::changed, this, &CasesPage::followActive);
  // A ticked station chosen in the table is the active station.
  connect(stationTable_, &QTableWidget::itemSelectionChanged, this, [this] {
    study::ActiveCase *a = active();
    const QString code = selectedStation();
    if (updating_ || !a || code.isEmpty() || a->caseId() != currentId())
      return;
    choosing_ = true;
    a->setStation(code); // ignored for a station the case does not tick
    choosing_ = false;
  });
  connect(name_, &QLineEdit::editingFinished, this, &CasesPage::saveCase);
  connect(stationTable_, &QTableWidget::itemChanged, this,
          &CasesPage::saveCase);
  connect(zone_, &QComboBox::activated, this, &CasesPage::saveCase);
  connect(radius_, &QDoubleSpinBox::editingFinished, this,
          &CasesPage::saveCase);
  connect(span_, &QSpinBox::editingFinished, this, &CasesPage::saveCase);
  connect(ctx_.study, &study::StudyStore::changed, this, &CasesPage::refresh);
  connect(ctx_.theme, &Theme::changed, this, &CasesPage::showCase);

  retranslate();
  refresh();
}

bool CasesPage::eventFilter(QObject *o, QEvent *e) {
  if (o == table_ && e->type() == QEvent::KeyPress) {
    const int key = static_cast<QKeyEvent *>(e)->key();
    if (key == Qt::Key_Delete || key == Qt::Key_Backspace) {
      removeCase();
      return true;
    }
    if ((key == Qt::Key_Return || key == Qt::Key_Enter) &&
        detail_->isEnabled()) {
      name_->setFocus(Qt::ShortcutFocusReason);
      name_->selectAll();
      return true;
    }
  }
  return QWidget::eventFilter(o, e);
}

void CasesPage::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    refresh();
  }
  QWidget::changeEvent(e);
}

void CasesPage::retranslate() {
  noStudy_->setText(
      tr("A study runs the same analyses on several earthquakes and puts "
         "the results side by side.\nStart a new study in an empty folder, "
         "or open an existing one."));
  inputsCard_->setTitle(tr("Study inputs"));
  casesCard_->setTitle(tr("Cases"));
  mapCard_->setTitle(tr("Where"));
  fromMap_->setText(tr("Add from the map"));
  fromMap_->setToolTip(ui::helpText(
      tr("Opens the Map page, where earthquakes are picked on the map and "
         "added as cases.")));
  catalogLabel_->setText(tr("Earthquake catalog"));
  dataLabel_->setText(tr("Waveforms"));
  catalog_->setPlaceholderText(tr("AFAD catalog export, CSV or .gz"));
  catalogBrowse_->setText(tr("Use my own file…"));
  catalogGet_->setText(tr("Get the catalog…"));
  catalogUpdate_->setText(tr("Update…"));
  setup_->setText(tr("Study inputs…"));
  waveButton_->setText(tr("Waveforms…"));
  catalogTime_->setItemText(0, tr("times in UTC"));
  catalogTime_->setItemText(1, tr("times in Turkey time (+3)"));
  catalogTime_->setItemText(2, tr("another offset…"));
  folder_->setText(tr("Choose folder…"));
  folderClear_->setText(tr("Use the study's folders"));
  add_->setText(tr("Add from catalog…"));
  addRef_->setText(tr("Add reference date…"));
  remove_->setText(tr("Remove"));
  reload_->setText(tr("Reload"));
  reload_->setToolTip(ui::helpText(
      tr("Reads the study file again as it is on disk now, with what was "
         "changed elsewhere. The change refused here is not kept.")));
  more_->setText(tr("More"));
  more_->setToolTip(ui::helpText(
      tr("What else can be done with the selected cases: duplicate one, "
         "change the span or the stations of several at once, get their "
         "waveforms together, and put back cases removed since the "
         "application was started. The same list opens with a right click "
         "on the table.")));
  filter_->setPlaceholderText(tr("filter cases… (Ctrl+F)"));
  ui::setHelp(filter_, tr("Shows only the cases whose name, place, date or "
                          "stations contain this text. Capitals and Turkish "
                          "letters do not matter."));
  scanJob_->setText(tr("Show the scan"));
  scanJob_->setToolTip(ui::helpText(
      tr("The waveform folders are being read. This opens the Jobs panel, "
         "where the scan shows how far it is and can be stopped.")));
  tickNearest_->setText(tr("Tick nearest with data"));
  tickNearest_->setToolTip(ui::helpText(
      tr("Ticks the three nearest stations that have waveforms in this "
         "case's span, in addition to those already ticked.")));
  untickAll_->setText(tr("Untick all"));
  untickAll_->setToolTip(ui::helpText(
      tr("Unticks every station of this case. Their results stay on disk "
         "and come back when a station is ticked again.")));
  coverageButton_->setText(tr("Station coverage…"));
  coverageButton_->setToolTip(ui::helpText(
      tr("A map of what your stations cover: the area within a distance of "
         "the stations you have waveforms of (or of the stations ticked in "
         "the cases), and which earthquakes of the catalog fall inside "
         "it.")));
  table_->setHorizontalHeaderLabels(
      {tr("Case"), tr("Type"), tr("Origin time (UTC)"), tr("M"), tr("Depth"),
       tr("Stations"), tr("Span"), tr("Data"), tr("Runs")});
  if (QTableWidgetItem *h = table_->horizontalHeaderItem(7))
    h->setToolTip(ui::helpText(
        tr("How many of the case's ticked stations have waveforms in its "
           "span, of how many are ticked.")));
  if (QTableWidgetItem *h = table_->horizontalHeaderItem(8))
    h->setToolTip(ui::helpText(
        tr("How many of the case's runs are finished and current, of how "
           "many the study's recipes make for it. The Runs page has the "
           "rest.")));
  ui::setEmptyHint(table_,
                   tr("No cases yet.\nAdd from catalog… picks an "
                      "earthquake, from the built-in list or your own "
                      "catalog."));
  stationsTitle_->setText(tr("STATIONS NEAR THE EPICENTRE"));
  zoneLabel_->setText(tr("Catalog zone"));
  zone_->setItemText(0, tr("Circle around the epicentre, radius"));
  zone_->setItemText(1, tr("Fault zone (East Anatolian), buffer"));
  radius_->setSuffix(tr(" km"));
  spanLabel_->setText(tr("Span"));
  span_->setSuffix(tr(" days"));

  ui::setHelp({catalogLabel_, catalog_},
              tr("The earthquake catalog of this study. Without a file of "
                 "its own the study uses the built-in list of large "
                 "earthquakes, which is enough to pick cases. The Indicators "
                 "and the Features calibration count small earthquakes and "
                 "need a full catalog: an AFAD export, or a download."));
  catalogBrowse_->setToolTip(ui::helpText(
      tr("Chooses a catalog file of your own: an AFAD export as CSV, plain "
         "or .gz. Cases are picked from it and the analyses read their "
         "events from it.")));
  catalogGet_->setToolTip(ui::helpText(
      tr("Downloads the earthquakes around this study's cases from an FDSN "
         "event service into the study folder and makes that file the "
         "study's catalog.")));
  catalogUpdate_->setToolTip(ui::helpText(
      tr("Brings the built-in lists up to date over the network: the "
         "stations from the AFAD portal and the large earthquakes from "
         "USGS.")));
  setup_->setToolTip(ui::helpText(
      tr("The catalog and the waveform folders of the study in one dialog, "
         "as when the study was created.")));
  ui::setHelp(catalogTime_,
              tr("Whether the times in the catalog file are UTC or Turkey "
                 "time (UTC+3). AFAD exports are UTC. A wrong choice shifts "
                 "every event by three hours."));
  ui::setHelp({dataLabel_, waveSummary_, waveButton_},
              tr("For the Features recipes: the folders holding the "
                 "waveforms you already have, and what was found in them. "
                 "The station of each file is read from its miniSEED "
                 "headers, so any folder layout works. Not needed for "
                 "Indicators."));
  folder_->setToolTip(ui::helpText(
      tr("For the selected, ticked station: use the files of one folder you "
         "choose, whatever the study's waveform folders hold. For data whose "
         "headers carry a different station code.")));
  folderClear_->setToolTip(ui::helpText(
      tr("Drops the folder chosen for the selected station, so its files "
         "are looked up in the study's waveform folders again.")));
  getWave_->setToolTip(ui::helpText(
      tr("Step 2: opens the Data page with this case's stations and span "
         "filled in, to download what is missing.")));
  next_->setToolTip(ui::helpText(
      tr("Step 3: goes to the Runs page, where recipes are made and run on "
         "the cases. Features recipes need the waveforms first; Indicators "
         "recipes do not.")));
  updateStationButtons();
  add_->setToolTip(ui::helpText(
      tr("Adds a case by picking an earthquake from the study's catalog and "
         "ticking the stations near it.")));
  addRef_->setToolTip(ui::helpText(
      tr("Adds a case with no earthquake: a date at a place, studied the "
         "same way so it can be read beside the earthquakes.")));
  remove_->setToolTip(ui::helpText(
      tr("Takes the selected cases out of the study (also the Delete key). "
         "Their result folders stay on disk, and More ▸ Put back brings a "
         "case back with its runs until the application is closed.")));
  ui::setHelp(name_, tr("The case's name, as shown in the tables and the "
                        "figures. Changes are saved at once. Renaming keeps "
                        "the case's folder and its finished runs."));
  stationTable_->setToolTip(ui::helpText(
      tr("Tick the stations this case is studied from. Each ticked station "
         "is a row of its own on the Runs and Compare pages. Waveforms says "
         "how many days of the span the study's waveform folders hold for "
         "the station; the small bar shows the same share. Click the "
         "Distance or Waveforms heading to order the stations by it.")));
  ui::setHelp({zoneLabel_, zone_},
              tr("Which catalog events count for this case in the Indicators "
                 "recipes: those within a circle around the epicentre, or "
                 "those within a buffer on both sides of the shipped East "
                 "Anatolian fault traces."));
  ui::setHelp(radius_, tr("Radius of the circle, or width of the buffer on "
                          "each side of the fault traces, in km. Larger "
                          "takes in more events."));
  ui::setHelp({spanLabel_, span_},
              tr("How many days before the event are studied. The Indicators "
                 "recipes use the catalog from one window before the span "
                 "up to, but not including, the event. Changing it marks "
                 "the case's finished runs stale."));
}

QString CasesPage::currentId() const {
  // The one selected case; with several selected there is none to show.
  const QStringList ids = selectedIds();
  return ids.size() == 1 ? ids.first() : QString();
}

QStringList CasesPage::selectedIds() const {
  QStringList ids;
  if (!table_->selectionModel())
    return ids;
  QList<int> rows;
  for (const QModelIndex &i : table_->selectionModel()->selectedRows())
    rows << i.row();
  std::sort(rows.begin(), rows.end());
  for (int row : std::as_const(rows))
    if (table_->item(row, 0) && !table_->isRowHidden(row))
      ids << table_->item(row, 0)->data(Qt::UserRole).toString();
  return ids;
}

void CasesPage::refresh() {
  const bool open = ctx_.study->isOpen();
  stack_->setCurrentIndex(open ? 1 : 0);
  if (!open)
    return;
  const Study &s = ctx_.study->study();
  const QStringList keep = selectedIds();
  updating_ = true;
  const bool noCatalog = s.catalog.isEmpty();
  const bool lostCatalog = !noCatalog && !QFileInfo::exists(s.catalogPath());
  if (noCatalog) {
    const study::BuiltInCatalog b = study::builtInCatalog();
    // "updated" only when it was: the list as shipped is as old as the
    // release, which the date of its last earthquake bounds from below.
    catalog_->setText(
        (b.refreshed ? tr("Built-in list: M ≥ %1 since %2, updated %3")
                     : tr("Built-in list: M ≥ %1 since %2, as shipped (to %3)"))
            .arg(b.minMagnitude, 0, 'f', 0)
            .arg(b.first.year())
            .arg(b.updated.toString(Qt::ISODate)));
  } else {
    catalog_->setText(s.catalogPath());
  }
  catalog_->setCursorPosition(0);
  // What the catalog holds, and whether that is enough for the tools.
  QString facts;
  if (!noCatalog && !lostCatalog) {
    const api::CasesCatalogFacts cs = api::CasesService::catalogFacts(
        s.catalogPath(), s.catalogUtcOffsetHours);
    if (cs.ok) {
      facts = tr("%1 events, %2 to %3, magnitudes from about %4")
                  .arg(cs.events)
                  .arg(cs.first.toString(Qt::ISODate),
                       cs.last.toString(Qt::ISODate))
                  .arg(cs.floor, 0, 'f', 1);
      if (cs.sparse)
        facts += QStringLiteral("\n") +
                 tr("⚠ Sparse: fine for choosing cases. The calibration of "
                    "the features only avoids earthquakes of that size and "
                    "larger, and the indicators need the small ones too: use "
                    "a full catalog (an AFAD export) for those.");
    }
  }
  catalogFacts_->setText(facts);
  catalogFacts_->setVisible(!facts.isEmpty());
  catalogUpdate_->setVisible(noCatalog);
  // The built-in list is in UTC; there is nothing to choose.
  catalogTime_->setVisible(!noCatalog);
  catalog_->setStyleSheet(
      lostCatalog ? QStringLiteral("color: %1;")
                        .arg(ctx_.theme->statusColor(QStringLiteral("serious"))
                                 .name())
                  : QString());
  add_->setEnabled(!lostCatalog);
  add_->setToolTip(ui::helpText(
      lostCatalog
          ? tr("The catalog file is not where the study says it is: %1. "
               "Choose it again above.")
                .arg(s.catalogPath())
          : noCatalog
                ? tr("Adds a case by picking an earthquake from the "
                     "built-in list of large earthquakes and ticking the "
                     "stations near it.")
                : tr("Adds a case by picking an earthquake from the study's "
                     "catalog and ticking the stations near it.")));
  // The offset: one of the two usual ones, or whatever the study says.
  while (catalogTime_->count() > 3)
    catalogTime_->removeItem(2);
  int offsetIndex = catalogTime_->findData(s.catalogUtcOffsetHours);
  if (offsetIndex < 0) {
    catalogTime_->insertItem(
        2,
        tr("times in UTC%1%2")
            .arg(s.catalogUtcOffsetHours < 0 ? QStringLiteral("−")
                                             : QStringLiteral("+"))
            .arg(std::abs(s.catalogUtcOffsetHours)),
        s.catalogUtcOffsetHours);
    offsetIndex = 2;
  }
  catalogTime_->setCurrentIndex(offsetIndex);
  updateWaveSummary();
  // Waveform folders that were never scanned, or that gained files since
  // (a download on the Data page): scan them, which reads only what is new.
  cases().scanIfChanged();
  // Filled in the study's order with sorting off, then put back in the
  // order the user chose (a row would move while it is being filled).
  table_->setSortingEnabled(false);
  table_->clearSelection();
  table_->setRowCount(int(s.cases.size()));
  int rows = 0;
  const QList<api::CasesRow> counts = cases().rows();
  for (int i = 0; i < int(s.cases.size()); ++i) {
    const Case &c = s.cases[i];
    rows += int(c.stations.size());
    QStringList codes;
    for (const study::StationRef &st : c.stations)
      codes << st.code;
    const api::CasesRow &row = counts[i];
    const int withData = row.withData;
    const int done = row.runsDone, total = row.runsTotal;
    const bool noMag = std::isnan(c.magnitude), noDepth = std::isnan(c.depthKm);
    const QString data =
        c.stations.isEmpty()
            ? QStringLiteral("–")
            : (withData < int(c.stations.size()) ? QStringLiteral("⚠ ")
                                                 : QString()) +
                  tr("%1 of %2").arg(withData).arg(c.stations.size());
    const QString runs = total == 0 ? QStringLiteral("–")
                                    : tr("%1 of %2").arg(done).arg(total);
    const QList<QPair<QString, QVariant>> cells = {
        {c.name, text::fold(c.name)},
        {c.reference ? tr("reference") : tr("earthquake"),
         c.reference ? QStringLiteral("1") : QStringLiteral("0")},
        {c.time.toString(QStringLiteral("yyyy-MM-dd HH:mm")),
         double(c.time.toSecsSinceEpoch())},
        {noMag ? QStringLiteral("–") : QString::number(c.magnitude, 'f', 1),
         noMag ? -1.0 : c.magnitude},
        {noDepth ? QStringLiteral("–") : tr("%1 km").arg(c.depthKm, 0, 'f', 0),
         noDepth ? -1.0 : c.depthKm},
        {codes.isEmpty() ? QStringLiteral("–")
                         : codes.join(QStringLiteral(", ")),
         double(codes.size())},
        {tr("%n day(s)", nullptr, c.spanDays), double(c.spanDays)},
        {data, c.stations.isEmpty()
                   ? -1.0
                   : double(withData) / double(c.stations.size())},
        {runs, total == 0 ? -1.0 : double(done) / double(total)}};
    for (int col = 0; col < int(cells.size()); ++col) {
      auto *item = new SortItem(cells[col].first, cells[col].second);
      item->setData(Qt::UserRole, c.id);
      table_->setItem(i, col, item);
    }
    table_->item(i, 0)->setToolTip(
        c.place.isEmpty() ? c.name : c.name + QStringLiteral(" · ") + c.place);
    table_->item(i, 5)->setToolTip(codes.join(QStringLiteral(", ")));
    table_->item(i, 7)->setToolTip(
        c.stations.isEmpty()
            ? tr("No station is ticked: only the Indicators recipes run for "
                 "this case.")
            : tr("%1 of the %2 ticked station(s) have waveforms in the span.")
                  .arg(withData)
                  .arg(c.stations.size()));
    table_->item(i, 8)->setToolTip(
        total == 0
            ? tr("No recipe yet: they are made on the Runs page.")
            : tr("%1 of %2 run(s) are finished and current.")
                  .arg(done)
                  .arg(total));
  }
  // Column widths and the order: as this study was left, else fitted.
  const QString stateKey =
      QStringLiteral("cases/table/") + studyKey(s.dir);
  if (tableStateOf_ != s.dir) {
    tableStateOf_ = s.dir;
    const QByteArray state = ctx_.settings->value(stateKey).toByteArray();
    if (state.isEmpty() || !table_->horizontalHeader()->restoreState(state)) {
      table_->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
      fitColumns();
    }
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->horizontalHeader()->setSortIndicatorClearable(true);
    table_->horizontalHeader()->setSectionsClickable(true);
  } else if (!ctx_.settings->contains(stateKey)) {
    fitColumns();
  }
  table_->setSortingEnabled(true);
  // The same cases selected as before; the first one when there was none.
  bool any = false;
  for (int row = 0; row < table_->rowCount(); ++row)
    if (keep.contains(table_->item(row, 0)->data(Qt::UserRole).toString())) {
      table_->selectionModel()->select(
          table_->model()->index(row, 0),
          QItemSelectionModel::Select | QItemSelectionModel::Rows);
      if (!any)
        table_->setCurrentCell(row, 0, QItemSelectionModel::NoUpdate);
      any = true;
    }
  // Nothing kept: the active case, else the first.
  if (!any && !s.cases.isEmpty()) {
    const study::ActiveCase *a = active();
    const QString first = a && s.findCase(a->caseId()) ? a->caseId()
                                                       : s.cases.first().id;
    for (int row = 0; row < table_->rowCount(); ++row)
      if (table_->item(row, 0)->data(Qt::UserRole).toString() == first)
        table_->selectRow(row);
  }
  setSummary(tr("%1 cases · %2 station rows").arg(s.cases.size()).arg(rows));
  updating_ = false;
  applyFilter();
  showCase();
  updateEditable();
}

void CasesPage::fitColumns() {
  // To their contents, but a long name or a long list of stations does not
  // push what the case still needs out of sight; the full text is in the
  // cell's tooltip.
  table_->resizeColumnsToContents();
  table_->setColumnWidth(0, std::min(table_->columnWidth(0), 190));
  table_->setColumnWidth(5, std::min(table_->columnWidth(5), 110));
  // A heading is never cut off: it is bold, carries the sort mark, and is
  // longer in some languages than any cell under it.
  for (int c = 0; c < table_->columnCount(); ++c) {
    const QString heading =
        table_->model()->headerData(c, Qt::Horizontal).toString();
    QFont bold = table_->horizontalHeader()->font();
    bold.setBold(true);
    const int need = QFontMetrics(bold).horizontalAdvance(heading) + 34;
    if (table_->columnWidth(c) < need)
      table_->setColumnWidth(c, need);
  }
}

bool CasesPage::editable() const {
  return ctx_.study->isOpen() && ctx_.study->holdsLock();
}

void CasesPage::updateEditable() {
  // Without the study's lock nothing can be saved: say why once, and do not
  // offer what would only fail.
  const bool can = editable();
  const bool open = ctx_.study->isOpen();
  lockNote_->setVisible(open && !can);
  if (open && !can) {
    lockNote_->setText(
        tr("⚠  Nothing can be changed in this study from here: its folder is "
           "not held by this window. Either the folder cannot be written "
           "(read-only media, a drive that is full or was unplugged), or the "
           "study is open in another window, which is where it is changed. "
           "It can still be looked at."));
    lockNote_->setStyleSheet(
        QStringLiteral("QLabel { color: %1; }")
            .arg(ctx_.theme->statusColor(QStringLiteral("serious")).name()));
  }
  for (QWidget *w : std::initializer_list<QWidget *>{
           addRef_, more_, catalogBrowse_, catalogGet_, catalogUpdate_,
           catalogTime_, setup_, waveButton_})
    w->setEnabled(can);
  fromMap_->setEnabled(can && ctx_.nav);
  if (!can) {
    add_->setEnabled(false);
    remove_->setEnabled(false);
    detail_->setEnabled(false);
  }
}

void CasesPage::saveTableState() {
  // Only what the user did: not the widths set while the table is filled.
  if (updating_ || !ctx_.study->isOpen() ||
      tableStateOf_ != ctx_.study->study().dir)
    return;
  ctx_.settings->setValue(QStringLiteral("cases/table/") +
                              studyKey(ctx_.study->study().dir),
                          table_->horizontalHeader()->saveState());
}

void CasesPage::applyFilter() {
  const QString needle = text::fold(filter_->text().trimmed());
  int shown = 0;
  for (int row = 0; row < table_->rowCount(); ++row) {
    QString all;
    for (int col = 0; col < table_->columnCount(); ++col)
      if (const QTableWidgetItem *it = table_->item(row, col))
        all += it->text() + QLatin1Char(' ') + it->toolTip() +
               QLatin1Char(' ');
    const bool match = needle.isEmpty() || text::fold(all).contains(needle);
    table_->setRowHidden(row, !match);
    shown += match ? 1 : 0;
  }
  if (!needle.isEmpty() && ctx_.study->isOpen())
    setSummary(tr("%1 of %2 cases shown")
                   .arg(shown)
                   .arg(ctx_.study->study().cases.size()));
  else if (ctx_.study->isOpen()) {
    int rows = 0;
    for (const Case &c : ctx_.study->study().cases)
      rows += int(c.stations.size());
    setSummary(tr("%1 cases · %2 station rows")
                   .arg(ctx_.study->study().cases.size())
                   .arg(rows));
  }
}

void CasesPage::setSummary(const QString &text) { casesCard_->setHint(text); }

study::ActiveCase *CasesPage::active() const {
  return ctx_.active ? ctx_.active : study::ActiveCase::of(ctx_.study);
}

void CasesPage::selectCase(const QString &id) {
  // A filter must not hide the case asked for.
  for (int i = 0; !id.isEmpty() && i < table_->rowCount(); ++i)
    if (table_->item(i, 0)->data(Qt::UserRole).toString() == id &&
        table_->isRowHidden(i))
      filter_->clear();
  for (int i = 0; !id.isEmpty() && i < table_->rowCount(); ++i)
    if (table_->item(i, 0)->data(Qt::UserRole).toString() == id) {
      table_->selectRow(i);
      table_->scrollToItem(table_->item(i, 0));
    }
}

void CasesPage::followActive() {
  // Set from here, or the study changed (refresh() is on its way): nothing
  // to do.
  const study::ActiveCase *a = active();
  if (!a || choosing_ || updating_ || a->following() ||
      !ctx_.study->isOpen()) {
    updateStatus();
    return;
  }
  if (!a->caseId().isEmpty() && currentId() != a->caseId())
    selectCase(a->caseId());
  // Its station, when the case shows it.
  if (!a->station().isEmpty() && selectedStation() != a->station())
    for (int i = 0; i < stationTable_->rowCount(); ++i)
      if (stationTable_->item(i, 1) &&
          stationTable_->item(i, 1)->text() == a->station()) {
        const QSignalBlocker block(stationTable_);
        stationTable_->selectRow(i);
        updateStationButtons();
      }
  updateStatus();
}

void CasesPage::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  updateStatus();
}

void CasesPage::updateStatus() {
  ContextBar *bar = isVisible() ? ContextBar::forWidget(this) : nullptr;
  if (!bar)
    return;
  const study::ActiveCase *a = active();
  const Case *c = a ? a->currentCase() : nullptr;
  if (!c || !ctx_.study->isOpen()) {
    bar->setStatus(QString());
    return;
  }
  // What the waveform folders hold of the case's ticked stations in its
  // span: the Data column of the table.
  if (c->stations.isEmpty()) {
    bar->setStatus(tr("no station ticked"), Pill::Kind::Missing);
    return;
  }
  int with = 0;
  for (const study::StationRef &st : c->stations)
    with += hasWaveformsIn(ctx_.study->study(), st, c->spanStart(), c->time)
                ? 1
                : 0;
  const int n = int(c->stations.size());
  bar->setStatus(tr("waveforms for %1 of %n station(s)", nullptr, n).arg(with),
                 with == n   ? Pill::Kind::Ok
                 : with == 0 ? Pill::Kind::Missing
                             : Pill::Kind::Stale);
}

void CasesPage::showCase() {
  if (updating_ || !ctx_.study->isOpen())
    return;
  const Study &s = ctx_.study->study();
  const Case *c = s.findCase(currentId());
  const int chosen = int(selectedIds().size());
  detail_->setEnabled(c != nullptr && editable());
  remove_->setEnabled(chosen > 0 && editable());
  name_->setPlaceholderText(
      chosen > 1 ? tr("%n cases selected: More has what can be done with "
                      "them together",
                      nullptr, chosen)
                 : QString());
  detailCard_->setTitle(
      c ? (c->reference ? tr("Reference date: %1").arg(c->name) : c->name)
      : chosen > 1 ? tr("%n cases selected", nullptr, chosen)
                   : tr("No case selected"));
  if (!c) {
    updating_ = true;
    name_->clear();
    facts_->clear();
    map_->setStudy(s, {}); // every case, none selected
    stationTable_->setRowCount(0);
    stationHint_->clear();
    stationHint_->hide();
    updating_ = false;
    updateStationButtons();
    return;
  }
  // The one case selected is the case of every page.
  if (study::ActiveCase *a = active(); a && a->caseId() != c->id) {
    choosing_ = true;
    a->set(c->id);
    choosing_ = false;
    updateStatus();
  }
  QString keepStation = selectedStation();
  if (const study::ActiveCase *a = active();
      keepStation.isEmpty() && a && a->caseId() == c->id)
    keepStation = a->station();
  updating_ = true;
  name_->setText(c->name);
  const QString when =
      c->time.toString(QStringLiteral("yyyy-MM-dd HH:mm")) + tr(" UTC");
  const QString where = QStringLiteral("%1°N, %2°E")
                            .arg(c->lat, 0, 'f', 3)
                            .arg(c->lon, 0, 'f', 3);
  facts_->setText(
      c->reference ? tr("Reference date · %1 · %2").arg(when, where)
                   : tr("M %1 · %2 · depth %3 km · %4%5")
                         .arg(c->magnitude, 0, 'f', 1)
                         .arg(when)
                         .arg(c->depthKm, 0, 'f', 0)
                         .arg(where, c->place.isEmpty()
                                         ? QString()
                                         : QStringLiteral(" · ") + c->place));
  // Candidates: the case's own stations first, then the nearest; how much
  // of the span each has, for the bar and for ordering by it.
  const api::CasesDetail d = *cases().detail(
      c->id, stationSort_ == 2   ? api::CasesStationOrder::Distance
             : stationSort_ == 4 ? api::CasesStationOrder::Coverage
                                 : api::CasesStationOrder::Ticked);
  candidates_.clear();
  QStringList ticked, cells;
  for (const api::CasesCandidate &cand : d.candidates) {
    candidates_ << cand.station;
    cells << cand.waveforms;
    if (cand.ticked)
      ticked << cand.station.code;
  }
  fillStationTable(stationTable_, candidates_, ticked,
                   [&cells, this](const study::StationRef &st) {
                     for (int i = 0; i < int(candidates_.size()); ++i)
                       if (candidates_[i].code == st.code)
                         return cells.value(i);
                     return QString();
                   });
  for (int i = 0; i < stationTable_->rowCount(); ++i)
    if (QTableWidgetItem *cell = stationTable_->item(i, 4)) {
      const double f = d.candidates.value(i).coverage;
      if (f >= 0)
        cell->setData(kCoverageRole, f);
      cell->setToolTip(cell->text());
    }
  stationTable_->horizontalHeader()->setSortIndicatorShown(stationSort_ != 0);
  if (stationSort_ != 0)
    stationTable_->horizontalHeader()->setSortIndicator(
        stationSort_,
        stationSort_ == 2 ? Qt::AscendingOrder : Qt::DescendingOrder);
  stationTable_->resizeColumnToContents(4);
  for (int i = 0; i < stationTable_->rowCount(); ++i)
    if (stationTable_->item(i, 1)->text() == keepStation) {
      const QSignalBlocker block(stationTable_);
      stationTable_->selectRow(i);
    }
  QStringList hints;
  if (c->stations.isEmpty())
    hints << tr("⚠ No station is ticked: only the Indicators recipes run for "
                "this case. Tick the stations it is studied from.");
  if (d.withoutData > 0)
    hints << tr("⚠ %n ticked station(s) have no waveforms in the study's "
                "folders. Add the folder under Waveforms…, or get the data.",
                nullptr, d.withoutData);
  if (d.outsideSpan > 0)
    hints << tr("⚠ %n ticked station(s) have waveforms, but none in this "
                "case's span: a run on them cannot start. Untick them, or "
                "get their data for the span.",
                nullptr, d.outsideSpan);
  stationHint_->setText(hints.join(QLatin1Char('\n')));
  stationHint_->setVisible(!stationHint_->text().isEmpty());
  zone_->setCurrentIndex(c->zone.kind == study::Zone::Kind::Fault ? 1 : 0);
  radius_->setValue(c->zone.kind == study::Zone::Kind::Fault
                        ? c->zone.bufferKm
                        : c->zone.radiusKm);
  span_->setValue(c->spanDays);
  CaseMapSpec spec;
  spec.selectedId = c->id;
  spec.candidates = candidates_;
  spec.hasData = [&s](const study::StationRef &st) {
    return hasWaveformsOf(s, st);
  };
  map_->setStudy(s, spec);
  updating_ = false;
  updateStationButtons();
  updateEditable();
  updateStatus();
}

QString CasesPage::selectedStation() const {
  const int row = stationTable_->currentRow();
  if (row < 0 || stationTable_->selectedItems().isEmpty() ||
      !stationTable_->item(row, 1))
    return {};
  return stationTable_->item(row, 1)->text();
}

void CasesPage::updateStationButtons() {
  const Case *c = ctx_.study->isOpen()
                      ? ctx_.study->study().findCase(currentId())
                      : nullptr;
  const QString code = selectedStation();
  const study::StationRef *st = nullptr;
  if (c)
    for (const study::StationRef &x : c->stations)
      if (x.code == code)
        st = &x;
  folder_->setEnabled(st != nullptr);
  folderClear_->setEnabled(st && !st->dataDir.isEmpty());
  getWave_->setEnabled(c && !c->stations.isEmpty() && ctx_.nav);
  next_->setEnabled(c && ctx_.nav);
  tickNearest_->setEnabled(c != nullptr);
  untickAll_->setEnabled(c && !c->stations.isEmpty());
  // The next step follows the sidebar: Data (2) while a ticked station has
  // no waveforms, Runs (3) once they all have.
  bool lacking = false;
  if (c)
    for (const study::StationRef &x : c->stations)
      lacking = lacking || !hasWaveformsIn(ctx_.study->study(), x,
                                           c->spanStart(), c->time);
  getWave_->setText(lacking ? tr("Next: get waveforms →")
                            : tr("Get more waveforms…"));
  next_->setText(lacking || !c ? tr("Go on to recipes →")
                               : tr("Next: recipes →"));
  // The next step is the dark button; the other is a plain one.
  ui::setLook(getWave_, lacking ? ui::Look::Dark : ui::Look::Plain);
  ui::setLook(next_, c && !lacking ? ui::Look::Dark : ui::Look::Plain);
}

void CasesPage::updateWaveSummary() {
  if (!ctx_.study->isOpen())
    return;
  const Study &s = ctx_.study->study();
  QString text;
  if (s.waveRoots.isEmpty()) {
    text = tr("No waveform folder yet. Add the folder that holds your "
              "miniSEED files, or download with the Data page.");
  } else {
    const auto index = study::WaveIndex::shared(s.dir);
    int lost = 0;
    for (const study::WaveRoot &r : s.waveRoots)
      if (!QDir(s.resolved(r.path)).exists())
        ++lost;
    text = tr("%n folder(s)", nullptr, int(s.waveRoots.size())) +
           QStringLiteral(" · ") +
           tr("%n station(s) found", nullptr, int(index->stations().size()));
    if (lost > 0)
      text += QStringLiteral(" · ") +
              tr("⚠ %n folder(s) not found (moved?)", nullptr, lost);
    const int skipped = int(index->skipped().size());
    if (skipped > 0)
      text += QStringLiteral(" · ") + tr("%n file(s) skipped", nullptr, skipped);
    if (!scan_->status().isEmpty())
      text += QStringLiteral(" · ") + scan_->status();
    else if (index->pendingCoverage() > 0)
      text += QStringLiteral(" · ") +
              (index->estimatedFiles() == index->pendingCoverage()
                   ? tr("coverage estimated from the file names; not read "
                        "exactly yet")
                   : tr("coverage not read yet"));
  }
  waveSummary_->setText(text);
  scanJob_->setVisible(scan_->running() && ctx_.nav);
}

void CasesPage::showBanner(const QString &text) {
  banner_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border: 1px solid "
                     "%3; border-radius: 6px; padding: 6px 10px; }")
          .arg(ctx_.theme->color(QStringLiteral("surface2")).name(),
               ctx_.theme->color(QStringLiteral("text")).name(),
               // A problem is framed as one; a plain note is not.
               (text.contains(QStringLiteral("⚠"))
                    ? ctx_.theme->statusColor(QStringLiteral("serious"))
                    : ctx_.theme->color(QStringLiteral("accent")))
                   .name()));
  banner_->setText(text);
  banner_->setVisible(!text.isEmpty());
}

void CasesPage::saveCase() {
  if (updating_ || !ctx_.study->isOpen())
    return;
  const QString id = currentId();
  if (id.isEmpty())
    return;
  api::CasesEdit change;
  change.name = name_->text().trimmed();
  QStringList codes;
  for (const study::StationRef &st : tickedStations(stationTable_, candidates_))
    codes << st.code;
  change.stations = codes;
  change.zone = zone_->currentIndex() == 1 ? study::Zone::Kind::Fault
                                           : study::Zone::Kind::Circle;
  change.zoneKm = radius_->value();
  change.spanDays = span_->value();
  if (!withStale(
          [&](bool allow, api::Error *e) {
            return cases().edit(id, change, allow, e);
          },
          tr("Change the case"),
          [this](int n) {
            return tr("This change makes %n finished run(s) of this case "
                      "stale; they would have to be run again. Change it "
                      "anyway?",
                      nullptr, n);
          }))
    showCase(); // put the fields back
}

void CasesPage::addFromCatalog() { addNear({}); }

void CasesPage::addNear(const QStringList &stations) {
  openAddDialog(stations, nullptr);
}

std::function<int(QDialog *)> CasesPage::runDialog = [](QDialog *d) {
  return d->exec();
};

bool CasesPage::openAddDialog(const QStringList &stations,
                              const std::vector<analysis::Event> *events) {
  if (!ctx_.study->isOpen())
    return false;
  try {
    std::unique_ptr<AddFromCatalogDialog> dialog;
    if (events) {
      dialog = std::make_unique<AddFromCatalogDialog>(
          ctx_.study->study(), this, stations, ctx_.settings, events);
    } else {
      // A large catalog takes a moment to read: say so while it does.
      showBanner(tr("Reading the earthquake catalog…"));
      QApplication::setOverrideCursor(Qt::WaitCursor);
      QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
      struct Restore {
        ~Restore() { QApplication::restoreOverrideCursor(); }
      };
      std::unique_ptr<Restore> busy = std::make_unique<Restore>();
      dialog = std::make_unique<AddFromCatalogDialog>(
          ctx_.study->study(), this, stations, ctx_.settings);
      busy.reset();
      showBanner(QString());
    }
    // "Add and keep open" adds through the page while the dialog stays.
    bool added = false;
    dialog->setAdder([this, &added](const QList<Case> &cases) {
      const bool ok = addCases(cases);
      added = added || ok;
      return ok;
    });
    if (runDialog(dialog.get()) != QDialog::Accepted ||
        dialog->results().isEmpty())
      return added;
    return addCases(dialog->results()) || added;
  } catch (const std::exception &e) {
    showBanner(tr("⚠ The earthquake catalog could not be read: %1")
                   .arg(QString::fromUtf8(e.what())));
    return false;
  }
}

bool CasesPage::addEvents(const std::vector<analysis::Event> &events) {
  if (events.empty() || !ctx_.study->isOpen())
    return false;
  if (!editable()) {
    showBanner(tr("⚠ Nothing was added: this study cannot be changed from "
                  "this window."));
    return false;
  }
  return openAddDialog({}, &events);
}

std::vector<analysis::Event>
CasesPage::eventsFromArgs(const QVariantList &list) {
  return api::CasesService::eventsFromArgs(list);
}

void CasesPage::addReference() {
  ReferenceDateDialog dialog(ctx_.study->study(), this);
  if (dialog.exec() != QDialog::Accepted || !dialog.result())
    return;
  api::Error e;
  const QString id = cases().addReference(dialog.draft(), dialog.ticked(), &e);
  if (id.isEmpty()) {
    failed(e);
    return;
  }
  saved();
  selectRows({id});
}

void CasesPage::selectRows(const QStringList &ids) {
  table_->clearSelection();
  for (int row = 0; row < table_->rowCount(); ++row)
    if (ids.contains(table_->item(row, 0)->data(Qt::UserRole).toString())) {
      table_->selectionModel()->select(
          table_->model()->index(row, 0),
          QItemSelectionModel::Select | QItemSelectionModel::Rows);
      table_->scrollToItem(table_->item(row, 0));
    }
}

bool CasesPage::addCases(const QList<Case> &list) {
  if (list.isEmpty() || !ctx_.study->isOpen())
    return false;
  QStringList ids;
  if (!withStale(
          [&](bool allow, api::Error *e) {
            return cases().add(list, allow, &ids, e);
          },
          tr("Replace the cases"),
          [this](int n) {
            return tr("Replacing makes %n finished run(s) of these cases "
                      "stale; they would have to be run again. Replace them "
                      "anyway?",
                      nullptr, n);
          }))
    return false;
  // The new ones selected, the last of them shown.
  selectRows(ids);
  return true;
}

void CasesPage::removeCase() {
  if (!ctx_.study->isOpen())
    return;
  const QStringList ids = selectedIds();
  if (ids.isEmpty())
    return;
  QStringList names;
  const int finished = cases().finishedRuns(ids, &names);
  if (!confirm(this, tr("Remove cases"),
               tr("Remove %1 from the study?").arg(names.join(QStringLiteral(", "))) +
                   QStringLiteral("\n\n") +
                   (finished > 0
                        ? tr("%n finished run(s) of them leave the tables. "
                             "Their folders stay on disk.",
                             nullptr, finished)
                        : tr("Their folders, if any, stay on disk.")) +
                   QLatin1Char(' ') +
                   tr("Until the application is closed, More ▸ Put back "
                      "brings a removed case back with its runs.")))
    return;
  api::Error e;
  if (!cases().remove(ids, &e)) {
    failed(e);
    return;
  }
  saved();
  showBanner(tr("Removed: %1. To bring a case back with its runs: More ▸ "
                "Put back.")
                 .arg(names.join(QStringLiteral(", "))));
}

QStringList CasesPage::removedCases() const {
  QStringList names;
  for (const api::CasesRemoved &r : cases().removed())
    names << r.c.name;
  return names;
}

bool CasesPage::restoreRemoved(int index) {
  if (!ctx_.study->isOpen())
    return false;
  QString id;
  api::Error e;
  if (!cases().restore(index, &id, &e)) {
    if (e.code != QLatin1String("notFound"))
      failed(e);
    return false;
  }
  saved();
  showBanner(QString());
  for (int row = 0; row < table_->rowCount(); ++row)
    if (table_->item(row, 0)->data(Qt::UserRole).toString() == id)
      table_->selectRow(row);
  return true;
}

bool CasesPage::setSpanOf(const QStringList &ids, int days) {
  if (ids.isEmpty() || days < 1 || !ctx_.study->isOpen())
    return false;
  return withStale(
      [&](bool allow, api::Error *e) {
        return cases().setSpan(ids, days, allow, e);
      },
      tr("Change the span"),
      [this](int n) {
        return tr("This change makes %n finished run(s) of the selected "
                  "cases stale; they would have to be run again. Change it "
                  "anyway?",
                  nullptr, n);
      });
}

bool CasesPage::applyStationRule(const QStringList &ids, int n, double km) {
  if (ids.isEmpty() || !ctx_.study->isOpen())
    return false;
  return withStale(
      [&](bool allow, api::Error *e) {
        return cases().applyStationRule(ids, n, km, allow, e);
      },
      tr("Change the stations"),
      [this](int count) {
        return tr("This change makes %n finished run(s) of the selected "
                  "cases stale; they would have to be run again. Change it "
                  "anyway?",
                  nullptr, count);
      });
}

QString CasesPage::duplicateCase(const QString &id) {
  if (!ctx_.study->isOpen() || !ctx_.study->study().findCase(id))
    return {};
  api::Error e;
  const QString newId = cases().duplicate(id, &e);
  if (newId.isEmpty()) {
    failed(e);
    return {};
  }
  saved();
  for (int row = 0; row < table_->rowCount(); ++row)
    if (table_->item(row, 0)->data(Qt::UserRole).toString() == newId)
      table_->selectRow(row);
  return newId;
}

void CasesPage::tickNearest() {
  const QString id = currentId();
  if (id.isEmpty() || !ctx_.study->isOpen())
    return;
  api::Error first;
  if (!cases().tickNearest(id, false, &first) &&
      first.code == QLatin1String("cases.noStationWithData")) {
    showBanner(first.message);
    return;
  }
  if (first.code.isEmpty()) {
    saved();
    return;
  }
  withStale([&](bool allow,
                api::Error *e) { return cases().tickNearest(id, allow, e); },
            tr("Change the case"),
            [this](int n) {
              return tr("This change makes %n finished run(s) of this case "
                        "stale; they would have to be run again. Change it "
                        "anyway?",
                        nullptr, n);
            });
  showCase();
}

void CasesPage::untickAll() {
  {
    const QSignalBlocker block(stationTable_);
    for (int i = 0; i < stationTable_->rowCount(); ++i)
      if (QTableWidgetItem *use = stationTable_->item(i, 0))
        use->setCheckState(Qt::Unchecked);
  }
  saveCase();
}

void CasesPage::fillMenu(QMenu *menu) {
  menu->clear();
  const QStringList ids = selectedIds();
  const int n = int(ids.size());
  QAction *dup = menu->addAction(tr("Duplicate"));
  dup->setEnabled(n == 1);
  connect(dup, &QAction::triggered, this,
          [this, ids] { duplicateCase(ids.value(0)); });
  QAction *span = menu->addAction(tr("Change the span…"));
  span->setEnabled(n > 0);
  connect(span, &QAction::triggered, this, [this, ids] {
    const Case *first = ctx_.study->study().findCase(ids.value(0));
    bool ok = false;
    const int days = QInputDialog::getInt(
        this, tr("Change the span"),
        tr("Days before the event, for the %n selected case(s):", nullptr,
           int(ids.size())),
        first ? first->spanDays : defaults::kSpanDays, 1, 3650, 1, &ok);
    if (ok)
      setSpanOf(ids, days);
  });
  QAction *rule = menu->addAction(tr("Choose the stations by a rule…"));
  rule->setEnabled(n > 0);
  connect(rule, &QAction::triggered, this, [this, ids] {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Choose the stations by a rule"));
    auto *count = new QSpinBox(&dialog);
    count->setRange(0, 20);
    count->setValue(3);
    auto *km = new QDoubleSpinBox(&dialog);
    km->setRange(10, 1000);
    km->setDecimals(0);
    km->setValue(defaults::kStationRadiusKm);
    km->setSuffix(tr(" km"));
    auto *form = new QFormLayout;
    form->addRow(tr("Nearest stations with data in the span"), count);
    form->addRow(tr("Within"), km);
    auto *note = new QLabel(
        tr("Each of the %n selected case(s) gets the stations nearest to "
           "it that have waveforms in its own span; when none has, the "
           "nearest whose data is still to be got. What is ticked now is "
           "replaced.",
           nullptr, int(ids.size())),
        &dialog);
    note->setWordWrap(true);
    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(note);
    layout->addLayout(form);
    layout->addWidget(buttons);
    ui::setHelp(count, tr("How many stations each case gets."));
    ui::setHelp(km, tr("Only stations within this distance of the case's "
                       "epicentre are considered."));
    ui::polishPage(&dialog);
    if (dialog.exec() == QDialog::Accepted)
      applyStationRule(ids, count->value(), km->value());
  });
  QAction *get = menu->addAction(
      tr("Get waveforms for the %n selected case(s)…", nullptr, std::max(n, 1)));
  get->setEnabled(n > 0 && ctx_.nav);
  connect(get, &QAction::triggered, this, [this, ids] { getWaveformsFor(ids); });
  menu->addSeparator();
  QAction *disk = menu->addAction(tr("The study on disk…"));
  connect(disk, &QAction::triggered, this,
          [this] { showStudyOnDisk(ctx_, this); });
  QMenu *back = menu->addMenu(tr("Put back a removed case"));
  const QList<api::CasesRemoved> &removed = cases().removed();
  back->setEnabled(!removed.isEmpty());
  for (int i = 0; i < int(removed.size()); ++i) {
    QAction *a = back->addAction(removed[i].c.name);
    connect(a, &QAction::triggered, this, [this, i] { restoreRemoved(i); });
  }
}

namespace {
// A study folder, or its file: the window opens those, wherever they are
// dropped.
bool isStudy(const QString &path) {
  const QFileInfo fi(path);
  return fi.isDir() ? QFileInfo::exists(QDir(path).filePath(Study::kFileName))
                    : fi.fileName() == Study::kFileName;
}
} // namespace

void CasesPage::dragEnterEvent(QDragEnterEvent *e) {
  e->ignore(); // unless taken below, it is the window's
  if (!e->mimeData()->hasUrls())
    return;
  bool any = false;
  for (const QUrl &u : e->mimeData()->urls()) {
    if (!u.isLocalFile())
      continue;
    if (isStudy(u.toLocalFile()))
      return; // a study: not an input of this one
    any = true;
  }
  if (any && ctx_.study->isOpen())
    e->acceptProposedAction();
}

void CasesPage::dropEvent(QDropEvent *e) {
  QStringList paths;
  for (const QUrl &u : e->mimeData()->urls()) {
    if (!u.isLocalFile())
      continue;
    if (isStudy(u.toLocalFile())) {
      e->ignore();
      return;
    }
    paths << u.toLocalFile();
  }
  if (paths.isEmpty())
    return;
  e->acceptProposedAction();
  handleDrop(paths);
}

void CasesPage::handleDrop(const QStringList &paths) {
  if (!ctx_.study->isOpen())
    return;
  if (!editable()) {
    showBanner(tr("⚠ Nothing was taken: this study cannot be changed from "
                  "this window."));
    return;
  }
  QStringList folders, catalogs, xml, other;
  for (const QString &path : paths) {
    const QFileInfo fi(path);
    const QString name = fi.fileName().toLower();
    if (fi.isDir())
      folders << fi.absoluteFilePath();
    else if (name.endsWith(QLatin1String(".xml")))
      xml << fi.absoluteFilePath();
    else if (name.endsWith(QLatin1String(".csv")) ||
             name.endsWith(QLatin1String(".csv.gz")) ||
             name.endsWith(QLatin1String(".gz")) ||
             name.endsWith(QLatin1String(".txt")))
      catalogs << fi.absoluteFilePath();
    else
      other << fi.fileName();
  }
  QStringList said;
  const auto problem = [this](const api::Error &e) { failed(e); };
  if (!catalogs.isEmpty()) {
    const QString path = catalogs.first();
    const api::CasesCatalogFacts cs = api::CasesService::catalogFacts(
        path, ctx_.study->study().catalogUtcOffsetHours);
    if (!cs.ok || cs.events == 0) {
      said << tr("⚠ %1 could not be read as an earthquake catalog (an AFAD "
                 "export as CSV, plain or .gz).")
                  .arg(QFileInfo(path).fileName());
    } else if (confirm(this, tr("Earthquake catalog"),
                       tr("Use %1 as this study's earthquake catalog?")
                               .arg(QFileInfo(path).fileName()) +
                           QStringLiteral("\n\n") +
                           tr("%1 events, %2 to %3, magnitudes from about %4.")
                               .arg(cs.events)
                               .arg(cs.first.toString(Qt::ISODate),
                                    cs.last.toString(Qt::ISODate))
                               .arg(cs.floor, 0, 'f', 1) +
                           (cs.sparse
                                ? QLatin1Char(' ') +
                                      tr("That is sparse: enough to choose "
                                         "cases, not for the indicators or the "
                                         "calibration of the features.")
                                : QString()))) {
      api::Error e;
      if (cases().setCatalog(path, &e)) {
        saved();
        said << tr("The catalog is now %1.").arg(QFileInfo(path).fileName());
      } else {
        problem(e);
      }
    }
  }
  if (!folders.isEmpty() &&
      confirm(this, tr("Waveform folders"),
              tr("Add %n folder(s) to this study's waveform folders? They "
                 "are then read for the stations and days they hold.",
                 nullptr, int(folders.size())) +
                  QStringLiteral("\n\n") + folders.join(QLatin1Char('\n')))) {
    Study::RootsAdded added;
    api::Error e;
    if (cases().addWaveRoots(folders, &added, &e)) {
      saved();
      said << (added.added.isEmpty()
                   ? tr("The study already lists those folders.")
                   : tr("%n waveform folder(s) added; they are being read.",
                        nullptr, int(added.added.size())));
    } else {
      problem(e);
    }
  }
  for (const QString &path : std::as_const(xml)) {
    QList<study::ExtraStation> read;
    try {
      read = study::readStationXml(path);
    } catch (const std::exception &e) {
      said << QStringLiteral("⚠ ") + QString::fromUtf8(e.what());
      continue;
    }
    if (read.isEmpty()) {
      said << tr("⚠ %1 names no station with coordinates.")
                  .arg(QFileInfo(path).fileName());
      continue;
    }
    if (!confirm(this, tr("Station coordinates"),
                 tr("Take the coordinates of the %n station(s) in %1 into "
                    "this study? Stations the built-in list does not have "
                    "can then be ticked for a case.",
                    nullptr, int(read.size()))
                     .arg(QFileInfo(path).fileName())))
      continue;
    int taken = 0, count = 0;
    api::Error e;
    if (cases().addStationXml(path, false, &taken, &count, &e)) {
      saved();
      said << tr("%n station(s) now have coordinates from %1.", nullptr,
                 int(read.size()))
                  .arg(QFileInfo(path).fileName());
    } else {
      problem(e);
    }
  }
  if (!other.isEmpty())
    said << tr("⚠ Not used: %1. A catalog is a .csv or .gz file, station "
               "coordinates a StationXML (.xml) file, waveforms a folder.")
                .arg(other.join(QStringLiteral(", ")));
  showBanner(said.join(QLatin1Char(' ')));
}

void CasesPage::chooseCatalog() {
  const QString path = ui::pickFile(
      this, ctx_.settings, QStringLiteral("cases/catalog"),
      tr("Earthquake catalog"), tr("AFAD catalog (*.csv *.gz);;All files (*)"),
      ctx_.study->study().dir);
  if (path.isEmpty())
    return;
  api::Error e;
  if (cases().setCatalog(path, &e))
    saved();
  else
    failed(e);
}

void CasesPage::offsetChosen(int index) {
  const Study &now = ctx_.study->study();
  double hours = catalogTime_->itemData(index).toDouble();
  if (!catalogTime_->itemData(index).isValid()) {
    bool ok = false;
    hours = QInputDialog::getDouble(
        this, tr("Catalog time"),
        tr("Hours the catalog's times are ahead of UTC:"),
        now.catalogUtcOffsetHours, -12.0, 14.0, 1, &ok);
    if (!ok) {
      refresh();
      return;
    }
  }
  if (hours == now.catalogUtcOffsetHours) {
    refresh();
    return;
  }
  int lost = 0;
  api::Error e;
  bool ok = cases().setUtcOffset(hours, false, &lost, &e);
  if (!ok && e.code == QLatin1String("cases.inputs.shiftsCases")) {
    // With cases in the study, their times were read with the old offset:
    // they are taken from the catalog again so they stay the same events.
    const int quakes = e.details.value(QStringLiteral("cases")).toInt();
    const double shift = e.details.value(QStringLiteral("hours")).toDouble();
    if (!confirm(this, tr("Catalog time"),
                 tr("The times of the %n earthquake case(s) were read from "
                    "the catalog with the old setting. They are read again "
                    "with the new one, which moves them by %1 hours and "
                    "makes their finished runs stale. Change it?",
                    nullptr, quakes)
                     .arg(shift))) {
      refresh();
      return;
    }
    e = {};
    ok = cases().setUtcOffset(hours, true, &lost, &e);
  }
  if (!ok) {
    failed(e);
    return;
  }
  saved();
  if (lost > 0)
    showBanner(tr("⚠ %n earthquake case(s) were not found in the catalog "
                  "at the shifted time and keep the time they had. Check "
                  "them against the catalog.",
                  nullptr, lost));
}

void CasesPage::openWaveforms() {
  WaveformsDialog dialog(ctx_, this);
  dialog.exec();
  updateWaveSummary();
  showCase();
  // "Find earthquakes near these…": on to picking a case near the stations
  // that were selected there.
  if (!dialog.findNear().isEmpty())
    addNear(dialog.findNear());
}

void CasesPage::openSetup() {
  StudySetupDialog dialog(ctx_.api, this);
  dialog.exec();
}

void CasesPage::getCatalog() {
  CatalogFetchDialog dialog(ctx_.study->study(), this);
  if (dialog.exec() != QDialog::Accepted)
    return;
  QPointer<CasesPage> self(this);
  if (startCatalogFetch(ctx_, dialog.query(), dialog.serviceId(),
                        [self](bool ok, const QString &text, const QString &) {
                          if (self)
                            self->showBanner((ok ? QString()
                                                 : QStringLiteral("⚠ ")) +
                                             text);
                        }))
    showBanner(tr("Downloading the catalog; progress is in the Jobs panel."));
}

void CasesPage::updateBuiltIn() {
  api::Error e;
  Job *job = cases().refreshBuiltIn(&e);
  if (!job) {
    failed(e);
    return;
  }
  refreshJob_ = job->id();
  catalogUpdate_->setEnabled(false);
}

void CasesPage::chooseStationFolder() {
  const QString id = currentId();
  const QString code = selectedStation();
  if (id.isEmpty() || code.isEmpty())
    return;
  const QString path = ui::pickFolder(
      this, ctx_.settings, QStringLiteral("cases/stationFolder"),
      tr("Folder with the waveforms of %1").arg(code),
      ctx_.study->study().dir);
  if (path.isEmpty())
    return;
  api::Error e;
  if (cases().setStationFolder(id, code, path, &e))
    saved();
  else
    failed(e);
}

void CasesPage::clearStationFolder() {
  const QString id = currentId();
  const QString code = selectedStation();
  if (id.isEmpty() || code.isEmpty())
    return;
  api::Error e;
  if (cases().setStationFolder(id, code, QString(), &e))
    saved();
  else
    failed(e);
}

void CasesPage::getWaveforms() {
  const QString id = currentId();
  if (id.isEmpty() || !ctx_.nav)
    return;
  getWaveformsFor({id});
}

void CasesPage::getWaveformsFor(const QStringList &ids) {
  if (!ctx_.nav || !ctx_.study->isOpen())
    return;
  // What the Data page needs to plan the downloads: see DEVELOPING.
  api::Error e;
  const QJsonObject args = cases().waveformRequest(ids, &e);
  if (args.isEmpty()) {
    if (e.code == QLatin1String("cases.noStations"))
      showBanner(e.message);
    return;
  }
  ctx_.nav->show(QStringLiteral("tdvms"), argOf(args).toMap());
}

} // namespace skg
