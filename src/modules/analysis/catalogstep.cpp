#include "modules/analysis/catalogstep.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QStyle>
#include <QTableView>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <iterator>

#include "analysis/catalogshelf.h"
#include "cbi/magnitudes.h"
#include "core/card.h"
#include "core/defaults.h"
#include "core/stepstrip.h"
#include "core/ui.h"
#include "study/catalogs.h"
#include "study/store.h"
#include "studyui/contextbar.h"
#include "studyui/studyinputs.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"

namespace skg {

namespace {
QString key(const char *name) {
  return QStringLiteral("analysis/") + QLatin1String(name);
}
const QDate kAnyDate(1900, 1, 1);

using Zone = cbi::CatalogSelection::Zone;
// The order of the "Events" choice.
const Zone kZones[] = {Zone::None, Zone::Eafz,   Zone::GeoJson,
                       Zone::Circle, Zone::Rect, Zone::Polygon};
constexpr int kLastZone = int(std::size(kZones)) - 1;
constexpr int kPolygonZone = 5;

QFrame *optionFrame(QWidget *parent) {
  auto *f = new QFrame(parent);
  f->setObjectName(QStringLiteral("sourceOption"));
  f->setAttribute(Qt::WA_StyledBackground, true);
  return f;
}

void setOn(QFrame *f, bool on) {
  if (f->property("on").toBool() == on)
    return;
  f->setProperty("on", on);
  f->style()->unpolish(f);
  f->style()->polish(f);
}

QWidget *row(QWidget *parent, std::initializer_list<QWidget *> widgets) {
  auto *w = new QWidget(parent);
  auto *l = new QHBoxLayout(w);
  l->setContentsMargins(0, 0, 0, 0);
  for (QWidget *x : widgets)
    l->addWidget(x, qobject_cast<QLineEdit *>(x) ? 1 : 0);
  return w;
}

QDoubleSpinBox *dspin(QWidget *parent, double lo, double hi, double step,
                      int decimals) {
  auto *s = new QDoubleSpinBox(parent);
  s->setRange(lo, hi);
  s->setSingleStep(step);
  s->setDecimals(decimals);
  return s;
}

QString utc(double epoch, const char *format) {
  return QDateTime::fromSecsSinceEpoch(qint64(epoch), QTimeZone::UTC)
      .toString(QLatin1String(format));
}
} // namespace

// ---- the table ----

CatalogEventsModel::CatalogEventsModel(QObject *parent)
    : QAbstractTableModel(parent) {}

void CatalogEventsModel::setEvents(std::vector<analysis::Event> events) {
  beginResetModel();
  events_ = std::move(events);
  endResetModel();
}

int CatalogEventsModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : int(events_.size());
}

int CatalogEventsModel::columnCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : ColumnCount;
}

QVariant CatalogEventsModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid())
    return {};
  const analysis::Event &e = events_[size_t(index.row())];
  if (role == Qt::TextAlignmentRole)
    return int(index.column() == Place ? Qt::AlignLeft | Qt::AlignVCenter
                                       : Qt::AlignRight | Qt::AlignVCenter);
  if (role == Qt::UserRole) // for sorting
    switch (index.column()) {
    case Time:
      return e.epoch;
    case Lat:
      return e.lat;
    case Lon:
      return e.lon;
    case Depth:
      return e.depthKm;
    case Mag:
      return e.mag;
    default:
      return e.place;
    }
  if (role != Qt::DisplayRole)
    return {};
  switch (index.column()) {
  case Time:
    return utc(e.epoch, "yyyy-MM-dd HH:mm");
  case Lat:
    return QString::number(e.lat, 'f', 3);
  case Lon:
    return QString::number(e.lon, 'f', 3);
  case Depth:
    return QString::number(e.depthKm, 'f', 1);
  case Mag:
    return QString::number(e.mag, 'f', 1);
  case Place:
    return e.place;
  }
  return {};
}

QVariant CatalogEventsModel::headerData(int section, Qt::Orientation o,
                                        int role) const {
  if (o != Qt::Horizontal || role != Qt::DisplayRole)
    return {};
  switch (section) {
  case Time:
    return tr("Origin time (UTC)");
  case Lat:
    return tr("Latitude");
  case Lon:
    return tr("Longitude");
  case Depth:
    return tr("Depth (km)");
  case Mag:
    return tr("M");
  case Place:
    return tr("Place");
  }
  return {};
}

// ---- the step ----

