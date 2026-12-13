#include "modules/map/mappage.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimeZone>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "core/appsettings.h"
#include "core/card.h"
#include "core/defaults.h"
#include "core/flowlayout.h"
#include "core/theme.h"
#include "core/ui.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "analysis/provinces.h"
#include "modules/map/quakemap.h"
#include "modules/map/stationinfo.h"
#include "study/catalogs.h"
#include "study/store.h"
#include "studyui/geomap.h"
#include "tdvms/catalog.h"
#include "tdvms/stationdates.h"

namespace skg {

using namespace mapdata;

namespace {

const QString kMinMag = QStringLiteral("map/minMagnitude");
const QString kWindow = QStringLiteral("map/window");
const QString kSpeed = QStringLiteral("map/speed");
const QString kLayers = QStringLiteral("map/layers");
// How many earthquakes of an area are listed for ticking.
constexpr int kAreaRows = 300;

double dayEnd(qint64 day) { return double(day) * 86400.0 + 86399.0; }

QString utc(double epoch, const char *format = "yyyy-MM-dd HH:mm") {
  return QDateTime::fromSecsSinceEpoch(qint64(epoch), QTimeZone::UTC)
      .toString(QLatin1String(format));
}

QIcon playIcon(bool pause, const QColor &ink) {
  QPixmap pm(QSize(32, 32));
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(ink);
  if (pause) {
    p.drawRect(QRectF(8, 6, 6, 20));
    p.drawRect(QRectF(18, 6, 6, 20));
  } else {
    p.drawPolygon(QPolygonF({QPointF(9, 5), QPointF(27, 16), QPointF(9, 27)}));
  }
  return QIcon(pm);
}

QPushButton *chip(QWidget *parent) {
  auto *b = new QPushButton(parent);
  b->setObjectName(QStringLiteral("layerChip"));
  b->setCheckable(true);
  b->setChecked(true);
  return b;
}

} // namespace

QWidget *MapModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new MapPage(ctx, parent);
}

// ---- the histogram ----

YearHistogram::YearHistogram(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("yearHistogram"));
  setMinimumHeight(40);
  setCursor(Qt::PointingHandCursor);
  if (Theme *t = Theme::current())
    connect(t, &Theme::changed, this, qOverload<>(&QWidget::update));
}

void YearHistogram::setCounts(int firstYear, const std::vector<int> &counts) {
  first_ = firstYear;
  counts_ = counts;
  update();
}

void YearHistogram::setPosition(int year, int windowFirstYear) {
  if (year == year_ && windowFirstYear == windowFirst_)
    return;
  year_ = year;
  windowFirst_ = windowFirstYear;
  update();
}

int YearHistogram::yearAt(double x) const {
  if (counts_.empty() || width() <= 0)
    return -1;
  const int k = int(x / width() * double(counts_.size()));
  return k < 0 || k >= int(counts_.size()) ? -1 : first_ + k;
}

void YearHistogram::paintEvent(QPaintEvent *) {
  if (counts_.empty())
    return;
  QPainter p(this);
  const Theme *t = Theme::current();
  const auto col = [t](const char *token, const QColor &fallback) {
    return t ? t->color(QLatin1String(token)) : fallback;
  };
  const QColor now = col("orange", QColor(0xea, 0x58, 0x0c));
  const QColor in = col("accent", QColor(0x25, 0x63, 0xeb));
  const QColor out = col("fieldBorder", QColor(0xcb, 0xd5, 0xe1));
  const int top = *std::max_element(counts_.begin(), counts_.end());
  const double w = double(width()) / double(counts_.size());
  const double gap = w > 6 ? 2.0 : w > 3 ? 1.0 : 0.0;
  p.setPen(Qt::NoPen);
  for (size_t k = 0; k < counts_.size(); ++k) {
    const int year = first_ + int(k);
    const double h =
        std::max(2.0, double(height()) * counts_[k] / std::max(1, top));
    p.setBrush(year == year_                                ? now
               : year >= windowFirst_ && year <= year_ ? in
                                                       : out);
    p.drawRect(QRectF(k * w, height() - h, std::max(1.0, w - gap), h));
  }
}

void YearHistogram::mousePressEvent(QMouseEvent *e) {
  const int y = yearAt(e->position().x());
  if (y >= 0)
    emit yearClicked(y);
}

bool YearHistogram::event(QEvent *e) {
  if (e->type() == QEvent::ToolTip) {
    auto *he = static_cast<QHelpEvent *>(e);
    const int y = yearAt(he->pos().x());
    if (y >= 0) {
      QToolTip::showText(
          he->globalPos(),
          tr("%1: %n earthquake(s)", nullptr, counts_[size_t(y - first_)])
              .arg(y),
          this);
      return true;
    }
  }
  return QWidget::event(e);
}

// ---- the page ----

