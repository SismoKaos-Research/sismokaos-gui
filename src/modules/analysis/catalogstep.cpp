#include "modules/analysis/catalogstep.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDialog>
#include <QDialogButtonBox>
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
#include "api/backend.h"
#include "api/casesservice.h"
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

void CatalogEventsModel::setEvents(api::CatalogEvents events) {
  beginResetModel();
  events_ = std::move(events);
  endResetModel();
}

int CatalogEventsModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() || !events_ ? 0 : int(events_->size());
}

int CatalogEventsModel::columnCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : ColumnCount;
}

QVariant CatalogEventsModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid())
    return {};
  const analysis::Event &e = (*events_)[size_t(index.row())];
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

CatalogStep::CatalogStep(AppContext ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx), cat_(&ctx.api->catalog()) {
  setObjectName(QStringLiteral("catalogStep"));
  strip_ = new StepStrip(this);
  toIndicators_ = strip_->addButton(QString(), ui::Look::Outline);
  toIndicators_->setObjectName(QStringLiteral("toIndicators"));
  toRegions_ = strip_->addButton(QString(), ui::Look::Dark);
  toRegions_->setObjectName(QStringLiteral("toRegions"));

  // ---- settings card ----
  settingsCard_ = new Card(this);
  settingsCard_->setIcon(QStringLiteral("settings"));
  studyBar_ =
      new StudyInputsBar(ctx_.study, ctx_.settings, key("useStudy"),
                         StudyInputsBar::Needs::Case, QString(), settingsCard_);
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
  // A download is an action, not a state: what it brings becomes the
  // study's catalog or the file above.
  optFetch_ = optionFrame(sources_);
  {
    auto *l = new QVBoxLayout(optFetch_);
    l->setContentsMargins(12, 10, 12, 10);
    l->setSpacing(6);
    fetchTitle_ = new QLabel(optFetch_);
    fetchTitle_->setObjectName(QStringLiteral("optionTitle"));
    descFetch_ = new QLabel(optFetch_);
    descFetch_->setObjectName(QStringLiteral("optionText"));
    descFetch_->setWordWrap(true);
    fetch_ = new QPushButton(optFetch_);
    fetch_->setObjectName(QStringLiteral("catalogDownload"));
    l->addWidget(fetchTitle_);
    l->addWidget(descFetch_);
    l->addWidget(fetch_, 0, Qt::AlignLeft);
    sl->addWidget(optFetch_);
  }
  // While the step follows the study, the study's catalog is changed here.
  studyGet_ = new QWidget(settingsCard_);
  studyFetch_ = new QPushButton(studyGet_);
  studyFetch_->setObjectName(QStringLiteral("studyCatalogDownload"));
  studyOwn_ = new QPushButton(studyGet_);
  studyOwn_->setObjectName(QStringLiteral("studyCatalogOwn"));
  {
    auto *l = new QHBoxLayout(studyGet_);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(8);
    l->addWidget(studyFetch_);
    l->addWidget(studyOwn_);
    l->addStretch(1);
  }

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
  b->addWidget(studyGet_);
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
  // The period ("2000-01-01 – 2026-08-12") goes on two lines in a narrow
  // tile rather than widen the page.
  tileValue_[2]->setWordWrap(true);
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
    auto *l = new QHBoxLayout(sparse_);
    l->setContentsMargins(12, 10, 12, 10);
    l->setSpacing(12);
    sparseText_ = new QLabel(sparse_);
    sparseText_->setObjectName(QStringLiteral("sparseWarning"));
    sparseText_->setWordWrap(true);
    sparseFetch_ = new QPushButton(sparse_);
    sparseFetch_->setObjectName(QStringLiteral("sparseDownload"));
    l->addWidget(sparseText_, 1);
    l->addWidget(sparseFetch_, 0, Qt::AlignVCenter);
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
    table_->setColumnWidth(
        CatalogEventsModel::Time,
        fm.horizontalAdvance(QStringLiteral("0000-00-00 00:00")) + pad);
    for (int c : {int(CatalogEventsModel::Lat), int(CatalogEventsModel::Lon),
                  int(CatalogEventsModel::Depth)})
      table_->setColumnWidth(
          c, fm.horizontalAdvance(QStringLiteral("Longitude (km)")) + pad);
    table_->setColumnWidth(CatalogEventsModel::Mag,
                           fm.horizontalAdvance(QStringLiteral("M 0.0")) + pad +
                               10);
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
    const QString p =
        ui::pickFile(this, ctx_.settings, QStringLiteral("analysis/catalog"),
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
  for (QPushButton *b : {fetch_, studyFetch_, sparseFetch_})
    connect(b, &QPushButton::clicked, this, &CatalogStep::download);
  connect(studyOwn_, &QPushButton::clicked, this,
          &CatalogStep::chooseStudyFile);
  connect(shelf_, &QComboBox::currentIndexChanged, this, [this] {
    if (srcShelf_->isChecked())
      pushCatalog();
  });
  connect(shelfAdd_, &QPushButton::clicked, this, [this] {
    const QString p = ui::pickFile(
        this, ctx_.settings, QStringLiteral("analysis/addCatalog"),
        tr("Add a downloaded catalog"),
        tr("Catalogs (*.csv *.csv.gz *.txt);;All files (*)"));
    analysis::ShelfAddOptions options;
    if (!p.isEmpty() && askShelfOptions(p, &options))
      addCatalog(p, false, options);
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
  connect(cat_, &api::CatalogService::catalogChanged, this, [this] {
    updateControls();
    showStatus();
  });
  connect(cat_, &api::CatalogService::loadingChanged, this,
          &CatalogStep::showStatus);
  connect(cat_, &api::CatalogService::selectionChanged, this,
          &CatalogStep::showSelection);
  connect(cat_, &api::CatalogService::filterChanged, this,
          &CatalogStep::loadFilter);
  connect(cat_, &api::CatalogService::messageChanged, this, [this] {
    status_->setText(cat_->message());
    status_->setProperty("warning", cat_->messageIsWarning());
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
  });
  connect(studyBar_, &StudyInputsBar::inputsChanged, this,
          &CatalogStep::applyStudyInputs);
  // Another step wants the catalog before this one was shown: this step's
  // choice is the one read.
  connect(cat_, &api::CatalogService::choiceNeeded, this,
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
              const QVariantList a =
                  args.value(QStringLiteral("area")).toList();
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
  const QSignalBlocker b1(srcFile_), b2(srcBuiltIn_), b3(srcStudy_), b4(tz_),
      b5(srcShelf_), b6(shelf_);
  const api::CatalogService::Choice c = cat_->savedChoice();
  (c.source == CatalogSource::BuiltIn ? srcBuiltIn_
   : c.source == CatalogSource::Study ? srcStudy_
                                      : srcFile_)
      ->setChecked(true);
  // To the service an added catalog is a file read in UTC; that it is the
  // shelf's, and the file and times typed beside it, are the step's own to
  // remember (pushCatalog()).
  const QSettings *s = ctx_.settings;
  if (s) {
    const int at = shelf_->findData(s->value(key("shelfCatalog")).toString());
    if (at >= 0)
      shelf_->setCurrentIndex(at);
  }
  if (s && c.source == CatalogSource::File &&
      s->value(key("catalogFromShelf")).toBool() && shelf_->count() > 0) {
    srcShelf_->setChecked(true);
    file_->setText(s->value(key("catalogOwnFile")).toString());
    tz_->setCurrentIndex(std::max(
        0, tz_->findData(s->value(key("catalogOwnTz"), 0.0).toDouble())));
  } else {
    file_->setText(c.path);
    tz_->setCurrentIndex(std::max(0, tz_->findData(c.utcOffsetHours)));
  }
  loadFilter();
}

void CatalogStep::loadFilter() {
  const CatalogFilter f = cat_->filter();
  const cbi::CatalogSelection &s = f.selection;
  const QSignalBlocker b(zone_);
  zone_->setCurrentIndex(
      int(std::find(std::begin(kZones), std::end(kZones), s.zone) -
          std::begin(kZones)) %
      (kLastZone + 1));
  from_->setDate(f.from.value_or(kAnyDate));
  to_->setDate(f.to.value_or(kAnyDate));
  minMag_->setValue(f.minMag);
  maxDepth_->setValue(f.maxDepthKm);
  zoneFile_->setText(s.zoneFile);
  strands_->setText(s.strands.join(QStringLiteral(", ")));
  buffer_->setValue(s.bufferKm);
  lat_->setValue(s.centerLat);
  lon_->setValue(s.centerLon);
  radius_->setValue(s.radiusKm);
  latMin_->setValue(s.latMin);
  latMax_->setValue(s.latMax);
  lonMin_->setValue(s.lonMin);
  lonMax_->setValue(s.lonMax);
  polygons_ = s.polygons;
  areaName_ = s.areaName;
  showPolygon();
  decluster_->setChecked(s.decluster);
  homogenize_->setChecked(s.homogenize);
  updateControls();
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

bool CatalogStep::askShelfOptions(const QString &file,
                                  analysis::ShelfAddOptions *options) {
  analysis::ShelfTarget target;
  try {
    target = analysis::CatalogShelf::targetFor(file);
  } catch (const std::exception &e) {
    status_->setText(tr("%1 could not be added: %2")
                         .arg(QFileInfo(file).fileName(),
                              QString::fromUtf8(e.what())));
    return false;
  }
  using analysis::CatalogLayout;
  using analysis::CatalogShelf;
  const QString own = CatalogShelf::idFor(CatalogLayout::Other, file);
  QDialog dialog(this);
  dialog.setObjectName(QStringLiteral("addCatalogDialog"));
  dialog.setWindowTitle(tr("Add a downloaded catalog"));
  auto *form = new QFormLayout(&dialog);
  auto *intro = new QLabel(
      tr("%1 is added to one catalog per agency; events the catalog already "
         "holds are not added twice. A file of another agency in the wrong "
         "catalog, or times in the wrong zone, would list the same "
         "earthquakes twice.")
          .arg(QFileInfo(file).fileName()),
      &dialog);
  intro->setWordWrap(true);
  form->addRow(intro);
  auto *catalog = new QComboBox(&dialog);
  catalog->setObjectName(QStringLiteral("addCatalogTarget"));
  for (const QString &id : {CatalogShelf::idFor(CatalogLayout::Afad, file),
                            CatalogShelf::idFor(CatalogLayout::Koeri, file)})
    catalog->addItem(CatalogShelf::nameFor(id, file), id);
  catalog->addItem(tr("A catalog of its own (%1)")
                       .arg(CatalogShelf::nameFor(own, file)),
                   own);
  catalog->setCurrentIndex(std::max(0, catalog->findData(target.id)));
  form->addRow(tr("Add to"), catalog);
  auto *zone = new QComboBox(&dialog);
  zone->setObjectName(QStringLiteral("addCatalogZone"));
  zone->addItem(tr("times in UTC"), 0.0);
  zone->addItem(tr("times in Turkey time (UTC+3)"), 3.0);
  // KOERI's own layout gives its times in UTC.
  if (target.layout != CatalogLayout::Koeri)
    form->addRow(tr("The file's times"), zone);
  else
    zone->hide();
  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Add"));
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  form->addRow(buttons);
  if (dialog.exec() != QDialog::Accepted)
    return false;
  options->id = catalog->currentData().toString();
  options->utcOffsetHours = zone->currentData().toDouble();
  return true;
}

void CatalogStep::addCatalog(const QString &file, bool wait,
                             const analysis::ShelfAddOptions &options) {
  if (shelfBusy_)
    return;
  struct Out {
    analysis::ShelfAdded added;
    QString error;
    bool ran = false; // the work returned (added, or failed with `error`)
  };
  const auto work = [file, options](const std::function<bool()> &stop) {
    Out o;
    try {
      o.added = analysis::CatalogShelf().add(file, stop, options);
    } catch (const std::exception &e) {
      o.error = QString::fromUtf8(e.what());
    }
    o.ran = true;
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
      // What the shelf holds now, whatever went wrong.
      self->fillShelf();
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
    } else if (!self->studyBar_->active()) {
      // The same file, other contents: read again.
      api::CatalogService::Choice c;
      c.source = CatalogSource::File;
      c.path = self->chosenFile();
      c.utcOffsetHours = 0;
      self->cat_->setFilter(self->filter(), false, nullptr);
      self->cat_->open(c, true, true);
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
    // Stopped before the work ran. A stop that came once the catalog was
    // being written did not undo it: the file was added, and is reported so.
    if (job->state() == Job::State::Cancelled && !result->ran)
      result->error = tr("stopped");
    take(*result);
  });
}

void CatalogStep::showCoverage() {
  const api::CatalogEvents events = cat_->events();
  const CatalogFilter f = cat_->filter();
  QString text;
  // The built-in list is a sample of large earthquakes, not a catalog with
  // days it covers.
  if (!events->empty() && !cat_->loading() && (f.from || f.to) &&
      cat_->source() != CatalogSource::BuiltIn) {
    if (spanOf_ != events) {
      spanOf_ = events;
      span_ = analysis::eventSpan(*events);
    }
    const auto day = [](double epoch) {
      return QDateTime::fromSecsSinceEpoch(qint64(epoch), QTimeZone::UTC)
          .date();
    };
    const QDate first = day(span_.first), last = day(span_.last);
    // A day with no event is not a day the catalog lacks: the chosen days
    // may pass the first and last event by as long as the catalog's own
    // longest quiet stretch (a day at least) before it counts as outside.
    const qint64 slack =
        std::max<qint64>(1, qint64(std::ceil(span_.longestGap / 86400.0)));
    const bool early = f.from && *f.from < first.addDays(-slack);
    const bool late = f.to && *f.to > last.addDays(slack);
    if (early || late)
      text = tr("<b>Outside the catalog:</b> the chosen days reach %1, but "
                "%2 holds events from %3 to %4 only. Add a catalog you "
                "downloaded for those days with \"Add a downloaded "
                "catalog…\" (Source, on the left), or choose another "
                "source.")
                 .arg(early && late ? tr("before and after it")
                      : early       ? tr("before it")
                                    : tr("after it"),
                      cat_->name().toHtmlEscaped(),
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
  // The rest of the fields as they stand, then the area: the service keeps
  // its events and the fields follow its filter.
  api::Error e;
  if (!cat_->setFilter(filter(), false, &e) ||
      !cat_->applyArea(latMin, latMax, lonMin, lonMax, &e))
    status_->setText(e.message);
  updateControls();
}

void CatalogStep::setCircle(double lat, double lon, double radiusKm) {
  // As setArea(): the fields as they stand, then the circle; the fields
  // follow the service's filter.
  CatalogFilter f = filter();
  f.selection.zone = Zone::Circle;
  f.selection.centerLat = lat;
  f.selection.centerLon = lon;
  f.selection.radiusKm = radiusKm;
  api::Error e;
  if (!cat_->setFilter(f, true, &e))
    status_->setText(e.message);
  updateControls();
}

void CatalogStep::setPolygons(const std::vector<QPolygonF> &rings,
                              const QString &name) {
  if (rings.empty())
    return;
  CatalogFilter f = filter();
  f.selection.zone = Zone::Polygon;
  f.selection.polygons = rings;
  f.selection.areaName = name;
  api::Error e;
  if (!cat_->setFilter(f, true, &e))
    status_->setText(e.message);
  updateControls();
}

QVariantMap CatalogStep::indicatorsArgs() const {
  return cat_->indicatorsArgs();
}

QVariantMap CatalogStep::densityArgs() const {
  // The Indicators' arguments, the catalog named whatever has been read,
  // and the limits of the step's own (the service's filter, as those).
  QVariantMap a = indicatorsArgs();
  a.remove(QStringLiteral("catalog"));
  const CatalogFilter f = cat_->filter();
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
  studyGet_->setVisible(held && s);
  if (held && s) {
    if (s->catalog.isEmpty())
      follow_->setText(
          tr("This study names no catalog of its own: its cases come from "
             "the built-in list, which is read here. The indicators need a "
             "dense catalog: download one, or use a file of your own."));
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
  const bool held = studyBar_->active();
  const bool shelf = !held && srcShelf_->isChecked();
  api::CatalogService::Choice c;
  c.source = source();
  // Read for a file of one's own only: the file typed, or the shelf's
  // catalog, which is written in UTC.
  c.path = chosenFile();
  c.utcOffsetHours = shelf ? 0.0 : tz_->currentData().toDouble();
  // The fields as they stand are the filter the catalog is read with.
  cat_->setFilter(filter(), false, nullptr);
  // What the study decides is not the user's own choice: kept apart. The
  // service reads it at once when a step already wanted the catalog.
  cat_->choose(c, !held);
  // The service remembers a file and its times; that the file is the
  // shelf's, and what was typed beside it, the step remembers.
  if (!held && ctx_.settings) {
    QSettings *s = ctx_.settings;
    s->setValue(key("catalogFromShelf"), srcShelf_->isChecked());
    s->setValue(key("shelfCatalog"), shelf_->currentData().toString());
    s->setValue(key("catalogOwnFile"), file_->text().trimmed());
    s->setValue(key("catalogOwnTz"), tz_->currentData().toDouble());
  }
  // Read when a step is in use, not while the application starts.
  if (isVisible() && !cat_->wanted())
    cat_->want();
}

void CatalogStep::say(const QString &text, bool warning) {
  status_->setText(text);
  status_->setProperty("warning", warning);
  status_->style()->unpolish(status_);
  status_->style()->polish(status_);
}

void CatalogStep::download() {
  const bool open = ctx_.study && ctx_.study->isOpen();
  CatalogFetchDialog dialog(open ? ctx_.study->study() : study::Study(), this,
                            open);
  if (dialog.exec() != QDialog::Accepted)
    return;
  // Without a study the file needs a place of the user's.
  QString dir;
  if (!open) {
    dir = ui::pickFolder(this, ctx_.settings,
                         QStringLiteral("analysis/download"),
                         tr("Folder for the downloaded catalog"));
    if (dir.isEmpty())
      return;
  }
  startDownload(dialog.query(), dialog.serviceId(), dir);
}

Job *CatalogStep::startDownload(const study::CatalogQuery &query,
                                const QString &serviceId, const QString &dir,
                                HttpFactory http) {
  const bool open = ctx_.study && ctx_.study->isOpen();
  if (!open && dir.isEmpty()) {
    say(tr("⚠ Without a study the download needs a folder."), true);
    return nullptr;
  }
  const QPointer<CatalogStep> self(this);
  // With a study open the file is the study's, whatever `dir` says.
  const bool own = !open;
  Job *job = startCatalogFetch(
      ctx_, query, serviceId,
      [self, own](bool ok, const QString &text, const QString &path) {
        if (!self)
          return;
        self->say(ok ? text : QStringLiteral("⚠ ") + text, !ok);
        if (!ok || path.isEmpty())
          return;
        if (own) {
          // The file of one's own, with the times the download writes.
          self->file_->setText(path);
          const QSignalBlocker block(self->tz_);
          self->tz_->setCurrentIndex(std::max(0, self->tz_->findData(0.0)));
          if (self->srcFile_->isChecked())
            self->pushCatalog();
          else
            self->srcFile_->setChecked(true); // pushes
        } else if (!self->studyBar_->active()) {
          // The study has it now; this step reads its own choice, so the
          // choice moves to the study's catalog.
          self->updateControls();
          if (self->srcStudy_->isChecked())
            self->pushCatalog();
          else
            self->srcStudy_->setChecked(true);
        }
      },
      std::move(http), own ? dir : QString());
  if (job)
    say(tr("Downloading the catalog; progress is in the Jobs panel."));
  else
    say(tr("⚠ The download could not start: the request is not complete."),
        true);
  return job;
}

void CatalogStep::chooseStudyFile() {
  if (!ctx_.study || !ctx_.study->isOpen() || !ctx_.api)
    return;
  const QString path = ui::pickFile(
      this, ctx_.settings, QStringLiteral("cases/catalog"),
      tr("Earthquake catalog"), tr("AFAD catalog (*.csv *.gz);;All files (*)"),
      ctx_.study->study().dir);
  if (path.isEmpty())
    return;
  api::Error e;
  if (ctx_.api->cases().setCatalog(path, &e))
    say(tr("The study now reads %1.").arg(QFileInfo(path).fileName()));
  else
    say(QStringLiteral("⚠ ") + e.message, true);
}

void CatalogStep::apply() {
  // A GeoJSON zone without its file, or a polygon zone without a polygon,
  // is the service's to refuse.
  api::Error e;
  if (!cat_->setFilter(filter(), true, &e))
    status_->setText(e.message);
}

void CatalogStep::updateControls() {
  const bool held = studyBar_->active();
  const bool studyCatalog = ctx_.study && ctx_.study->isOpen() &&
                            !ctx_.study->study().catalog.isEmpty();
  optStudy_->setVisible(studyCatalog);
  if (studyCatalog)
    descStudy_->setText(
        QFileInfo(ctx_.study->study().catalogPath()).fileName());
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
  const bool file = cat_->canHandOn();
  toIndicators_->setEnabled(file);
  toIndicators_->setToolTip(ui::helpText(
      file ? tr("Opens the Indicators step with this catalog and this "
                "selection of its events (zone or area, start date, "
                "homogenised magnitudes, declustering).")
           : tr("The indicators need a catalog file with the small "
                "earthquakes; the built-in list holds only those of M 5 "
                "and more. Choose a file, or the study's catalog.")));
  apply_->setEnabled(!cat_->filtering());
}

void CatalogStep::showSelection() {
  updateControls();
  const api::CatalogEvents kept = cat_->kept();
  model_->setEvents(kept);
  const api::CatalogService::Summary sm = cat_->summary();
  const int n = sm.kept;
  tileValue_[0]->setText(cat_->filtering() ? QStringLiteral("…")
                                           : QString::number(n));
  if (n > 0) {
    tileValue_[1]->setText(sm.mc ? QString::number(*sm.mc, 'f', 1)
                                 : QStringLiteral("—"));
    tileValue_[2]->setText(QStringLiteral("%1 – %2").arg(
        utc(sm.first, "yyyy-MM"), utc(sm.last, "yyyy-MM")));
    sparse_->setVisible(sm.sparse);
    sparseText_->setText(
        tr("<b>Sparse:</b> the kept events start at about magnitude %1 (%n "
           "event(s)). Fine for choosing cases; the indicators and the "
           "calibration of the features need the small earthquakes too: "
           "download a fuller catalog, or use an AFAD export.",
           nullptr, sm.floorEvents)
            .arg(sm.floor, 0, 'f', 1));
  } else {
    tileValue_[1]->setText(QStringLiteral("—"));
    tileValue_[2]->setText(QStringLiteral("—"));
    sparse_->setVisible(false);
  }
  saveCsv_->setEnabled(n > 0);
  showCoverage();
  if (sm.total == 0)
    note_->setText(cat_->name().isEmpty()
                       ? tr("No catalog yet: choose one on the left.")
                       : tr("%1 holds no events.").arg(cat_->name()));
  else
    note_->setText(tr("%1 of the %2 events of %3 · %4")
                       .arg(n)
                       .arg(sm.total)
                       .arg(cat_->name())
                       .arg(cat_->filter().text()));
  showStatus();
}

void CatalogStep::showStatus() {
  if (!isVisible())
    return;
  ContextBar *bar = ContextBar::forWidget(this);
  if (!bar)
    return;
  bar->setStationVisible(false);
  if (cat_->loading() || cat_->filtering())
    bar->setStatus(tr("reading the catalog"), Pill::Kind::Running);
  else if (cat_->events()->empty())
    bar->setStatus(tr("no catalog"), Pill::Kind::Missing);
  else
    bar->setStatus(tr("%n event(s) kept", nullptr, int(cat_->kept()->size())),
                   Pill::Kind::Ok);
}

void CatalogStep::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  if (!cat_->wanted())
    QMetaObject::invokeMethod(
        cat_, [cat = cat_] { cat->want(); }, Qt::QueuedConnection);
  showStatus();
}

void CatalogStep::exportCsv() {
  if (cat_->kept()->empty())
    return;
  const QString path = ui::pickSaveFile(
      this, ctx_.settings, QStringLiteral("analysis/selection"),
      tr("Save the kept events"), QStringLiteral("catalog_selection.csv"),
      tr("CSV (*.csv)"));
  if (path.isEmpty())
    return;
  int n = 0;
  api::Error e;
  if (cat_->exportCsv(path, &n, &e))
    status_->setText(tr("%n event(s) written to %1.", nullptr, n)
                         .arg(QDir::toNativeSeparators(path)));
  else
    QMessageBox::warning(this, tr("Export"), e.message);
}

void CatalogStep::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    showSelection();
  }
  QWidget::changeEvent(e);
}

// The polygon area in words (it is not typed here: the Map page sends it).
void CatalogStep::showPolygon() {
  if (polygons_.empty()) {
    polyText_->setText(tr("None yet. On the Map page, pick provinces or draw "
                          "a polygon, then press \"Use as catalog filter\"."));
    return;
  }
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
  fetchTitle_->setText(tr("Download from a service"));
  descFetch_->setText(
      tr("The earthquakes of a period and an area from an FDSN event "
         "service (USGS, or another by its address), written as a file "
         "every step reads."));
  fetch_->setText(tr("Download a catalog…"));
  studyFetch_->setText(tr("Download a catalog…"));
  studyOwn_->setText(tr("Use my own file…"));
  sparseFetch_->setText(tr("Download a fuller catalog…"));
  const QString fetchHelp =
      tr("Asks an FDSN event service for the earthquakes of a period and an "
         "area. With a study open the file goes into the study folder and "
         "becomes the study's catalog; without one it goes into a folder "
         "you choose and is read here. AFAD's own service returns only the "
         "latest 1000 earthquakes: for a dense AFAD catalog, export the "
         "period from its website and use the file.");
  for (QPushButton *b : {fetch_, studyFetch_, sparseFetch_})
    b->setToolTip(ui::helpText(fetchHelp));
  studyOwn_->setToolTip(ui::helpText(
      tr("Makes a catalog file of your own (an AFAD export as CSV, plain or "
         ".gz) the study's catalog: cases are picked from it and every "
         "analysis reads its events from it.")));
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
  showPolygon();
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