CatalogStep::CatalogStep(AppContext ctx, AnalysisShared *shared,
                         QWidget *parent)
    : QWidget(parent), ctx_(ctx),
      shared_(shared ? shared : new AnalysisShared(ctx, this)) {
  setObjectName(QStringLiteral("catalogStep"));
  strip_ = new StepStrip(this);
  toIndicators_ = strip_->addButton(QString(), ui::Look::Outline);
  toIndicators_->setObjectName(QStringLiteral("toIndicators"));
  toRegions_ = strip_->addButton(QString(), ui::Look::Dark);
  toRegions_->setObjectName(QStringLiteral("toRegions"));

  // ---- settings card ----
  settingsCard_ = new Card(this);
  settingsCard_->setIcon(QStringLiteral("settings"));
  studyBar_ = new StudyInputsBar(ctx_.study, ctx_.settings, key("useStudy"),
                                 StudyInputsBar::Needs::Case, QString(),
                                 settingsCard_);
  studyBar_->setPickersVisible(false);
  follow_ = new QLabel(settingsCard_);
  follow_->setObjectName(QStringLiteral("cardText"));
  follow_->setWordWrap(true);

  sources_ = new QWidget(settingsCard_);
  auto *sl = new QVBoxLayout(sources_);
  sl->setContentsMargins(0, 0, 0, 0);
  sl->setSpacing(8);
  sourceHeading_ = new QLabel(sources_);
  sourceHeading_->setObjectName(QStringLiteral("sectionHeading"));
  sl->addWidget(sourceHeading_);
  const auto option = [this, sl](QFrame *&frame, QRadioButton *&radio,
                                 QLabel *&desc) {
    frame = optionFrame(sources_);
    auto *l = new QVBoxLayout(frame);
    l->setContentsMargins(12, 10, 12, 10);
    l->setSpacing(3);
    radio = new QRadioButton(frame);
    desc = new QLabel(frame);
    desc->setObjectName(QStringLiteral("optionText"));
    desc->setWordWrap(true);
    l->addWidget(radio);
    l->addWidget(desc);
    sl->addWidget(frame);
    return l;
  };
  option(optStudy_, srcStudy_, descStudy_);
  option(optBuiltIn_, srcBuiltIn_, descBuiltIn_);
  QVBoxLayout *fileLayout = option(optFile_, srcFile_, descFile_);
  srcStudy_->setObjectName(QStringLiteral("sourceStudy"));
  srcBuiltIn_->setObjectName(QStringLiteral("sourceBuiltIn"));
  srcFile_->setObjectName(QStringLiteral("sourceFile"));
  file_ = new QLineEdit(optFile_);
  file_->setObjectName(QStringLiteral("catalogFile"));
  fileBrowse_ = new QPushButton(QStringLiteral("…"), optFile_);
  ui::setCompact(fileBrowse_);
  fileLayout->addWidget(row(optFile_, {file_, fileBrowse_}));
  QVBoxLayout *shelfLayout = option(optShelf_, srcShelf_, descShelf_);
  srcShelf_->setObjectName(QStringLiteral("sourceShelf"));
  shelf_ = new QComboBox(optShelf_);
  shelf_->setObjectName(QStringLiteral("catalogShelf"));
  shelf_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  shelf_->setMinimumContentsLength(12);
  shelfAdd_ = new QPushButton(optShelf_);
  shelfAdd_->setObjectName(QStringLiteral("addCatalog"));
  shelfLayout->addWidget(shelf_);
  shelfLayout->addWidget(shelfAdd_, 0, Qt::AlignLeft);
  // The options sit in frames of their own, so one group keeps one chosen.
  auto *sourceGroup = new QButtonGroup(this);
  for (QRadioButton *r : {srcStudy_, srcBuiltIn_, srcFile_, srcShelf_})
    sourceGroup->addButton(r);
  fillShelf();

  tz_ = new QComboBox(settingsCard_);
  tz_->addItem(QString(), 0.0);
  tz_->addItem(QString(), 3.0);
  from_ = new QDateEdit(settingsCard_);
  to_ = new QDateEdit(settingsCard_);
  for (QDateEdit *d : {from_, to_}) {
    d->setCalendarPopup(true);
    d->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    d->setMinimumDate(kAnyDate);
  }
  minMag_ = dspin(settingsCard_, 0, 9, 0.1, 1);
  maxDepth_ = dspin(settingsCard_, 0, 1000, 5, 0);
  zone_ = new QComboBox(settingsCard_);
  zone_->setObjectName(QStringLiteral("catalogZone"));
  for (int i = 0; i <= kLastZone; ++i)
    zone_->addItem(QString());
  zoneFile_ = new QLineEdit(settingsCard_);
  zoneBrowse_ = new QPushButton(QStringLiteral("…"), settingsCard_);
  ui::setCompact(zoneBrowse_);
  zoneFileRow_ = row(settingsCard_, {zoneFile_, zoneBrowse_});
  strands_ = new QLineEdit(settingsCard_);
  buffer_ = dspin(settingsCard_, 0, 1000, 5, 0);
  lat_ = dspin(settingsCard_, -90, 90, 0.1, 3);
  lon_ = dspin(settingsCard_, -180, 180, 0.1, 3);
  radius_ = dspin(settingsCard_, 1, 5000, 10, 0);
  circleRow_ = row(settingsCard_, {lat_, lon_, radius_});
  latMin_ = dspin(settingsCard_, -90, 90, 0.1, 2);
  latMax_ = dspin(settingsCard_, -90, 90, 0.1, 2);
  lonMin_ = dspin(settingsCard_, -180, 180, 0.1, 2);
  lonMax_ = dspin(settingsCard_, -180, 180, 0.1, 2);
  for (QDoubleSpinBox *b : {latMin_, latMax_, lonMin_, lonMax_})
    b->setObjectName(QStringLiteral("areaBound"));
  onMap_ = new QPushButton(settingsCard_);
  onMap_->setObjectName(QStringLiteral("areaOnMap"));
  areaRow_ = new QWidget(settingsCard_);
  {
    auto *g = new QGridLayout(areaRow_);
    g->setContentsMargins(0, 0, 0, 0);
    g->addWidget(latMin_, 0, 0);
    g->addWidget(latMax_, 0, 1);
    g->addWidget(lonMin_, 1, 0);
    g->addWidget(lonMax_, 1, 1);
    g->addWidget(onMap_, 2, 0, 1, 2, Qt::AlignLeft);
  }
  polyText_ = new QLabel(settingsCard_);
  polyText_->setObjectName(QStringLiteral("cardText"));
  polyText_->setWordWrap(true);
  polyMap_ = new QPushButton(settingsCard_);
  polyMap_->setObjectName(QStringLiteral("polygonOnMap"));
  polyRow_ = new QWidget(settingsCard_);
  {
    auto *l = new QVBoxLayout(polyRow_);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(polyText_);
    l->addWidget(polyMap_, 0, Qt::AlignLeft);
  }
  decluster_ = new QCheckBox(settingsCard_);
  homogenize_ = new QCheckBox(settingsCard_);
  apply_ = new QPushButton(settingsCard_);
  apply_->setObjectName(QStringLiteral("applyCatalog"));
  ui::setPrimary(apply_);
  status_ = new QLabel(settingsCard_);
  status_->setObjectName(QStringLiteral("cardText"));
  status_->setWordWrap(true);

  form_ = new QFormLayout;
  form_->setRowWrapPolicy(QFormLayout::WrapLongRows);
  form_->addRow(new QLabel(this), tz_);
  form_->addRow(new QLabel(this), from_);
  form_->addRow(new QLabel(this), to_);
  form_->addRow(new QLabel(this), minMag_);
  form_->addRow(new QLabel(this), maxDepth_);
  form_->addRow(new QLabel(this), zone_);
  form_->addRow(new QLabel(this), zoneFileRow_);
  form_->addRow(new QLabel(this), strands_);
  form_->addRow(new QLabel(this), buffer_);
  form_->addRow(new QLabel(this), circleRow_);
  form_->addRow(new QLabel(this), areaRow_);
  form_->addRow(new QLabel(this), polyRow_);
  QVBoxLayout *b = settingsCard_->body();
  b->addWidget(studyBar_);
  b->addWidget(follow_);
  b->addWidget(sources_);
  b->addLayout(form_);
  b->addWidget(decluster_);
  b->addWidget(homogenize_);
  b->addWidget(apply_);
  b->addWidget(status_);
  b->addStretch(1);
  auto *settingsScroll = new QScrollArea(this);
  {
    // A holder between the scroll area and the card: the style sheet makes
    // a scroll area's own widget transparent.
    auto *holder = new QWidget(settingsScroll);
    auto *hl = new QVBoxLayout(holder);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->addWidget(settingsCard_);
    settingsScroll->setWidget(holder);
  }
  settingsScroll->setWidgetResizable(true);
  settingsScroll->setFrameShape(QFrame::NoFrame);
  settingsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  settingsScroll->setMinimumWidth(360);
  settingsScroll->setMaximumWidth(460);

  // ---- results card ----
  resultsCard_ = new Card(this);
  resultsCard_->setIcon(QStringLiteral("catalog"));
  showMap_ = new QPushButton(resultsCard_);
  showMap_->setObjectName(QStringLiteral("showOnMap"));
  saveCsv_ = new QPushButton(resultsCard_);
  resultsCard_->addAction(showMap_);
  resultsCard_->addAction(saveCsv_);
  auto *tiles = new QHBoxLayout;
  tiles->setSpacing(12);
  for (int i = 0; i < 3; ++i) {
    auto *tile = new QFrame(resultsCard_);
    tile->setObjectName(QStringLiteral("summaryTile"));
    auto *l = new QVBoxLayout(tile);
    l->setContentsMargins(14, 12, 14, 12);
    l->setSpacing(2);
    tileCaption_[i] = new QLabel(tile);
    tileCaption_[i]->setObjectName(QStringLiteral("summaryCaption"));
    tileValue_[i] = new QLabel(tile);
    tileValue_[i]->setObjectName(QStringLiteral("summaryValue"));
    l->addWidget(tileCaption_[i]);
    l->addWidget(tileValue_[i]);
    tiles->addWidget(tile, 1);
  }
  tileValue_[0]->setObjectName(QStringLiteral("summaryCount"));
  coverage_ = new QFrame(resultsCard_);
  coverage_->setObjectName(QStringLiteral("warnNote"));
  coverage_->setAttribute(Qt::WA_StyledBackground, true);
  {
    auto *l = new QVBoxLayout(coverage_);
    l->setContentsMargins(12, 10, 12, 10);
    coverageText_ = new QLabel(coverage_);
    coverageText_->setObjectName(QStringLiteral("coverageWarning"));
    coverageText_->setWordWrap(true);
    l->addWidget(coverageText_);
  }
  coverage_->hide();
  sparse_ = new QFrame(resultsCard_);
  sparse_->setObjectName(QStringLiteral("warnNote"));
  sparse_->setAttribute(Qt::WA_StyledBackground, true);
  {
    auto *l = new QVBoxLayout(sparse_);
    l->setContentsMargins(12, 10, 12, 10);
    sparseText_ = new QLabel(sparse_);
    sparseText_->setObjectName(QStringLiteral("sparseWarning"));
    sparseText_->setWordWrap(true);
    l->addWidget(sparseText_);
  }
  model_ = new CatalogEventsModel(this);
  sorted_ = new QSortFilterProxyModel(this);
  sorted_->setSourceModel(model_);
  sorted_->setSortRole(Qt::UserRole);
  table_ = new QTableView(resultsCard_);
  table_->setObjectName(QStringLiteral("catalogEvents"));
  table_->setModel(sorted_);
  table_->setSortingEnabled(true);
  table_->sortByColumn(CatalogEventsModel::Mag, Qt::DescendingOrder);
  table_->verticalHeader()->hide();
  table_->verticalHeader()->setDefaultSectionSize(28);
  table_->horizontalHeader()->setStretchLastSection(true);
  {
    // Widths from the text they hold: measuring a hundred thousand rows
    // would stall the page.
    const QFontMetrics fm(table_->font());
    const int pad = 30;
    table_->setColumnWidth(CatalogEventsModel::Time,
                           fm.horizontalAdvance(QStringLiteral(
                               "0000-00-00 00:00")) + pad);
    for (int c : {int(CatalogEventsModel::Lat), int(CatalogEventsModel::Lon),
                  int(CatalogEventsModel::Depth)})
      table_->setColumnWidth(
          c, fm.horizontalAdvance(QStringLiteral("Longitude (km)")) + pad);
    table_->setColumnWidth(CatalogEventsModel::Mag,
                           fm.horizontalAdvance(QStringLiteral("M 0.0")) +
                               pad + 10);
  }
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setMinimumHeight(220);
  note_ = new QLabel(resultsCard_);
  note_->setObjectName(QStringLiteral("cardText"));
  note_->setWordWrap(true);
  QVBoxLayout *rb = resultsCard_->body();
  rb->addLayout(tiles);
  rb->addWidget(coverage_);
  rb->addWidget(sparse_);
  rb->addWidget(table_, 1);
  rb->addWidget(note_);

  auto *cards = new QHBoxLayout;
  cards->setSpacing(20);
  cards->addWidget(settingsScroll);
  cards->addWidget(resultsCard_, 1);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(16);
  layout->addWidget(strip_);
  layout->addLayout(cards, 1);

  // ---- behaviour ----
  for (QRadioButton *r : {srcStudy_, srcBuiltIn_, srcFile_, srcShelf_})
    connect(r, &QRadioButton::toggled, this, [this](bool on) {
      if (!on)
        return;
      updateControls();
      pushCatalog();
    });
  connect(fileBrowse_, &QPushButton::clicked, this, [this] {
    const QString p = ui::pickFile(
        this, ctx_.settings, QStringLiteral("analysis/catalog"),
        tr("Choose the earthquake catalog"),
        tr("Catalogs (*.csv *.csv.gz);;All files (*)"),
        QFileInfo(file_->text()).absolutePath());
    if (p.isEmpty())
      return;
    file_->setText(p);
    srcFile_->setChecked(true);
    pushCatalog();
  });
  connect(file_, &QLineEdit::editingFinished, this, &CatalogStep::pushCatalog);
  connect(shelf_, &QComboBox::currentIndexChanged, this, [this] {
    if (srcShelf_->isChecked())
      pushCatalog();
  });
  connect(shelfAdd_, &QPushButton::clicked, this, [this] {
    const QString p = ui::pickFile(
        this, ctx_.settings, QStringLiteral("analysis/addCatalog"),
        tr("Add a downloaded catalog"),
        tr("Catalogs (*.csv *.csv.gz *.txt);;All files (*)"));
    if (!p.isEmpty())
      addCatalog(p);
  });
  connect(tz_, &QComboBox::currentIndexChanged, this,
          &CatalogStep::pushCatalog);
  connect(zone_, &QComboBox::currentIndexChanged, this,
          &CatalogStep::updateControls);
  connect(zoneBrowse_, &QPushButton::clicked, this, [this] {
    const QString p = ui::pickFile(
        this, ctx_.settings, QStringLiteral("analysis/zone"), QString(),
        tr("GeoJSON (*.geojson *.json);;All files (*)"));
    if (!p.isEmpty())
      zoneFile_->setText(p);
  });
  connect(onMap_, &QPushButton::clicked, this, [this] {
    if (!ctx_.nav)
      return;
    const CatalogFilter f = filter();
    QVariantMap args;
    if (f.selection.zone == Zone::Rect)
      args.insert(QStringLiteral("area"),
                  QVariantList{f.selection.latMin, f.selection.latMax,
                               f.selection.lonMin, f.selection.lonMax});
    else if (f.selection.zone == Zone::Circle)
      args.insert(QStringLiteral("circle"),
                  QVariantList{f.selection.centerLat, f.selection.centerLon,
                               f.selection.radiusKm});
    else if (f.selection.zone == Zone::Polygon &&
             !f.selection.polygons.empty()) {
      args.insert(QStringLiteral("polygons"),
                  cbi::polygonsToArgs(f.selection.polygons));
      args.insert(QStringLiteral("areaName"), f.selection.areaName);
    }
    ctx_.nav->show(QStringLiteral("map"), args);
  });
  connect(polyMap_, &QPushButton::clicked, onMap_, &QPushButton::click);
  connect(showMap_, &QPushButton::clicked, onMap_, &QPushButton::click);
  connect(apply_, &QPushButton::clicked, this, &CatalogStep::apply);
  connect(saveCsv_, &QPushButton::clicked, this, &CatalogStep::exportCsv);
  connect(toRegions_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("analysis.regions"));
  });
  connect(toIndicators_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("indicators"), indicatorsArgs());
  });
  connect(shared_, &AnalysisShared::catalogChanged, this, [this] {
    updateControls();
    showStatus();
  });
  connect(shared_, &AnalysisShared::selectionChanged, this,
          &CatalogStep::showSelection);
  connect(shared_, &AnalysisShared::messageChanged, this, [this] {
    status_->setText(shared_->message());
    status_->setProperty("warning", shared_->messageIsWarning());
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
  });
  connect(studyBar_, &StudyInputsBar::inputsChanged, this,
          &CatalogStep::applyStudyInputs);
  connect(shared_, &AnalysisShared::catalogRequested, this,
          &CatalogStep::pushCatalog);
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if (id != QLatin1String("analysis.catalog") &&
                  id != QLatin1String("analysis"))
                return;
              // The Density maps step asks for the selection when shown.
              if (args.value(QStringLiteral("reply")).toString() ==
                  QLatin1String("density")) {
                QVariantMap a = densityArgs();
                a.insert(kNavShow, false);
                ctx_.nav->show(QStringLiteral("density"), a);
                return;
              }
              const QVariantList a = args.value(QStringLiteral("area")).toList();
              const QVariantList c =
                  args.value(QStringLiteral("circle")).toList();
              const std::vector<QPolygonF> rings =
                  cbi::polygonsFromArgs(args.value(QStringLiteral("polygons")));
              if (a.size() == 4)
                setArea(a[0].toDouble(), a[1].toDouble(), a[2].toDouble(),
                        a[3].toDouble());
              else if (c.size() == 3)
                setCircle(c[0].toDouble(), c[1].toDouble(), c[2].toDouble());
              else if (!rings.empty())
                setPolygons(rings,
                            args.value(QStringLiteral("areaName")).toString());
            });

  loadSettings();
  retranslate();
  applyStudyInputs();
  updateControls();
  showSelection();
}