MapPage::MapPage(AppContext ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx) {
  setObjectName(QStringLiteral("mapPage"));
  Theme *theme = ctx_.theme ? ctx_.theme : Theme::current();

  // The map card: tools and layers in the header, the map, the legend and
  // the time bar.
  mapCard_ = new Card(this);
  mapCard_->setObjectName(QStringLiteral("mapCard"));
  mapCard_->setBodyMargins(0);
  mapCard_->setIcon(QStringLiteral("map"));
  auto *tools = new QFrame(mapCard_);
  tools->setObjectName(QStringLiteral("segmented"));
  auto *tl = new QHBoxLayout(tools);
  tl->setContentsMargins(4, 4, 4, 4);
  tl->setSpacing(4);
  pick_ = new QPushButton(tools);
  pick_->setObjectName(QStringLiteral("mapPick"));
  draw_ = new QPushButton(tools);
  draw_->setObjectName(QStringLiteral("mapDraw"));
  circle_ = new QPushButton(tools);
  circle_->setObjectName(QStringLiteral("mapCircle"));
  polygon_ = new QPushButton(tools);
  polygon_->setObjectName(QStringLiteral("mapPolygon"));
  province_ = new QPushButton(tools);
  province_->setObjectName(QStringLiteral("mapProvince"));
  for (QPushButton *b : {pick_, draw_, circle_, polygon_, province_}) {
    b->setCheckable(true);
    b->setAutoExclusive(true);
    tl->addWidget(b);
  }
  pick_->setChecked(true);
  // Takes the polygon's last vertex back (shown with the Polygon tool).
  undo_ = new QPushButton(tools);
  undo_->setObjectName(QStringLiteral("mapUndoVertex"));
  undo_->setVisible(false);
  undo_->setEnabled(false);
  tl->addWidget(undo_);
  quakeChip_ = chip(mapCard_);
  stationChip_ = chip(mapCard_);
  faultChip_ = chip(mapCard_);
  countryChip_ = chip(mapCard_);
  provinceChip_ = chip(mapCard_);
  provinceChip_->setObjectName(QStringLiteral("mapProvinces"));
  provinceChip_->setChecked(false);
  minMag_ = new QDoubleSpinBox(mapCard_);
  minMag_->setObjectName(QStringLiteral("mapMinMag"));
  minMag_->setRange(0.0, 9.0);
  minMag_->setSingleStep(0.1);
  minMag_->setDecimals(1);
  minMagLabel_ = ui::buddyLabel(QString(), minMag_, mapCard_);
  clear_ = new QPushButton(mapCard_);
  fit_ = new QPushButton(mapCard_);
  fit_->setObjectName(QStringLiteral("mapFit"));
  // The tools, then the layers and the view; the second group goes under
  // the first when the window is narrow.
  auto *bar = new QWidget(mapCard_);
  auto *bl = new FlowLayout(bar, 16, 8);
  bl->addWidget(tools);
  auto *rest = new QWidget(bar);
  auto *rl = new QHBoxLayout(rest);
  rl->setContentsMargins(0, 0, 0, 0);
  rl->setSpacing(8);
  for (QWidget *w : {static_cast<QWidget *>(quakeChip_),
                     static_cast<QWidget *>(stationChip_),
                     static_cast<QWidget *>(faultChip_),
                     static_cast<QWidget *>(countryChip_),
                     static_cast<QWidget *>(provinceChip_)})
    rl->addWidget(w);
  rl->addSpacing(8);
  rl->addWidget(minMagLabel_);
  rl->addWidget(minMag_);
  rl->addWidget(clear_);
  rl->addWidget(fit_);
  bl->addWidget(rest);
  auto *barWrap = new QWidget(mapCard_);
  auto *bwl = new QVBoxLayout(barWrap);
  bwl->setContentsMargins(16, 12, 16, 10);
  bwl->addWidget(bar);
  mapCard_->body()->setSpacing(0);
  mapCard_->body()->addWidget(barWrap);

  map_ = new QuakeMap(theme, mapCard_);
  map_->setMinimumHeight(360);
  map_->setPlaceholder(QString());
  auto *mapWrap = new QWidget(mapCard_);
  auto *mwl = new QVBoxLayout(mapWrap);
  mwl->setContentsMargins(16, 0, 16, 0);
  mwl->setSpacing(6);
  mwl->addWidget(map_, 1);
  legend_ = new GeoLegend(theme, mapWrap);
  mwl->addWidget(legend_);
  mapCard_->body()->addWidget(mapWrap, 1);
  // A station's box: over the map's top right corner, so that the page
  // keeps its width.
  stationInfo_ = new StationInfo(ctx_, map_);
  stationInfo_->setObjectName(QStringLiteral("mapStationInfo"));
  stationInfo_->setAutoFillBackground(true);
  stationInfo_->hide();
  map_->installEventFilter(this);

  // The time bar.
  hist_ = new YearHistogram(mapCard_);
  play_ = new QPushButton(mapCard_);
  play_->setObjectName(QStringLiteral("playButton"));
  play_->setIconSize(QSize(16, 16));
  slider_ = new QSlider(Qt::Horizontal, mapCard_);
  slider_->setObjectName(QStringLiteral("mapTime"));
  first_ = new QLabel(mapCard_);
  first_->setObjectName(QStringLiteral("mapNote"));
  last_ = new QLabel(mapCard_);
  last_->setObjectName(QStringLiteral("mapNote"));
  date_ = new QLabel(mapCard_);
  date_->setObjectName(QStringLiteral("mapDate"));
  shown_ = new QLabel(mapCard_);
  shown_->setObjectName(QStringLiteral("mapNote"));
  window_ = new QComboBox(mapCard_);
  window_->setObjectName(QStringLiteral("mapWindow"));
  window_->addItem(QString(), int(Window::LastYear));
  window_->addItem(QString(), int(Window::LastFiveYears));
  window_->addItem(QString(), int(Window::All));
  speed_ = new QComboBox(mapCard_);
  speed_->setObjectName(QStringLiteral("mapSpeed"));
  speed_->addItem(QString(), 0.25);
  speed_->addItem(QString(), 1.0);
  speed_->addItem(QString(), 3.0);
  windowLabel_ = ui::buddyLabel(QString(), window_, mapCard_);
  speedLabel_ = ui::buddyLabel(QString(), speed_, mapCard_);
  auto *timeBar = new QWidget(mapCard_);
  auto *tbl = new QVBoxLayout(timeBar);
  tbl->setContentsMargins(16, 12, 16, 14);
  tbl->setSpacing(6);
  tbl->addWidget(hist_);
  auto *controls = new QHBoxLayout;
  controls->setSpacing(12);
  controls->addWidget(play_);
  auto *sliderBox = new QVBoxLayout;
  sliderBox->setSpacing(2);
  sliderBox->addWidget(slider_);
  auto *ends = new QHBoxLayout;
  ends->addWidget(first_);
  ends->addStretch(1);
  ends->addWidget(last_);
  sliderBox->addLayout(ends);
  controls->addLayout(sliderBox, 1);
  auto *dateBox = new QVBoxLayout;
  dateBox->setSpacing(0);
  dateBox->addWidget(date_);
  dateBox->addWidget(shown_);
  controls->addLayout(dateBox);
  for (auto [label, box] : {std::pair<QLabel *, QComboBox *>{windowLabel_,
                                                             window_},
                            {speedLabel_, speed_}}) {
    auto *l = new QVBoxLayout;
    l->setSpacing(2);
    l->addWidget(label);
    l->addWidget(box);
    controls->addLayout(l);
  }
  tbl->addLayout(controls);
  mapCard_->body()->addWidget(timeBar);

  // Selected earthquakes.
  selCard_ = new Card(this);
  selCard_->setObjectName(QStringLiteral("selectedCard"));
  addCases_ = new QPushButton(selCard_);
  addCases_->setObjectName(QStringLiteral("addAsCases"));
  ui::setLook(addCases_, ui::Look::Primary);
  selCard_->addAction(addCases_);
  selEmpty_ = new QLabel(selCard_);
  selEmpty_->setObjectName(QStringLiteral("cardText"));
  selEmpty_->setWordWrap(true);
  selRows_ = new QWidget(selCard_);
  selRowsLayout_ = new QVBoxLayout(selRows_);
  selRowsLayout_->setContentsMargins(0, 0, 0, 0);
  selRowsLayout_->setSpacing(0);
  selCard_->body()->addWidget(selEmpty_);
  selCard_->body()->addWidget(selRows_);
  selCard_->body()->addStretch(1);

  // The drawn area.
  areaCard_ = new Card(this);
  areaCard_->setObjectName(QStringLiteral("areaCard"));
  useFilter_ = new QPushButton(areaCard_);
  useFilter_->setObjectName(QStringLiteral("useAsCatalogFilter"));
  ui::setLook(useFilter_, ui::Look::Dark);
  areaCard_->addAction(useFilter_);
  areaEmpty_ = new QLabel(areaCard_);
  areaEmpty_->setObjectName(QStringLiteral("cardText"));
  areaEmpty_->setWordWrap(true);
  areaBody_ = new QWidget(areaCard_);
  auto *abl = new QVBoxLayout(areaBody_);
  abl->setContentsMargins(0, 0, 0, 0);
  areaWhat_ = new QLabel(areaBody_);
  areaWhat_->setObjectName(QStringLiteral("areaWhat"));
  areaWhat_->setWordWrap(true);
  areaWhat_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  abl->addWidget(areaWhat_);
  auto *tiles = new QGridLayout;
  tiles->setSpacing(10);
  for (int i = 0; i < 4; ++i) {
    auto *tile = new QFrame(areaBody_);
    tile->setObjectName(QStringLiteral("miniTile"));
    auto *l = new QVBoxLayout(tile);
    l->setContentsMargins(10, 8, 10, 8);
    l->setSpacing(2);
    tileCaption_[i] = new QLabel(tile);
    tileCaption_[i]->setObjectName(QStringLiteral("miniTileCaption"));
    tileValue_[i] = new QLabel(tile);
    tileValue_[i]->setObjectName(QStringLiteral("miniTileValue"));
    tileValue_[i]->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->addWidget(tileCaption_[i]);
    l->addWidget(tileValue_[i]);
    tiles->addWidget(tile, 0, i);
  }
  abl->addLayout(tiles);
  areaList_ = new QListWidget(areaBody_);
  areaList_->setObjectName(QStringLiteral("areaQuakes"));
  areaList_->setMinimumHeight(160);
  areaList_->setMaximumHeight(240);
  abl->addWidget(areaList_);
  areaNote_ = new QLabel(areaBody_);
  areaNote_->setObjectName(QStringLiteral("mapNote"));
  areaNote_->setWordWrap(true);
  abl->addWidget(areaNote_);
  areaCard_->body()->addWidget(areaEmpty_);
  areaCard_->body()->addWidget(areaBody_);
  areaCard_->body()->addStretch(1);

  auto *below = new QGridLayout;
  below->setSpacing(20);
  below->addWidget(selCard_, 0, 0);
  below->addWidget(areaCard_, 0, 1);
  below->setColumnStretch(0, 1);
  below->setColumnStretch(1, 1);

  credits_ = new QLabel(this);
  credits_->setObjectName(QStringLiteral("mapNote"));
  credits_->setWordWrap(true);

  auto *content = new QWidget(this);
  auto *cl = new QVBoxLayout(content);
  cl->setContentsMargins(0, 0, 0, 0);
  cl->setSpacing(20);
  cl->addWidget(mapCard_, 1);
  cl->addLayout(below);
  cl->addWidget(credits_);
  auto *scroll = new QScrollArea(this);
  scroll->setWidget(content);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(scroll);

  // ---- settings ----
  QSettings *s = ctx_.settings;
  minMag_->setValue(s ? s->value(kMinMag, 4.0).toDouble() : 4.0);
  window_->setCurrentIndex(std::max(
      0, window_->findData(s ? s->value(kWindow, int(Window::LastFiveYears))
                                   .toInt()
                             : int(Window::LastFiveYears))));
  speed_->setCurrentIndex(
      std::max(0, speed_->findData(s ? s->value(kSpeed, 1.0).toDouble() : 1.0)));
  if (s) {
    const QString layers = s->value(kLayers, QStringLiteral("qsfc")).toString();
    quakeChip_->setChecked(layers.contains(QLatin1Char('q')));
    stationChip_->setChecked(layers.contains(QLatin1Char('s')));
    faultChip_->setChecked(layers.contains(QLatin1Char('f')));
    countryChip_->setChecked(layers.contains(QLatin1Char('c')));
    provinceChip_->setChecked(layers.contains(QLatin1Char('p')));
  }
  map_->setWindow(window());
  map_->setSpeed(speed());
  map_->setMinMagnitude(minMag_->value());
  map_->setLayers(quakeChip_->isChecked(), stationChip_->isChecked());
  map_->setBaseLayers(countryChip_->isChecked(), faultChip_->isChecked());
  map_->setProvincesShown(provinceChip_->isChecked());

  // ---- behaviour ----
  for (auto [button, tool] :
       {std::pair<QPushButton *, QuakeMap::Tool>{pick_, QuakeMap::Tool::Pick},
        {draw_, QuakeMap::Tool::Area},
        {circle_, QuakeMap::Tool::Circle},
        {polygon_, QuakeMap::Tool::Polygon},
        {province_, QuakeMap::Tool::Province}})
    connect(button, &QPushButton::toggled, this, [this, t = tool](bool on) {
      if (on)
        setTool(t);
    });
  connect(undo_, &QPushButton::clicked, map_, &QuakeMap::undoVertex);
  connect(map_, &QuakeMap::drawingChanged, this, [this] {
    undo_->setEnabled(!map_->pendingPolygon().isEmpty());
  });
  connect(map_, &QuakeMap::shapeDrawn, this,
          [this](const MapArea &a) { setShape(a); });
  connect(map_, &QuakeMap::provinceClicked, this, &MapPage::toggleProvince);
  connect(map_, &QuakeMap::stationClicked, this, &MapPage::showStation);
  connect(stationInfo_, &StationInfo::closeRequested, this,
          [this] { showStation(-1); });
  const auto saveLayers = [this] {
    map_->setLayers(quakeChip_->isChecked(), stationChip_->isChecked());
    map_->setBaseLayers(countryChip_->isChecked(), faultChip_->isChecked());
    map_->setProvincesShown(provinceChip_->isChecked());
    if (ctx_.settings) {
      QString l;
      if (quakeChip_->isChecked())
        l += QLatin1Char('q');
      if (stationChip_->isChecked())
        l += QLatin1Char('s');
      if (faultChip_->isChecked())
        l += QLatin1Char('f');
      if (countryChip_->isChecked())
        l += QLatin1Char('c');
      if (provinceChip_->isChecked())
        l += QLatin1Char('p');
      ctx_.settings->setValue(kLayers, l);
    }
    refreshTime();
  };
  for (QPushButton *b :
       {quakeChip_, stationChip_, faultChip_, countryChip_, provinceChip_})
    connect(b, &QPushButton::toggled, this, saveLayers);
  connect(minMag_, &QDoubleSpinBox::valueChanged, this, [this](double m) {
    if (ctx_.settings)
      ctx_.settings->setValue(kMinMag, m);
    map_->setMinMagnitude(m);
    refreshFilter();
  });
  connect(clear_, &QPushButton::clicked, this, [this] {
    selected_.clear();
    map_->cancelDrawing();
    setShape(std::nullopt);
    refreshSelection();
  });
  connect(fit_, &QPushButton::clicked, map_, &QuakeMap::fitData);
  connect(map_, &QuakeMap::quakeClicked, this, &MapPage::toggleQuake);
  connect(map_, &QuakeMap::areaDrawn, this,
          [this](const GeoBox &b) { setArea(b); });
  connect(hist_, &YearHistogram::yearClicked, this, [this](int year) {
    const double end = double(
        QDateTime(QDate(year, 12, 31), QTime(23, 59, 59), QTimeZone::UTC)
            .toSecsSinceEpoch());
    setTime(std::min(end, dayEnd(slider_->maximum())));
  });
  connect(slider_, &QSlider::valueChanged, this, [this](int day) {
    if (!timer_.isActive())
      setTime(dayEnd(day));
  });
  connect(window_, &QComboBox::currentIndexChanged, this, [this] {
    if (ctx_.settings)
      ctx_.settings->setValue(kWindow, int(window()));
    map_->setWindow(window());
    refreshTime();
    refreshArea();
  });
  connect(speed_, &QComboBox::currentIndexChanged, this, [this] {
    if (ctx_.settings)
      ctx_.settings->setValue(kSpeed, speed());
    map_->setSpeed(speed());
  });
  timer_.setInterval(50);
  connect(&timer_, &QTimer::timeout, this, &MapPage::step);
  connect(play_, &QPushButton::clicked, this,
          [this] { setPlaying(!timer_.isActive()); });
  connect(addCases_, &QPushButton::clicked, this, &MapPage::addAsCases);
  connect(useFilter_, &QPushButton::clicked, this,
          &MapPage::useAsCatalogFilter);
  connect(areaList_, &QListWidget::itemChanged, this,
          [this](QListWidgetItem *item) {
            const int i = item->data(Qt::UserRole).toInt();
            const bool on = item->checkState() == Qt::Checked;
            if (on != selected_.contains(i))
              toggleQuake(i);
          });
  if (ctx_.study)
    connect(ctx_.study, &study::StudyStore::changed, this, [this] {
      if (shownOnce_ && studyKey() != loadedKey_)
        reload();
    });
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if (id != QLatin1String("map"))
                return;
              if (const auto a = MapArea::fromArgs(args))
                setShape(*a);
            });
  if (theme)
    connect(theme, &Theme::changed, this, [this] { retranslate(); });

  retranslate();
  refreshSelection();
  refreshArea();
}