void CatalogStep::loadSettings() {
  QSettings *s = ctx_.settings;
  if (!s)
    return;
  const QSignalBlocker b1(srcFile_), b2(srcBuiltIn_), b3(srcStudy_),
      b4(tz_), b5(zone_), b6(srcShelf_), b7(shelf_);
  const auto src = CatalogSource(std::clamp(
      s->value(key("catalogSource"), int(CatalogSource::File)).toInt(), 0, 2));
  (src == CatalogSource::BuiltIn ? srcBuiltIn_
   : src == CatalogSource::Study ? srcStudy_
                                 : srcFile_)
      ->setChecked(true);
  file_->setText(s->value(key("catalog")).toString());
  const int shelfAt = shelf_->findData(s->value(key("shelfCatalog")).toString());
  if (shelfAt >= 0)
    shelf_->setCurrentIndex(shelfAt);
  if (src == CatalogSource::File && s->value(key("catalogFromShelf")).toBool() &&
      shelf_->count() > 0)
    srcShelf_->setChecked(true);
  tz_->setCurrentIndex(
      std::max(0, tz_->findData(s->value(key("catalogTz"), 0.0).toDouble())));
  from_->setDate(s->value(key("filter/from"), kAnyDate).toDate());
  to_->setDate(s->value(key("filter/to"), kAnyDate).toDate());
  minMag_->setValue(s->value(key("filter/minMag"), 0.0).toDouble());
  maxDepth_->setValue(s->value(key("filter/maxDepth"), 0.0).toDouble());
  polygons_ = cbi::polygonsFromArgs(s->value(key("filter/polygons")));
  areaName_ = s->value(key("filter/areaName")).toString();
  {
    // A polygon zone without its rings (an older or edited file): the
    // whole catalog rather than a selection that keeps nothing.
    const int z = std::clamp(s->value(key("filter/zone"), 0).toInt(), 0,
                             kLastZone);
    zone_->setCurrentIndex(z == kPolygonZone && polygons_.empty() ? 0 : z);
  }
  zoneFile_->setText(s->value(key("filter/zoneFile")).toString());
  strands_->setText(s->value(key("filter/strands")).toString());
  buffer_->setValue(
      s->value(key("filter/bufferKm"), defaults::kFaultBufferKm).toDouble());
  lat_->setValue(s->value(key("filter/lat"), defaults::kCentreLat).toDouble());
  lon_->setValue(s->value(key("filter/lon"), defaults::kCentreLon).toDouble());
  radius_->setValue(
      s->value(key("filter/radiusKm"), defaults::kZoneRadiusKm).toDouble());
  latMin_->setValue(s->value(key("filter/latMin"), 36.0).toDouble());
  latMax_->setValue(s->value(key("filter/latMax"), 40.0).toDouble());
  lonMin_->setValue(s->value(key("filter/lonMin"), 36.0).toDouble());
  lonMax_->setValue(s->value(key("filter/lonMax"), 41.0).toDouble());
  decluster_->setChecked(s->value(key("filter/decluster"), false).toBool());
  homogenize_->setChecked(s->value(key("filter/homogenize"), false).toBool());
}