void MapPage::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  syncFaultSource(true); // the Settings may have changed it
  if (shownOnce_)
    return;
  shownOnce_ = true;
  // Read when first shown, not while the application starts.
  QTimer::singleShot(0, this, [this] { reload(); });
}

void MapPage::syncFaultSource(bool load) {
  if (load)
    map_->setFaultSource(
        ctx_.settings ? ctx_.settings
                            ->value(QLatin1String(
                                appsettings::kMtaFaultsFileKey))
                            .toString()
                      : QString());
  const bool mta = !map_->faultSource().isEmpty() &&
                   map_->faultSourceError().isEmpty();
  faultChip_->setText(mta ? tr("― Faults (MTA)") : tr("― Faults"));
  QString help =
      mta ? tr("Shows or hides the faults of the MTA Active Fault Map "
               "(2013), read from the file chosen in the Settings: drawn by "
               "activity, named under the pointer, described on a click.")
          : tr("Shows or hides the fault layer shipped with the "
               "application (EFSM20 seismogenic sources). Choose your copy "
               "of the MTA Active Fault Map in the Settings to draw it "
               "instead.");
  if (!map_->faultSourceError().isEmpty())
    help += QLatin1Char(' ') + tr("The MTA file chosen in the Settings "
                                  "could not be read: %1")
                                   .arg(map_->faultSourceError());
  ui::setHelp(faultChip_, help);
}

QString MapPage::studyKey() const {
  if (!ctx_.study || !ctx_.study->isOpen())
    return QStringLiteral("builtin");
  const study::Study &s = ctx_.study->study();
  QString key = s.catalog.isEmpty()
                    ? QStringLiteral("builtin")
                    : s.catalogPath() + QLatin1Char('|') +
                          QString::number(s.catalogUtcOffsetHours);
  for (const study::ExtraStation &x : s.extraStations)
    key += QLatin1Char('|') + x.network + QLatin1Char('.') + x.code;
  return key;
}

void MapPage::reload(bool wait) {
  const QString key = studyKey();
  loadedKey_ = key;
  showStation(-1); // the station list is read again
  // The stations: quick to read.
  QList<study::ExtraStation> extra;
  if (ctx_.study && ctx_.study->isOpen())
    extra = ctx_.study->study().extraStations;
  stations_ = mapStations(tdvms::loadStations(),
                          tdvms::StationDates::shared(), extra);
  const bool studyCatalog = ctx_.study && ctx_.study->isOpen() &&
                            !ctx_.study->study().catalog.isEmpty();
  if (!studyCatalog) {
    const study::BuiltInCatalog b = study::builtInCatalog();
    take(study::builtInEvents(),
         tr("built-in list (M ≥ %1 · %2–%3)")
             .arg(b.minMagnitude, 0, 'f', 1)
             .arg(b.first.year())
             .arg(b.last.year()));
    return;
  }
  const study::Study &s = ctx_.study->study();
  const QString path = s.catalogPath();
  const double offset = s.catalogUtcOffsetHours;
  const QString name = QFileInfo(path).fileName();
  const auto read = [path, offset] {
    return analysis::loadEvents(path, offset);
  };
  if (wait || !ctx_.jobs) {
    try {
      take(read(), tr("the study's catalog (%1)").arg(name));
    } catch (const std::exception &e) {
      take(study::builtInEvents(),
           tr("built-in list: the study's catalog cannot be read (%1)")
               .arg(QString::fromUtf8(e.what())));
    }
    return;
  }
  // A dense catalog takes seconds to read: as a job.
  loading_ = true;
  retranslate();
  auto result = std::make_shared<std::vector<analysis::Event>>();
  auto error = std::make_shared<QString>();
  QPointer<MapPage> self(this);
  Job *job = ctx_.jobs->add(new TaskJob(
      tr("Read the map's catalog"), QStringLiteral("map"), name,
      [read, result, error](TaskContext &ctx) -> int {
        try {
          *result = read();
          ctx.log(QStringLiteral("%1 events").arg(result->size()));
          return 0;
        } catch (const std::exception &e) {
          *error = QString::fromUtf8(e.what());
          ctx.log(*error);
          return 1;
        }
      }));
  connect(job, &Job::stateChanged, this, [self, job, result, error, name, key] {
    if (!self || job->state() == Job::State::Running ||
        job->state() == Job::State::Queued)
      return;
    if (self->loadedKey_ != key)
      return; // a later reload took over
    self->loading_ = false;
    if (error->isEmpty() && job->state() == Job::State::Done)
      self->take(std::move(*result),
                 tr("the study's catalog (%1)").arg(name));
    else
      self->take(study::builtInEvents(),
                 tr("built-in list: the study's catalog cannot be read (%1)")
                     .arg(error->isEmpty() ? tr("stopped") : *error));
  });
}