void CatalogStep::saveSettings() {
  QSettings *s = ctx_.settings;
  if (!s)
    return;
  // What the study decides is not the user's own choice: kept apart.
  if (!studyBar_->active()) {
    s->setValue(key("catalogSource"), int(source()));
    s->setValue(key("catalog"), file_->text().trimmed());
    s->setValue(key("catalogFromShelf"), srcShelf_->isChecked());
    s->setValue(key("shelfCatalog"), shelf_->currentData().toString());
    s->setValue(key("catalogTz"), tz_->currentData().toDouble());
  }
  s->setValue(key("filter/from"), from_->date());
  s->setValue(key("filter/to"), to_->date());
  s->setValue(key("filter/minMag"), minMag_->value());
  s->setValue(key("filter/maxDepth"), maxDepth_->value());
  s->setValue(key("filter/zone"), zone_->currentIndex());
  s->setValue(key("filter/zoneFile"), zoneFile_->text());
  s->setValue(key("filter/strands"), strands_->text());
  s->setValue(key("filter/bufferKm"), buffer_->value());
  s->setValue(key("filter/lat"), lat_->value());
  s->setValue(key("filter/lon"), lon_->value());
  s->setValue(key("filter/radiusKm"), radius_->value());
  s->setValue(key("filter/latMin"), latMin_->value());
  s->setValue(key("filter/latMax"), latMax_->value());
  s->setValue(key("filter/lonMin"), lonMin_->value());
  s->setValue(key("filter/lonMax"), lonMax_->value());
  s->setValue(key("filter/polygons"),
              QString::fromUtf8(
                  QJsonDocument(QJsonArray::fromVariantList(
                                    cbi::polygonsToArgs(polygons_)))
                      .toJson(QJsonDocument::Compact)));
  s->setValue(key("filter/areaName"), areaName_);
  s->setValue(key("filter/decluster"), decluster_->isChecked());
  s->setValue(key("filter/homogenize"), homogenize_->isChecked());
}

CatalogSource CatalogStep::source() const {
  if (studyBar_->active()) {
    const study::Study *s = studyBar_->study();
    return s && !s->catalog.isEmpty() ? CatalogSource::Study
                                      : CatalogSource::BuiltIn;
  }
  if (srcBuiltIn_->isChecked())
    return CatalogSource::BuiltIn;
  if (srcStudy_->isChecked() && ctx_.study && ctx_.study->isOpen() &&
      !ctx_.study->study().catalog.isEmpty())
    return CatalogSource::Study;
  return CatalogSource::File;
}

QString CatalogStep::chosenFile() const {
  if (srcShelf_->isChecked()) {
    const analysis::CatalogShelf shelf;
    if (const auto e = shelf.entry(shelf_->currentData().toString()))
      return e->path;
    return QString();
  }
  return file_->text().trimmed();
}

void CatalogStep::fillShelf(const QString &select) {
  const QString keep = select.isEmpty() ? shelf_->currentData().toString()
                                        : select;
  const QSignalBlocker block(shelf_);
  shelf_->clear();
  for (const analysis::ShelfEntry &e : analysis::CatalogShelf().entries())
    shelf_->addItem(tr("%1 · %n event(s) · %2 – %3", nullptr, e.count)
                        .arg(e.name, utc(e.first, "yyyy-MM-dd"),
                             utc(e.last, "yyyy-MM-dd")),
                    e.id);
  const int at = shelf_->findData(keep);
  if (at >= 0)
    shelf_->setCurrentIndex(at);
}

void CatalogStep::addCatalog(const QString &file, bool wait) {
  if (shelfBusy_)
    return;
  struct Out {
    analysis::ShelfAdded added;
    QString error;
  };
  const auto work = [file](const std::function<bool()> &stop) {
    Out o;
    try {
      o.added = analysis::CatalogShelf().add(file, stop);
    } catch (const std::exception &e) {
      o.error = QString::fromUtf8(e.what());
    }
    return o;
  };
  const QString name = QFileInfo(file).fileName();
  QPointer<CatalogStep> self(this);
  const auto take = [self, name](const Out &o) {
    if (!self)
      return;
    self->shelfBusy_ = false;
    if (!o.error.isEmpty()) {
      self->status_->setText(
          tr("%1 could not be added: %2").arg(name, o.error));
      self->updateControls();
      return;
    }
    const analysis::ShelfAdded &a = o.added;
    QString text =
        tr("%1 → %2: %3 new, %4 already there (%5 – %6). The catalog now "
           "holds %n event(s), %7 – %8.",
           nullptr, a.entry.count)
            .arg(name, a.entry.name)
            .arg(a.added)
            .arg(a.already)
            .arg(utc(a.fileFirst, "yyyy-MM-dd"), utc(a.fileLast, "yyyy-MM-dd"),
                 utc(a.entry.first, "yyyy-MM-dd"),
                 utc(a.entry.last, "yyyy-MM-dd"));
    if (a.blasts > 0)
      text += QLatin1Char(' ') +
              tr("%n row(s) marked Sm (suspected quarry blasts) were left "
                 "out.",
                 nullptr, a.blasts);
    if (!a.backup.isEmpty())
      text += QLatin1Char(' ') +
              tr("The catalog before it is kept as %1.")
                  .arg(QFileInfo(a.backup).fileName());
    self->status_->setText(text);
    self->fillShelf(a.entry.id);
    self->updateControls();
    if (!self->srcShelf_->isChecked()) {
      self->srcShelf_->setChecked(true); // reads it
    } else {
      // The same file, other contents: read again.
      self->saveSettings();
      self->shared_->state->filter = self->filter();
      self->shared_->setCatalog(CatalogSource::File, self->chosenFile(), 0.0,
                                false, true);
    }
  };
  shelfBusy_ = true;
  updateControls();
  status_->setText(tr("Adding %1…").arg(name));
  if (wait || !ctx_.jobs) {
    take(work({}));
    return;
  }
  auto result = std::make_shared<Out>();
  Job *job = ctx_.jobs->add(new TaskJob(
      tr("Add a catalog"), QStringLiteral("analysis"), name,
      [work, result](TaskContext &c) -> int {
        c.progress(tr("reading and comparing"));
        *result = work([&c] { return c.cancelled(); });
        c.log(result->error.isEmpty()
                  ? QStringLiteral("%1 new, %2 already there")
                        .arg(result->added.added)
                        .arg(result->added.already)
                  : result->error);
        return result->error.isEmpty() ? 0 : 1;
      }));
  connect(job, &Job::stateChanged, this, [self, job, result, take] {
    if (!self || job->state() == Job::State::Running ||
        job->state() == Job::State::Queued)
      return;
    if (job->state() == Job::State::Cancelled && result->error.isEmpty())
      result->error = tr("stopped");
    take(*result);
  });
}

void CatalogStep::showCoverage() {
  const AnalysisState &s = *shared_->state;
  const CatalogFilter f = s.filter;
  QString text;
  if (!s.events.empty() && !shared_->catalogLoading() && (f.from || f.to)) {
    const QDate first = QDateTime::fromSecsSinceEpoch(
                            qint64(s.events.front().epoch), QTimeZone::UTC)
                            .date();
    const QDate last = QDateTime::fromSecsSinceEpoch(
                           qint64(s.events.back().epoch), QTimeZone::UTC)
                           .date();
    const bool early = f.from && *f.from < first;
    const bool late = f.to && *f.to > last;
    if (early || late)
      text = tr("<b>Outside the catalog:</b> the chosen days reach %1, but "
                "%2 holds events from %3 to %4 only. Add a catalog you "
                "downloaded for those days with \"Add a downloaded "
                "catalog…\" (Source, on the left), or choose another "
                "source.")
                 .arg(early && late ? tr("before and after it")
                      : early       ? tr("before it")
                                    : tr("after it"),
                      s.catalogName.toHtmlEscaped(),
                      first.toString(Qt::ISODate), last.toString(Qt::ISODate));
  }
  coverageText_->setText(text);
  coverage_->setVisible(!text.isEmpty());
}

CatalogFilter CatalogStep::filter() const {
  CatalogFilter f;
  cbi::CatalogSelection &s = f.selection;
  s.zone = kZones[std::clamp(zone_->currentIndex(), 0, kLastZone)];
  s.zoneFile = zoneFile_->text().trimmed();
  for (const QString &x : strands_->text().split(QLatin1Char(',')))
    if (!x.trimmed().isEmpty())
      s.strands << x.trimmed();
  s.bufferKm = buffer_->value();
  s.centerLat = lat_->value();
  s.centerLon = lon_->value();
  s.radiusKm = radius_->value();
  s.latMin = std::min(latMin_->value(), latMax_->value());
  s.latMax = std::max(latMin_->value(), latMax_->value());
  s.lonMin = std::min(lonMin_->value(), lonMax_->value());
  s.lonMax = std::max(lonMin_->value(), lonMax_->value());
  s.polygons = polygons_;
  s.areaName = areaName_;
  s.decluster = decluster_->isChecked();
  s.homogenize = homogenize_->isChecked();
  if (from_->date() > kAnyDate)
    f.from = from_->date();
  if (to_->date() > kAnyDate)
    f.to = to_->date();
  f.minMag = minMag_->value();
  f.maxDepthKm = maxDepth_->value();
  return f;
}

void CatalogStep::setArea(double latMin, double latMax, double lonMin,
                          double lonMax) {
  {
    const QSignalBlocker b(zone_);
    zone_->setCurrentIndex(4);
  }
  latMin_->setValue(std::min(latMin, latMax));
  latMax_->setValue(std::max(latMin, latMax));
  lonMin_->setValue(std::min(lonMin, lonMax));
  lonMax_->setValue(std::max(lonMin, lonMax));
  updateControls();
  apply();
}

void CatalogStep::setCircle(double lat, double lon, double radiusKm) {
  {
    const QSignalBlocker b(zone_);
    zone_->setCurrentIndex(3);
  }
  lat_->setValue(lat);
  lon_->setValue(lon);
  radius_->setValue(radiusKm);
  updateControls();
  apply();
}