void MapPage::take(std::vector<analysis::Event> events,
                   const QString &source) {
  setPlaying(false);
  // Keep the selection across a reload where the same earthquakes are there.
  QStringList keep;
  for (int i : std::as_const(selected_))
    keep << quakes_.id[size_t(i)];
  quakes_ = QuakeSet::from(std::move(events));
  sourceText_ = source;
  selected_.clear();
  for (const QString &id : std::as_const(keep)) {
    const int i = quakes_.indexOf(id);
    if (i >= 0)
      selected_ << i;
  }
  map_->setData(&quakes_, &stations_);
  map_->setSelection(QSet<int>(selected_.begin(), selected_.end()));
  {
    const QSignalBlocker block(slider_);
    if (quakes_.empty()) {
      slider_->setRange(0, 0);
    } else {
      slider_->setRange(int(std::floor(quakes_.epoch.front() / 86400.0)),
                        int(std::floor(quakes_.epoch.back() / 86400.0)));
    }
  }
  first_->setText(quakes_.empty() ? QString()
                                  : QString::number(quakes_.firstYear));
  last_->setText(quakes_.empty() ? QString()
                                 : QString::number(quakes_.lastYear));
  map_->fitData();
  refreshFilter();
  setTime(quakes_.empty() ? 0 : dayEnd(slider_->maximum()));
  refreshSelection();
  retranslate();
}

Window MapPage::window() const {
  return Window(window_->currentData().toInt());
}

double MapPage::speed() const { return speed_->currentData().toDouble(); }

void MapPage::setTime(double epoch) {
  t_ = epoch;
  {
    const QSignalBlocker block(slider_);
    slider_->setValue(int(std::floor(epoch / 86400.0)));
  }
  map_->setTime(epoch);
  refreshTime();
  if (!timer_.isActive())
    refreshArea();
}

void MapPage::setPlaying(bool on) {
  if (on == timer_.isActive())
    return;
  if (on) {
    if (quakes_.empty())
      return;
    // From the start again when at the end.
    if (slider_->value() >= slider_->maximum())
      setTime(dayEnd(slider_->minimum()));
    clock_.start();
    timer_.start();
  } else {
    timer_.stop();
    refreshArea();
  }
  retranslate();
}

void MapPage::step() {
  const double dt = std::min(0.25, clock_.restart() / 1000.0);
  double t = t_ + speed() * dt * kSecondsPerYear;
  const double end = dayEnd(slider_->maximum());
  if (t >= end) {
    t = end;
    setTime(t);
    setPlaying(false);
    return;
  }
  setTime(t);
}

void MapPage::refreshFilter() {
  const double m = minMag_->value();
  const int n = quakes_.size();
  cumulative_.assign(size_t(n + 1), 0);
  for (int i = 0; i < n; ++i)
    cumulative_[size_t(i + 1)] =
        cumulative_[size_t(i)] + (quakes_.mag[size_t(i)] >= m ? 1 : 0);
  hist_->setCounts(quakes_.firstYear, yearHistogram(quakes_, m));
  refreshTime();
  refreshArea();
}