void CatalogStep::setPolygons(const std::vector<QPolygonF> &rings,
                              const QString &name) {
  if (rings.empty())
    return;
  polygons_ = rings;
  areaName_ = name;
  {
    const QSignalBlocker b(zone_);
    zone_->setCurrentIndex(kPolygonZone);
  }
  retranslate(); // the polygon's description
  updateControls();
  apply();
}

QVariantMap CatalogStep::indicatorsArgs() const {
  const CatalogFilter f = filter();
  const cbi::CatalogSelection &s = f.selection;
  QVariantMap a;
  if (source() != CatalogSource::BuiltIn && !shared_->state->catalogFile.isEmpty())
    a.insert(QStringLiteral("catalog"), shared_->state->catalogFile);
  static const char *names[] = {"none", "eafz",  "geojson",
                                "circle", "rect", "polygon"};
  static_assert(std::size(names) == std::size(kZones));
  a.insert(QStringLiteral("zone"),
           QLatin1String(names[std::clamp(zone_->currentIndex(), 0, kLastZone)]));
  switch (s.zone) {
  case Zone::Eafz:
  case Zone::GeoJson:
    a.insert(QStringLiteral("zoneFile"), s.zoneFile);
    a.insert(QStringLiteral("strands"), s.strands);
    a.insert(QStringLiteral("bufferKm"), s.bufferKm);
    break;
  case Zone::Circle:
    a.insert(QStringLiteral("lat"), s.centerLat);
    a.insert(QStringLiteral("lon"), s.centerLon);
    a.insert(QStringLiteral("radiusKm"), s.radiusKm);
    break;
  case Zone::Rect:
    a.insert(QStringLiteral("area"),
             QVariantList{s.latMin, s.latMax, s.lonMin, s.lonMax});
    break;
  case Zone::Polygon:
    a.insert(QStringLiteral("polygons"), cbi::polygonsToArgs(s.polygons));
    a.insert(QStringLiteral("areaName"), s.areaName);
    break;
  case Zone::None:
    break;
  }
  if (f.from)
    a.insert(QStringLiteral("start"), *f.from);
  a.insert(QStringLiteral("homogenize"), s.homogenize);
  a.insert(QStringLiteral("decluster"), s.decluster);
  return a;
}

QVariantMap CatalogStep::densityArgs() const {
  // The Indicators' arguments, the catalog named whatever has been read,
  // and the limits of the step's own.
  QVariantMap a = indicatorsArgs();
  a.remove(QStringLiteral("catalog"));
  const CatalogFilter f = filter();
  switch (source()) {
  case CatalogSource::BuiltIn:
    a.insert(QStringLiteral("builtIn"), true);
    break;
  case CatalogSource::Study:
    if (ctx_.study && ctx_.study->isOpen()) {
      a.insert(QStringLiteral("catalog"), ctx_.study->study().catalogPath());
      a.insert(QStringLiteral("offsetHours"),
               ctx_.study->study().catalogUtcOffsetHours);
      break;
    }
    [[fallthrough]];
  case CatalogSource::File:
    a.insert(QStringLiteral("catalog"), chosenFile());
    a.insert(QStringLiteral("offsetHours"),
             srcShelf_->isChecked() ? 0.0 : tz_->currentData().toDouble());
    break;
  }
  if (f.to)
    a.insert(QStringLiteral("end"), *f.to);
  a.insert(QStringLiteral("minMag"), f.minMag);
  a.insert(QStringLiteral("maxDepthKm"), f.maxDepthKm);
  return a;
}

void CatalogStep::applyStudyInputs() {
  const bool held = studyBar_->active();
  const study::Study *s = studyBar_->study();
  sources_->setVisible(!held);
  form_->setRowVisible(tz_, !held);
  follow_->setVisible(held);
  if (held && s) {
    if (s->catalog.isEmpty())
      follow_->setText(
          tr("This study names no catalog of its own: its cases come from "
             "the built-in list, which is read here. Name a dense catalog "
             "in the study's setup for the indicators."));
    else
      follow_->setText(tr("Following the study: its catalog %1, times %2.")
                           .arg(QFileInfo(s->catalogPath()).fileName())
                           .arg(s->catalogUtcOffsetHours == 0
                                    ? tr("in UTC")
                                    : tr("UTC%1%2")
                                          .arg(s->catalogUtcOffsetHours > 0
                                                   ? QStringLiteral("+")
                                                   : QString())
                                          .arg(s->catalogUtcOffsetHours)));
    const int tz = tz_->findData(s->catalogUtcOffsetHours);
    if (tz >= 0) {
      const QSignalBlocker block(tz_);
      tz_->setCurrentIndex(tz);
    }
  }
  updateControls();
  pushCatalog();
}

void CatalogStep::pushCatalog() {
  const CatalogSource src = source();
  QString file;
  double tz = tz_->currentData().toDouble();
  if (src == CatalogSource::Study && ctx_.study && ctx_.study->isOpen()) {
    file = ctx_.study->study().catalogPath();
    tz = ctx_.study->study().catalogUtcOffsetHours;
  } else if (src == CatalogSource::File) {
    file = chosenFile();
    if (srcShelf_->isChecked())
      tz = 0; // the shelf's catalogs are written in UTC
  }
  saveSettings();
  // Read when a step is in use, not while the application starts.
  if (!isVisible() && !shared_->catalogWanted() && ctx_.jobs)
    return;
  shared_->state->filter = filter();
  shared_->setCatalog(src, file, tz);
}

void CatalogStep::apply() {
  saveSettings();
  if (filter().selection.zone == Zone::GeoJson &&
      filter().selection.zoneFile.isEmpty()) {
    status_->setText(tr("Choose the fault GeoJSON file."));
    return;
  }
  if (filter().selection.zone == Zone::Polygon && polygons_.empty()) {
    status_->setText(tr("No polygon yet: draw one on the Map page, or pick "
                        "provinces there, and use it as the catalog "
                        "filter."));
    return;
  }
  shared_->applyFilter(filter());
}

void CatalogStep::updateControls() {
  const bool held = studyBar_->active();
  const bool studyCatalog = ctx_.study && ctx_.study->isOpen() &&
                            !ctx_.study->study().catalog.isEmpty();
  optStudy_->setVisible(studyCatalog);
  const CatalogSource src = source();
  setOn(optStudy_, src == CatalogSource::Study);
  setOn(optBuiltIn_, src == CatalogSource::BuiltIn);
  setOn(optFile_, src == CatalogSource::File && !srcShelf_->isChecked());
  setOn(optShelf_, src == CatalogSource::File && srcShelf_->isChecked());
  file_->setEnabled(srcFile_->isChecked());
  fileBrowse_->setEnabled(srcFile_->isChecked());
  srcShelf_->setEnabled(shelf_->count() > 0);
  shelf_->setVisible(shelf_->count() > 0);
  shelf_->setEnabled(srcShelf_->isChecked());
  shelfAdd_->setEnabled(!shelfBusy_);
  form_->setRowVisible(tz_, !held && src != CatalogSource::BuiltIn &&
                                !srcShelf_->isChecked());
  const int z = zone_->currentIndex();
  form_->setRowVisible(zoneFileRow_, z == 2);
  form_->setRowVisible(strands_, z == 1 || z == 2);
  form_->setRowVisible(buffer_, z == 1 || z == 2);
  form_->setRowVisible(circleRow_, z == 3);
  form_->setRowVisible(areaRow_, z == 4);
  form_->setRowVisible(polyRow_, z == kPolygonZone);
  const bool file = src != CatalogSource::BuiltIn &&
                    !shared_->state->catalogFile.isEmpty();
  toIndicators_->setEnabled(file);
  toIndicators_->setToolTip(ui::helpText(
      file ? tr("Opens the Indicators step with this catalog and this "
                "selection of its events (zone or area, start date, "
                "homogenised magnitudes, declustering).")
           : tr("The indicators need a catalog file with the small "
                "earthquakes; the built-in list holds only those of M 5 "
                "and more. Choose a file, or the study's catalog.")));
  apply_->setEnabled(!shared_->filtering());
}