void MapPage::refreshTime() {
  const QDateTime at =
      QDateTime::fromSecsSinceEpoch(qint64(t_), QTimeZone::UTC);
  const QLocale locale(defaults::figureLanguage(ctx_.settings) ==
                               QLatin1String("tr")
                           ? QLocale::Turkish
                           : QLocale::English);
  date_->setText(quakes_.empty()
                     ? QStringLiteral("—")
                     : locale.toString(at.date(), QStringLiteral("MMM yyyy")));
  const double from = windowStart(t_, window());
  const auto [b, e] = quakes_.range(from, t_);
  const int nq =
      quakeChip_->isChecked() && !cumulative_.empty()
          ? cumulative_[size_t(e)] - cumulative_[size_t(b)]
          : 0;
  int ns = 0;
  if (stationChip_->isChecked()) {
    const qint64 day = at.date().toJulianDay();
    for (const MapStation &s : stations_)
      ns += s.at(day) != Operating::No ? 1 : 0;
  }
  shown_->setText(tr("%n earthquake(s)", nullptr, nq) + QStringLiteral(" · ") +
                  tr("%n station(s) shown", nullptr, ns));
  const int windowFirst =
      std::isfinite(from) ? QDateTime::fromSecsSinceEpoch(
                                qint64(std::max(from, -6.0e10)), QTimeZone::UTC)
                                .date()
                                .year()
                          : quakes_.firstYear;
  hist_->setPosition(at.date().year(), windowFirst);
}

void MapPage::toggleQuake(int index) {
  if (index < 0 || index >= quakes_.size())
    return;
  if (selected_.contains(index))
    selected_.removeAll(index);
  else
    selected_ << index;
  refreshSelection();
}

std::optional<GeoBox> MapPage::area() const {
  if (!shape_)
    return std::nullopt;
  return shape_->bounds();
}

void MapPage::setArea(const std::optional<GeoBox> &box) {
  setShape(box ? std::optional<MapArea>(MapArea::rect(*box)) : std::nullopt);
}

void MapPage::setShape(const std::optional<MapArea> &area) {
  shape_ = area && area->valid() ? area : std::nullopt;
  // The picked provinces follow: those named by a provinces area (also one
  // that comes back through the Navigator), else none.
  provinces_.clear();
  if (shape_ && shape_->kind == MapArea::Kind::Provinces) {
    const auto &all = analysis::provinces();
    for (const QString &name : std::as_const(shape_->provinces))
      for (size_t i = 0; i < all.size(); ++i)
        if (all[i].name == name) {
          provinces_ << int(i);
          break;
        }
  }
  map_->setArea(shape_);
  refreshArea();
}

void MapPage::toggleProvince(int index) {
  const auto &all = analysis::provinces();
  if (index < 0 || index >= int(all.size()))
    return;
  QList<int> picked = provinces_;
  if (picked.contains(index))
    picked.removeAll(index);
  else
    picked << index;
  if (picked.isEmpty()) {
    setShape(std::nullopt);
    return;
  }
  MapArea a;
  a.kind = MapArea::Kind::Provinces;
  for (int i : std::as_const(picked)) {
    const analysis::Province &p = all[size_t(i)];
    a.provinces << p.name;
    a.rings.insert(a.rings.end(), p.rings.begin(), p.rings.end());
  }
  setShape(a);
}

void MapPage::setTool(QuakeMap::Tool tool) {
  map_->setTool(tool);
  undo_->setVisible(tool == QuakeMap::Tool::Polygon);
  undo_->setEnabled(false);
  // Provinces are picked where they can be seen.
  map_->setProvincesShown(provinceChip_->isChecked() ||
                          tool == QuakeMap::Tool::Province);
  if (tool != QuakeMap::Tool::Pick)
    showStation(-1);
}

void MapPage::showStation(int index) {
  if (index < 0 || index >= int(stations_.size())) {
    stationInfo_->setStation(nullptr, t_);
    stationInfo_->hide();
    return;
  }
  stationInfo_->setStation(&stations_[size_t(index)], t_);
  stationInfo_->show();
  stationInfo_->raise();
  placeStationInfo();
}

void MapPage::placeStationInfo() {
  if (!stationInfo_->isVisible())
    return;
  constexpr int kMargin = 12;
  const int w = std::min(std::max(260, stationInfo_->sizeHint().width()),
                         std::max(120, map_->width() - 2 * kMargin));
  const int h = std::min(stationInfo_->heightForWidth(w) > 0
                             ? stationInfo_->heightForWidth(w)
                             : stationInfo_->sizeHint().height(),
                         std::max(80, map_->height() - 2 * kMargin));
  stationInfo_->setGeometry(map_->width() - w - kMargin, kMargin, w, h);
}

bool MapPage::eventFilter(QObject *o, QEvent *e) {
  if (o == map_ && e->type() == QEvent::Resize)
    placeStationInfo();
  return QWidget::eventFilter(o, e);
}

std::vector<int> MapPage::quakesInArea() const {
  if (!shape_)
    return {};
  std::vector<int> in =
      quakesInBox(quakes_, shape_->bounds(), t_, window(), minMag_->value());
  if (shape_->kind != MapArea::Kind::Rect)
    std::erase_if(in, [this](int i) {
      return !shape_->contains(quakes_.lat[size_t(i)], quakes_.lon[size_t(i)]);
    });
  return in;
}