void CatalogStep::showSelection() {
  const AnalysisState &s = *shared_->state;
  updateControls();
  model_->setEvents(s.selected);
  const int n = int(s.selected.size());
  tileValue_[0]->setText(shared_->filtering() ? QStringLiteral("…")
                                              : QString::number(n));
  if (n > 0) {
    std::vector<double> mags;
    mags.reserve(s.selected.size());
    double lo = s.selected.front().epoch, hi = lo;
    for (const analysis::Event &e : s.selected) {
      mags.push_back(e.mag);
      lo = std::min(lo, e.epoch);
      hi = std::max(hi, e.epoch);
    }
    tileValue_[1]->setText(QString::number(cbi::maxCurvatureMc(mags), 'f', 1));
    tileValue_[2]->setText(QStringLiteral("%1 – %2")
                               .arg(utc(lo, "yyyy-MM"), utc(hi, "yyyy-MM")));
    const study::CatalogSummary cs = study::summarize(s.selected);
    sparse_->setVisible(cs.ok && cs.floor > defaults::kSparseCatalogMag);
    sparseText_->setText(
        tr("<b>Sparse:</b> the kept events start at about magnitude %1 (%n "
           "event(s)). Fine for choosing cases; the indicators and the "
           "calibration of the features need the small earthquakes too: use "
           "a full catalog (an AFAD export) for those.",
           nullptr, cs.events)
            .arg(cs.floor, 0, 'f', 1));
  } else {
    tileValue_[1]->setText(QStringLiteral("—"));
    tileValue_[2]->setText(QStringLiteral("—"));
    sparse_->setVisible(false);
  }
  saveCsv_->setEnabled(n > 0);
  showCoverage();
  if (s.events.empty())
    note_->setText(s.catalogName.isEmpty()
                       ? tr("No catalog yet: choose one on the left.")
                       : tr("%1 holds no events.").arg(s.catalogName));
  else
    note_->setText(tr("%1 of the %2 events of %3 · %4")
                       .arg(n)
                       .arg(s.events.size())
                       .arg(s.catalogName)
                       .arg(s.filter.text()));
  showStatus();
}

void CatalogStep::showStatus() {
  if (!isVisible())
    return;
  ContextBar *bar = ContextBar::forWidget(this);
  if (!bar)
    return;
  bar->setStationVisible(false);
  const AnalysisState &s = *shared_->state;
  if (shared_->catalogLoading() || shared_->filtering())
    bar->setStatus(tr("reading the catalog"), Pill::Kind::Running);
  else if (s.events.empty())
    bar->setStatus(tr("no catalog"), Pill::Kind::Missing);
  else
    bar->setStatus(tr("%n event(s) kept", nullptr, int(s.selected.size())),
                   Pill::Kind::Ok);
}

void CatalogStep::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  if (!shared_->catalogWanted())
    QMetaObject::invokeMethod(shared_, &AnalysisShared::ensureCatalog,
                              Qt::QueuedConnection);
  showStatus();
}

void CatalogStep::exportCsv() {
  const AnalysisState &s = *shared_->state;
  if (s.selected.empty())
    return;
  const QString path = ui::pickSaveFile(
      this, ctx_.settings, QStringLiteral("analysis/selection"),
      tr("Save the kept events"), QStringLiteral("catalog_selection.csv"),
      tr("CSV (*.csv)"));
  if (path.isEmpty())
    return;
  try {
    analysis::writeAfadCsv(s.selected, path);
    status_->setText(tr("%n event(s) written to %1.", nullptr,
                        int(s.selected.size()))
                         .arg(QDir::toNativeSeparators(path)));
  } catch (const std::exception &e) {
    QMessageBox::warning(this, tr("Export"), QString::fromUtf8(e.what()));
  }
}

void CatalogStep::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    showSelection();
  }
  QWidget::changeEvent(e);
}