void MapPage::refreshSelection() {
  map_->setSelection(QSet<int>(selected_.begin(), selected_.end()));
  selCard_->setHint(tr("(%1)").arg(selected_.size()));
  selEmpty_->setVisible(selected_.isEmpty());
  addCases_->setEnabled(!selected_.isEmpty());
  // The rows again (a selection is short).
  while (QLayoutItem *item = selRowsLayout_->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  for (int i : std::as_const(selected_)) {
    const size_t k = size_t(i);
    auto *row = new QFrame(selRows_);
    row->setObjectName(QStringLiteral("selectedQuake"));
    auto *rl = new QHBoxLayout(row);
    rl->setContentsMargins(0, 8, 0, 8);
    rl->setSpacing(12);
    auto *pill = new QLabel(
        tr("M %1").arg(double(quakes_.mag[k]), 0, 'f', 1), row);
    pill->setObjectName(QStringLiteral("magPill"));
    auto *text = new QVBoxLayout;
    text->setSpacing(1);
    auto *place = new QLabel(quakes_.place[k].isEmpty() ? tr("(no place name)")
                                                        : quakes_.place[k],
                             row);
    place->setObjectName(QStringLiteral("selectedPlace"));
    const NearCount near = stationsNear(stations_, quakes_.lat[k],
                                        quakes_.lon[k], quakes_.epoch[k]);
    auto *line = new QLabel(
        tr("%1 UTC · %2 km · operating stations within 100 km: %3")
            .arg(utc(quakes_.epoch[k]))
            .arg(double(quakes_.depth[k]), 0, 'f', 1)
            .arg(near.text()),
        row);
    line->setObjectName(QStringLiteral("mapNote"));
    line->setWordWrap(true);
    text->addWidget(place);
    text->addWidget(line);
    auto *remove = new QPushButton(QStringLiteral("✕"), row);
    remove->setObjectName(QStringLiteral("removeQuake"));
    ui::setCompact(remove);
    remove->setAccessibleName(tr("Remove from the selection"));
    remove->setToolTip(tr("Remove from the selection"));
    connect(remove, &QPushButton::clicked, this,
            [this, i] { toggleQuake(i); });
    rl->addWidget(pill, 0, Qt::AlignTop);
    rl->addLayout(text, 1);
    rl->addWidget(remove, 0, Qt::AlignTop);
    selRowsLayout_->addWidget(row);
  }
  // The area's ticks follow.
  const QSignalBlocker block(areaList_);
  for (int r = 0; r < areaList_->count(); ++r) {
    QListWidgetItem *item = areaList_->item(r);
    item->setCheckState(selected_.contains(item->data(Qt::UserRole).toInt())
                            ? Qt::Checked
                            : Qt::Unchecked);
  }
}

void MapPage::refreshArea() {
  areaEmpty_->setVisible(!shape_);
  areaBody_->setVisible(bool(shape_));
  useFilter_->setEnabled(bool(shape_));
  if (!shape_) {
    areaList_->clear();
    return;
  }
  const GeoBox b = shape_->bounds();
  switch (shape_->kind) {
  case MapArea::Kind::Rect:
    areaWhat_->setText(tr("Rectangle"));
    break;
  case MapArea::Kind::Circle:
    areaWhat_->setText(tr("Circle: %1 km around %2° N, %3° E")
                           .arg(shape_->radiusKm, 0, 'f',
                                shape_->radiusKm < 10 ? 1 : 0)
                           .arg(shape_->lat, 0, 'f', 2)
                           .arg(shape_->lon, 0, 'f', 2));
    break;
  case MapArea::Kind::Polygon:
    areaWhat_->setText(
        tr("Polygon of %n vertices", nullptr,
           int(shape_->rings.empty() ? 0 : shape_->rings.front().size())));
    break;
  case MapArea::Kind::Provinces:
    areaWhat_->setText(tr("Provinces (%1): %2")
                           .arg(shape_->provinces.size())
                           .arg(shape_->name()));
    break;
  }
  tileValue_[0]->setText(tr("%1–%2° N")
                             .arg(b.latMin, 0, 'f', 2)
                             .arg(b.latMax, 0, 'f', 2));
  tileValue_[1]->setText(tr("%1–%2° E")
                             .arg(b.lonMin, 0, 'f', 2)
                             .arg(b.lonMax, 0, 'f', 2));
  const std::vector<int> in = quakesInArea();
  tileValue_[2]->setText(QString::number(in.size()));
  int nStations = 0;
  for (const MapStation &st : stations_)
    nStations += shape_->contains(st.lat, st.lon) ? 1 : 0;
  tileValue_[3]->setText(QString::number(nStations));
  const QSignalBlocker block(areaList_);
  areaList_->clear();
  const int shown = std::min<int>(kAreaRows, int(in.size()));
  for (int r = 0; r < shown; ++r) {
    const size_t k = size_t(in[size_t(r)]);
    auto *item = new QListWidgetItem(
        QStringLiteral("M %1   %2   %3")
            .arg(double(quakes_.mag[k]), 0, 'f', 1)
            .arg(utc(quakes_.epoch[k], "yyyy-MM-dd"))
            .arg(quakes_.place[k]),
        areaList_);
    item->setData(Qt::UserRole, in[size_t(r)]);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
    item->setCheckState(selected_.contains(in[size_t(r)]) ? Qt::Checked
                                                          : Qt::Unchecked);
  }
  areaNote_->setText(
      (int(in.size()) > shown
           ? tr("The %1 largest of %2 are listed. ").arg(shown).arg(in.size())
           : QString()) +
      tr("The list holds the earthquakes the time bar shows that pass the "
         "magnitude filter."));
}

void MapPage::addAsCases() {
  if (selected_.isEmpty())
    return;
  if (!ctx_.study || !ctx_.study->isOpen()) {
    QMessageBox box(QMessageBox::Information, tr("Add as cases"),
                    tr("Cases belong to a study. Make a new study (or open "
                       "one) first; then pick the earthquakes again and add "
                       "them."),
                    QMessageBox::Cancel, this);
    QPushButton *make = box.addButton(tr("New study…"), QMessageBox::AcceptRole);
    box.setObjectName(QStringLiteral("needStudy"));
    box.exec();
    if (box.clickedButton() == make && ctx_.nav)
      ctx_.nav->show(kNavNewStudy);
    return;
  }
  QList<int> order = selected_;
  std::sort(order.begin(), order.end(), [this](int a, int b) {
    return quakes_.epoch[size_t(a)] < quakes_.epoch[size_t(b)];
  });
  QVariantList events;
  for (int i : std::as_const(order))
    events << quakes_.eventArgs(i);
  if (ctx_.nav)
    ctx_.nav->show(QStringLiteral("cases"),
                   {{QStringLiteral("addEvents"), events}});
}

void MapPage::useAsCatalogFilter() {
  if (!shape_ || !ctx_.nav)
    return;
  ctx_.nav->show(QStringLiteral("analysis.catalog"), shape_->navArgs());
}

void MapPage::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void MapPage::retranslate() {
  mapCard_->setTitle(tr("Earthquakes and stations"));
  mapCard_->setHint(loading_ ? tr("Reading the study's catalog…")
                             : tr("Catalog: %1").arg(sourceText_));
  pick_->setText(tr("Pick one by one"));
  draw_->setText(tr("Rectangle"));
  circle_->setText(tr("Circle"));
  polygon_->setText(tr("Polygon"));
  province_->setText(tr("Province"));
  undo_->setText(tr("Undo vertex"));
  quakeChip_->setText(tr("● Earthquakes"));
  stationChip_->setText(tr("▲ Stations"));
  countryChip_->setText(tr("Countries"));
  provinceChip_->setText(tr("Provinces"));
  minMagLabel_->setText(tr("M ≥"));
  clear_->setText(tr("Clear the selection"));
  fit_->setText(tr("Show all"));
  windowLabel_->setText(tr("Shown"));
  window_->setItemText(0, tr("last year"));
  window_->setItemText(1, tr("last 5 years"));
  window_->setItemText(2, tr("since the beginning"));
  speedLabel_->setText(tr("Speed"));
  speed_->setItemText(0, tr("3 months / s"));
  speed_->setItemText(1, tr("1 year / s"));
  speed_->setItemText(2, tr("3 years / s"));
  const Theme *t = ctx_.theme ? ctx_.theme : Theme::current();
  const QColor onInverse =
      t ? t->color(QStringLiteral("onInverse")) : QColor(Qt::white);
  play_->setIcon(playIcon(timer_.isActive(), onInverse));
  play_->setToolTip(timer_.isActive() ? tr("Pause") : tr("Play"));
  play_->setAccessibleName(play_->toolTip());
  selCard_->setTitle(tr("Selected earthquakes"));
  addCases_->setText(tr("Add as cases →"));
  selEmpty_->setText(
      tr("Click an earthquake on the map, or draw an area and tick its "
         "earthquakes in the list. Each selected earthquake becomes a case "
         "of the study on the Cases page, where the stations near it that "
         "were operating that day are offered."));
  areaCard_->setTitle(tr("Selected area"));
  refreshArea(); // the area's description
  useFilter_->setText(tr("Use as catalog filter →"));
  areaEmpty_->setText(
      tr("No area yet. Choose a tool above the map: drag a rectangle, drag a "
         "circle from its centre, click the corners of a polygon, or click "
         "provinces. The area becomes a bound on the catalog in the Catalog "
         "step, the Indicators and the Density maps."));
  const char *captions[4] = {QT_TR_NOOP("Latitude"), QT_TR_NOOP("Longitude"),
                             QT_TR_NOOP("Earthquakes"), QT_TR_NOOP("Stations")};
  for (int i = 0; i < 4; ++i)
    tileCaption_[i]->setText(ui::caps(tr(captions[i])));
  credits_->setText(
      tr("Stations and their operating dates: the application's AFAD "
         "list. Earthquakes: the built-in list, or the study's catalog "
         "when it names one."));

  // The legend.
  QList<GeoLegend::Entry> entries;
  GeoLegend::Entry e;
  e.glyph = GeoLegend::Entry::Glyph::Marker;
  e.marker.kind = GeoMarker::Kind::Earthquake;
  e.marker.magnitude = 4.6;
  e.marker.color = t ? t->color(QStringLiteral("orange")) : QColor();
  e.text = tr("last 3 months");
  entries << e;
  e.marker.color = t ? t->color(QStringLiteral("neutralText")) : QColor();
  e.text = tr("older");
  entries << e;
  e.marker = GeoMarker();
  e.marker.kind = GeoMarker::Kind::Station;
  e.marker.state = GeoMarker::State::Used;
  e.marker.color = t ? t->color(QStringLiteral("accent")) : QColor();
  e.text = tr("station operating on that date");
  entries << e;
  e.marker.state = GeoMarker::State::Candidate;
  e.text = tr("operating dates not known");
  entries << e;
  GeoLegend::Entry note;
  note.glyph = GeoLegend::Entry::Glyph::Text;
  note.text = tr("circle size by magnitude");
  entries << note;
  legend_->setEntries(entries);

  ui::setHelp(pick_, tr("A click on an earthquake adds it to the selection "
                        "below, or takes it out again; a click on a station "
                        "shows what is known about it. Drag to move the "
                        "map, turn the wheel to zoom."));
  ui::setHelp(draw_, tr("Drag a rectangle on the map: its earthquakes are "
                        "listed below and it can bound the catalog. The "
                        "right button moves the map meanwhile."));
  ui::setHelp(circle_,
              tr("Press at the centre and drag out the radius (shown in km "
                 "while you drag). The right button moves the map "
                 "meanwhile."));
  ui::setHelp(polygon_,
              tr("Click to add corners; a double click, or a click on the "
                 "first corner, closes the polygon. Backspace or \"Undo "
                 "vertex\" takes the last corner back, Esc drops the "
                 "polygon. Drag to move the map."));
  ui::setHelp(province_,
              tr("Click a province to add it to the area, click it again to "
                 "take it out; several can be picked and the area is their "
                 "union. Drag to move the map."));
  undo_->setToolTip(
      ui::helpText(tr("Takes the polygon's last corner back (Backspace).")));
  ui::setHelp(quakeChip_, tr("Shows or hides the earthquakes."));
  ui::setHelp(stationChip_,
              tr("Shows or hides the stations: those operating at the time "
                 "bar's date, filled; those whose dates are not known, "
                 "hollow."));
  syncFaultSource(false);
  ui::setHelp(countryChip_, tr("Shows or hides the country outlines."));
  ui::setHelp(provinceChip_,
              tr("Shows or hides the outlines of Turkey's 81 provinces "
                 "(Natural Earth); their names appear once the map is "
                 "zoomed in to about %1 km across.")
                  .arg(GeoMap::kProvinceNamesBelowKm, 0, 'f', 0));
  ui::setHelp(minMag_, tr("Only earthquakes of at least this magnitude are "
                          "drawn, counted and listed."));
  clear_->setToolTip(
      ui::helpText(tr("Takes every earthquake out of the selection and "
                      "removes the area.")));
  fit_->setToolTip(ui::helpText(
      tr("Shows every earthquake of the catalog (a double click on the map "
         "does the same).")));
  ui::setHelp(window_, tr("Which earthquakes are drawn behind the time "
                          "bar's date: those of the last year, of the last "
                          "five years, or all since the catalog begins."));
  ui::setHelp(speed_, tr("How much time passes per second while playing."));
  ui::setHelp(slider_, tr("The date the map shows. Drag it, or press play "
                          "to watch the catalog unfold."));
  addCases_->setToolTip(ui::helpText(
      tr("Opens the Cases page with the selected earthquakes, to add them "
         "as cases after you confirm their names, spans and stations.")));
  useFilter_->setToolTip(ui::helpText(
      tr("Opens the Catalog step with this area (rectangle, circle, "
         "polygon or provinces): only the catalog's earthquakes inside it "
         "are kept.")));
}

} // namespace skg