void CatalogStep::retranslate() {
  strip_->setTitle(tr("Catalog and area"));
  strip_->setHint(tr("Use the kept events directly in the indicators, or "
                     "split them into sub-regions first."));
  toIndicators_->setText(tr("Use directly → Indicators"));
  toRegions_->setText(tr("Split into sub-regions"));
  settingsCard_->setTitle(tr("Catalog settings"));
  resultsCard_->setTitle(tr("Kept events and preview"));
  sourceHeading_->setText(tr("Source"));
  srcStudy_->setText(tr("The study's catalog"));
  srcBuiltIn_->setText(tr("Built-in list"));
  srcFile_->setText(tr("A catalog file (AFAD or KOERI)"));
  srcShelf_->setText(tr("Added catalogs"));
  descShelf_->setText(
      shelf_->count() > 0
          ? tr("Downloaded catalogs added here, one per agency; a later "
               "download adds only the events that are new.")
          : tr("None yet. Add a catalog you downloaded (AFAD, Boğaziçi "
               "KOERI); it is kept here for every later analysis."));
  shelfAdd_->setText(tr("Add a downloaded catalog…"));
  fillShelf();
  if (ctx_.study && ctx_.study->isOpen() &&
      !ctx_.study->study().catalog.isEmpty())
    descStudy_->setText(
        QFileInfo(ctx_.study->study().catalogPath()).fileName());
  const study::BuiltInCatalog builtIn = study::builtInCatalog();
  descBuiltIn_->setText(
      tr("M ≥ %1 · since %2. Enough to choose cases, sparse for the "
         "indicators.")
          .arg(builtIn.minMagnitude, 0, 'f', 1)
          .arg(builtIn.first.year()));
  descFile_->setText(tr("Read as it is: an AFAD export (Date, Latitude, "
                        "Longitude, Magnitude) or a KOERI file, CSV or "
                        ".csv.gz."));
  file_->setPlaceholderText(tr("AFAD or KOERI catalog, CSV or .gz"));
  const auto label = [this](QWidget *field, const QString &text) {
    if (auto *l = qobject_cast<QLabel *>(form_->labelForField(field)))
      l->setText(text);
  };
  label(tz_, tr("Times"));
  label(from_, tr("Start date"));
  label(to_, tr("End date"));
  label(minMag_, tr("Smallest magnitude"));
  label(maxDepth_, tr("Largest depth (km)"));
  label(zone_, tr("Events"));
  label(zoneFileRow_, tr("Fault GeoJSON"));
  label(strands_, tr("Strands"));
  label(buffer_, tr("Buffer (km)"));
  label(circleRow_, tr("Centre lat, lon, radius (km)"));
  label(areaRow_, tr("Area (lat, lon)"));
  label(polyRow_, tr("Polygon"));
  tz_->setItemText(0, tr("times in UTC"));
  tz_->setItemText(1, tr("times in Turkey time (UTC+3)"));
  from_->setSpecialValueText(tr("from the first event"));
  to_->setSpecialValueText(tr("to the last event"));
  minMag_->setSpecialValueText(tr("every magnitude"));
  maxDepth_->setSpecialValueText(tr("every depth"));
  const QStringList zones{tr("Whole catalog"),
                          tr("Near the East Anatolian Fault Zone"),
                          tr("Near a fault trace (GeoJSON file)"),
                          tr("Within a circle"),
                          tr("Within an area drawn on the map"),
                          tr("Within a polygon")};
  for (int i = 0; i < zones.size(); ++i)
    zone_->setItemText(i, zones[i]);
  zoneFile_->setPlaceholderText(tr("LineString features; \"strand\" optional"));
  strands_->setPlaceholderText(tr("comma-separated, empty = all"));
  latMin_->setPrefix(tr("N ≥ "));
  latMax_->setPrefix(tr("N ≤ "));
  lonMin_->setPrefix(tr("E ≥ "));
  lonMax_->setPrefix(tr("E ≤ "));
  onMap_->setText(tr("Change on the map →"));
  polyMap_->setText(tr("Change on the map →"));
  if (polygons_.empty()) {
    polyText_->setText(tr("None yet. On the Map page, pick provinces or draw "
                          "a polygon, then press \"Use as catalog filter\"."));
  } else {
    int points = 0;
    for (const QPolygonF &r : polygons_)
      points += int(r.size());
    const QRectF b = cbi::polygonsBounds(polygons_);
    polyText_->setText(
        tr("%1: %n ring(s)", nullptr, int(polygons_.size()))
            .arg(areaName_.isEmpty() ? tr("Polygon") : areaName_) +
        QStringLiteral(" · ") + tr("%n point(s)", nullptr, points) +
        QStringLiteral(" · ") +
        tr("%1–%2° N · %3–%4° E")
            .arg(b.top(), 0, 'f', 2)
            .arg(b.bottom(), 0, 'f', 2)
            .arg(b.left(), 0, 'f', 2)
            .arg(b.right(), 0, 'f', 2));
  }
  decluster_->setText(tr("Drop the aftershocks (Gardner-Knopoff mainshocks "
                         "only)"));
  homogenize_->setText(tr("Homogenise the magnitudes"));
  apply_->setText(tr("Apply"));
  showMap_->setText(tr("Show on the map"));
  saveCsv_->setText(tr("Save as CSV…"));
  const char *captions[3] = {QT_TR_NOOP("Kept events"),
                             QT_TR_NOOP("Mc estimate"),
                             QT_TR_NOOP("Date range")};
  for (int i = 0; i < 3; ++i)
    tileCaption_[i]->setText(ui::caps(tr(captions[i])));
  ui::setEmptyHint(table_, tr("No events kept yet.\nChoose a catalog on the "
                              "left and apply the selection."));

  ui::setHelp(srcStudy_, tr("The earthquake catalog the open study names."));
  ui::setHelp(srcBuiltIn_,
              tr("The list of earthquakes of M 5 and more around Türkiye "
                 "since 1990 that comes with the application. Enough to "
                 "choose cases; far too sparse for the indicators."));
  ui::setHelp({srcFile_, file_, fileBrowse_},
              tr("Your own catalog, read as it is: an AFAD export (CSV or "
                 ".gz) with Date, Latitude, Longitude, Depth and Magnitude "
                 "columns, or a Boğaziçi KOERI file (tarih_saat, enlem, "
                 "boylam, xM, …; its Sm rows, suspected quarry blasts, are "
                 "left out)."));
  ui::setHelp({srcShelf_, shelf_},
              tr("The catalogs added with \"Add a downloaded catalog…\", "
                 "kept in the application's data folder: one for AFAD, one "
                 "for Boğaziçi KOERI, one for each other kind of file. "
                 "Their times are UTC."));
  ui::setHelp(shelfAdd_,
              tr("Adds a catalog file you downloaded (AFAD, Boğaziçi KOERI, "
                 "or another CSV with time, latitude, longitude and "
                 "magnitude) to the catalog of its agency: only the events "
                 "it does not hold yet are added (the same event id nearby, "
                 "or the same second and place), the catalog before it is "
                 "kept as a backup, and a line says how many were new. Then "
                 "the added catalog is read here."));
  ui::setHelp(tz_, tr("Whether the times in the catalog file are UTC or "
                      "Turkey time (UTC+3). AFAD exports are UTC."));
  ui::setHelp(from_, tr("Drops the events before this day. At the first "
                        "event: none dropped."));
  ui::setHelp(to_, tr("Drops the events after this day. At the first "
                      "possible day: none dropped."));
  ui::setHelp(minMag_, tr("Drops the events below this magnitude. 0 keeps "
                          "every magnitude."));
  ui::setHelp(maxDepth_, tr("Drops the events deeper than this, in km. 0 "
                            "keeps every depth."));
  ui::setHelp(zone_,
              tr("Which events of the catalog are kept by place: all, those "
                 "near the East Anatolian Fault Zone, those near your own "
                 "fault traces, those within a circle, those inside a "
                 "rectangle (drawn on the Map page or typed here), or those "
                 "inside a polygon: provinces picked or a shape drawn on "
                 "the Map page, a point on its edge included."));
  ui::setHelp({zoneFile_, zoneBrowse_},
              tr("Your own fault traces: a GeoJSON FeatureCollection of "
                 "LineString features."));
  ui::setHelp(strands_, tr("Uses only the named strands of the fault "
                           "traces, separated by commas. Empty uses all."));
  ui::setHelp(buffer_, tr("Events within this distance of the fault traces "
                          "are kept, in km."));
  ui::setHelp({lat_, lon_, radius_},
              tr("The circle's centre in degrees and its radius in km."));
  ui::setHelp({latMin_, latMax_, lonMin_, lonMax_},
              tr("The rectangle's southern and northern latitude and its "
                 "western and eastern longitude, in degrees."));
  onMap_->setToolTip(ui::helpText(
      tr("Opens the Map page with this rectangle, to draw another one.")));
  polyMap_->setToolTip(ui::helpText(
      tr("Opens the Map page with this polygon, to pick other provinces or "
         "draw another shape.")));
  ui::setHelp(decluster_,
              tr("Keeps only the Gardner-Knopoff mainshocks and single "
                 "events, i.e. removes aftershock and foreshock sequences."));
  ui::setHelp(homogenize_,
              tr("Converts AFAD magnitudes before 2013-11-20 onto the "
                 "2014-2019 ML/Mw practice, as the Indicators do."));
  apply_->setToolTip(ui::helpText(
      tr("Keeps the events the settings above describe and shows them on "
         "the right.")));
  showMap_->setToolTip(ui::helpText(
      tr("Opens the Map page, with the area when one is chosen.")));
  saveCsv_->setToolTip(ui::helpText(
      tr("Saves the kept events as a CSV in the AFAD export's layout, "
         "which every tool of the application reads.")));
  toRegions_->setToolTip(ui::helpText(
      tr("Opens the Sub-regions step, which splits the kept events into "
         "seismic regions.")));
}

} // namespace skg
