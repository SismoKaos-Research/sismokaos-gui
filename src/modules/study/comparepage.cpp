#include "modules/study/comparepage.h"
#include "modules/study/casemap.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHelpEvent>
#include <QImage>
#include <QKeyEvent>
#include <QLocale>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QSvgGenerator>
#include <QTableWidget>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>

#include "core/card.h"
#include "core/stepstrip.h"
#include "core/theme.h"
#include "core/ui.h"
#include "jobs/job.h"
#include "jobs/jobmodel.h"
#include "modules/study/runspage.h"
#include "study/store.h"
#include "studyui/contextbar.h"

namespace skg {

using study::Recipe;
using study::ScoreRow;
using study::Series;
using study::Study;

namespace {

constexpr double kHead = 40, kRow = 42;

constexpr int kMostSeries = 8; // the eight colours

// The columns the score table can be sorted by.
const int kSortable[] = {0, 2, 3, 5, 6};

QColor caseColor(const QList<QColor> &colors, const QColor &muted,
                 const QStringList &order, const QString &caseId) {
  const qsizetype i = order.indexOf(caseId);
  if (i < 0 || i >= colors.size())
    return muted;
  return colors[i];
}

// A round step for an axis of about `ticks` divisions.
double niceStep(double range, int ticks) {
  if (!(range > 0))
    return 1.0;
  const double raw = range / ticks;
  const double mag = std::pow(10.0, std::floor(std::log10(raw)));
  for (double m : {1.0, 2.0, 2.5, 5.0, 10.0})
    if (m * mag >= raw)
      return m * mag;
  return 10.0 * mag;
}

QString seriesLabel(const Series &s) {
  return s.station.isEmpty() ? s.caseName
                             : s.caseName + QStringLiteral(" · ") + s.station;
}

} // namespace

// ---------------------------------------------------------------- scores

ScoreTable::ScoreTable(Theme *theme, QWidget *parent)
    : QWidget(parent), theme_(theme) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setFocusPolicy(Qt::StrongFocus);
  connect(theme_, &Theme::changed, this, qOverload<>(&QWidget::update));
}

void ScoreTable::setRows(const QList<ScoreRow> &rows) {
  // The row the keys act on stays on its case and station.
  const QString keep = current_ >= 0 && current_ < rows_.size()
                           ? rows_[current_].caseId + QLatin1Char('|') +
                                 rows_[current_].station
                           : QString();
  rows_ = rows;
  order_.clear();
  for (const ScoreRow &r : rows)
    if (!order_.contains(r.caseId))
      order_ << r.caseId;
  sortRows();
  current_ = -1;
  for (int i = 0; i < int(rows_.size()) && !keep.isEmpty(); ++i)
    if (rows_[i].caseId + QLatin1Char('|') + rows_[i].station == keep)
      current_ = i;
  updateGeometry();
  update();
}

QSize ScoreTable::minimumSizeHint() const {
  return {860, int(kHead + kRow * std::max<qsizetype>(1, rows_.size()) + 10)};
}

QList<double> ScoreTable::columnX() const {
  const double w = width();
  const double bars = std::max(300.0, w - 560.0);
  return {18, 210, 290, 340, 420, 560, 560 + bars / 2.0, 560 + bars};
}

void ScoreTable::sortRows() {
  if (sortColumn_ < 0)
    return;
  const auto value = [this](const ScoreRow &r) -> double {
    switch (sortColumn_) {
    case 2:
      return r.magnitude;
    case 3:
      return r.distanceKm;
    case 5:
      return r.testF1;
    case 6:
      return r.testAuc;
    default:
      return 0;
    }
  };
  std::stable_sort(rows_.begin(), rows_.end(),
                   [&](const ScoreRow &a, const ScoreRow &b) {
                     if (sortColumn_ == 0)
                       return descending_ ? a.caseName > b.caseName
                                          : a.caseName < b.caseName;
                     const double x = value(a), y = value(b);
                     // Missing numbers go last either way.
                     if (std::isnan(x) || std::isnan(y))
                       return !std::isnan(x) && std::isnan(y);
                     return descending_ ? x > y : x < y;
                   });
}

int ScoreTable::rowAt(const QPointF &pos) const {
  if (pos.y() <= kHead)
    return -1;
  const int row = int((pos.y() - kHead) / kRow);
  return row < rows_.size() ? row : -1;
}

void ScoreTable::sortBy(int column) {
  if (std::find(std::begin(kSortable), std::end(kSortable), column) ==
      std::end(kSortable))
    return; // station and model are not sort keys
  const QString keep = current_ >= 0 && current_ < rows_.size()
                           ? rows_[current_].caseId + QLatin1Char('|') +
                                 rows_[current_].station
                           : QString();
  descending_ = column == sortColumn_ ? !descending_ : column != 0;
  sortColumn_ = column;
  sortRows();
  current_ = -1;
  for (int i = 0; i < int(rows_.size()) && !keep.isEmpty(); ++i)
    if (rows_[i].caseId + QLatin1Char('|') + rows_[i].station == keep)
      current_ = i;
  update();
}

// Scores made under a warning carry a ⚠ beside the model; hovering the row
// says what it is.
bool ScoreTable::event(QEvent *e) {
  if (e->type() == QEvent::ToolTip) {
    const auto *help = static_cast<QHelpEvent *>(e);
    const int row = help->pos().y() > kHead ? rowAt(help->pos()) : -1;
    if (row >= 0 && row < rows_.size()) {
      QToolTip::showText(help->globalPos(), ui::helpText(rowTip(rows_[row])),
                         this);
      return true;
    }
    // Otherwise the table's own help.
  }
  return QWidget::event(e);
}

QString ScoreTable::rowTip(const ScoreRow &r) {
  const QLocale loc;
  const auto num = [&loc](double v, int decimals) {
    return std::isnan(v) ? QStringLiteral("–") : loc.toString(v, 'f', decimals);
  };
  QStringList lines;
  lines << (r.station.isEmpty()
                ? r.caseName
                : tr("%1, station %2").arg(r.caseName, r.station));
  if (r.reference)
    lines << tr("A reference date (no earthquake).");
  else if (!std::isnan(r.magnitude))
    lines << (std::isnan(r.distanceKm)
                  ? tr("Magnitude %1").arg(num(r.magnitude, 1))
                  : tr("Magnitude %1, %2 km from the station")
                        .arg(num(r.magnitude, 1), num(r.distanceKm, 0)));
  if (r.state != study::CellState::Done || r.bestModel.isEmpty()) {
    lines << tr("No finished run: nothing to score yet.");
  } else {
    lines << tr("Best model on the validation days: %1").arg(r.bestModel);
    lines << tr("Test F1 %1 (baseline %2: %3, difference %4)")
                 .arg(num(r.testF1, 3), r.baselineModel, num(r.baseF1, 3),
                      num(r.testF1 - r.baseF1, 3));
    lines << tr("Test AUC %1 (baseline %2, difference %3)")
                 .arg(num(r.testAuc, 3), num(r.baseAuc, 3),
                      num(r.testAuc - r.baseAuc, 3));
  }
  if (!r.warnings.isEmpty()) {
    lines << tr("These scores were made with:");
    for (const QString &w : r.warnings)
      lines << QStringLiteral("⚠  ") + w;
  }
  return lines.join(QLatin1Char('\n'));
}

void ScoreTable::mousePressEvent(QMouseEvent *e) {
  if (e->position().y() > kHead) {
    current_ = rowAt(e->position());
    update();
    return;
  }
  const QList<double> x = columnX();
  int column = -1;
  for (int i = 0; i < 7; ++i)
    if (e->position().x() >= x[i] && e->position().x() < x[i + 1])
      column = i;
  sortBy(column);
}

void ScoreTable::mouseDoubleClickEvent(QMouseEvent *e) {
  const int row = rowAt(e->position());
  if (row >= 0) {
    current_ = row;
    update();
    emit rowActivated(rows_[row]);
  }
}

void ScoreTable::keyPressEvent(QKeyEvent *e) {
  const int n = int(std::size(kSortable));
  int at = -1;
  for (int i = 0; i < n; ++i)
    if (kSortable[i] == sortColumn_)
      at = i;
  switch (e->key()) {
  case Qt::Key_Left:
    if (at > 0)
      sortBy(kSortable[at - 1]);
    return;
  case Qt::Key_Right:
    if (at < n - 1)
      sortBy(kSortable[at + 1]);
    return;
  case Qt::Key_Space:
    if (sortColumn_ >= 0)
      sortBy(sortColumn_); // the other way round
    return;
  case Qt::Key_Up:
    current_ = std::max(rows_.isEmpty() ? -1 : 0, current_ - 1);
    update();
    return;
  case Qt::Key_Down:
    current_ = std::min(int(rows_.size()) - 1, current_ + 1);
    update();
    return;
  case Qt::Key_Return:
  case Qt::Key_Enter:
    if (current_ >= 0 && current_ < rows_.size())
      emit rowActivated(rows_[current_]);
    return;
  default:
    QWidget::keyPressEvent(e);
  }
}

void ScoreTable::focusInEvent(QFocusEvent *e) {
  QWidget::focusInEvent(e);
  update();
}

void ScoreTable::focusOutEvent(QFocusEvent *e) {
  QWidget::focusOutEvent(e);
  update();
}

void ScoreTable::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const auto col = [this](const char *t) {
    return theme_->color(QLatin1String(t));
  };
  const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
  QPainterPath card;
  card.addRoundedRect(r, 8, 8);
  p.fillPath(card, col("surface"));
  p.setPen(col("border"));
  p.drawPath(card);

  const QList<double> x = columnX();
  const double barW = (x[6] - x[5]) - 150;
  QFont head = font();
  head.setBold(true);
  head.setPointSizeF(head.pointSizeF() * 0.9);
  QFont bold = font();
  bold.setWeight(QFont::DemiBold);
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.9);

  const QStringList heads = {tr("Case"),
                             tr("Station"),
                             tr("M"),
                             tr("Dist. (km)"),
                             tr("Best model"),
                             tr("Test F1  (model over baseline)"),
                             tr("Test AUC  (model over baseline)")};
  p.setFont(head);
  p.setPen(col("muted"));
  for (int i = 0; i < int(heads.size()); ++i) {
    QString text = heads[i];
    if (i == sortColumn_)
      text += descending_ ? QStringLiteral("  ▾") : QStringLiteral("  ▴");
    p.drawText(QRectF(x[i], 4, x[i + 1] - x[i] - 6, kHead - 6),
               Qt::AlignVCenter, text);
  }
  const QColor baseBar =
      theme_->dark() ? QColor(0x5B, 0x66, 0x76) : QColor(0xB4, 0xBC, 0xC8);
  for (int i = 0; i < int(rows_.size()); ++i) {
    const ScoreRow &row = rows_[i];
    const double y = kHead + i * kRow;
    if (i == current_) {
      // The row the keys act on; dotted while the table has the focus.
      p.setPen(hasFocus() ? QPen(col("text"), 1, Qt::DotLine) : QPen(Qt::NoPen));
      p.setBrush(col("surface2"));
      p.drawRoundedRect(QRectF(8, y + 2, width() - 16, kRow - 4), 6, 6);
    }
    p.setPen(col("border"));
    p.drawLine(QPointF(12, y), QPointF(width() - 12, y));
    p.setPen(QPen(col("surface"), 2));
    p.setBrush(caseColor(theme_->seriesColors(), col("muted"), order_,
                         row.caseId));
    if (row.reference) {
      // A reference date: a ring, so it is not told by colour alone.
      p.drawEllipse(QPointF(x[0] + 6, y + kRow / 2), 5.5, 5.5);
      p.setBrush(col("surface"));
      p.setPen(Qt::NoPen);
      p.drawEllipse(QPointF(x[0] + 6, y + kRow / 2), 2.5, 2.5);
    } else {
      p.drawEllipse(QPointF(x[0] + 6, y + kRow / 2), 5.5, 5.5);
    }
    p.setPen(col("text"));
    p.setFont(bold);
    p.drawText(QRectF(x[0] + 20, y, x[1] - x[0] - 26, kRow), Qt::AlignVCenter,
               p.fontMetrics().elidedText(row.caseName, Qt::ElideRight,
                                          int(x[1] - x[0] - 26)));
    p.setFont(font());
    const QString dash = QStringLiteral("–");
    const bool done = row.state == study::CellState::Done;
    MatrixCell state;
    state.state = row.state;
    const QStringList cells = {
        row.station.isEmpty() ? dash : row.station,
        std::isnan(row.magnitude) ? dash
                                  : QString::number(row.magnitude, 'f', 1),
        std::isnan(row.distanceKm) ? dash
                                   : QString::number(row.distanceKm, 'f', 0),
        done ? (row.bestModel.isEmpty() ? dash : row.bestModel) +
                   (row.warnings.isEmpty() ? QString()
                                           : QStringLiteral("  ⚠"))
             : RunMatrix::stateText(state)};
    for (int k = 0; k < 4; ++k) {
      p.setPen(k == 3 && !done ? col("muted") : col("text"));
      p.drawText(QRectF(x[k + 1], y, x[k + 2] - x[k + 1] - 6, kRow),
                 Qt::AlignVCenter, cells[k]);
    }
    const auto pair = [&](double xx, double model, double base) {
      if (std::isnan(model)) {
        p.setPen(col("muted"));
        p.setFont(font());
        p.drawText(QRectF(xx, y, 200, kRow), Qt::AlignVCenter, tr("missing"));
        return;
      }
      const double by = y + 11;
      p.setPen(Qt::NoPen);
      p.setBrush(col("accent"));
      p.drawRoundedRect(QRectF(xx, by, barW * std::clamp(model, 0.0, 1.0), 8),
                        2, 2);
      if (!std::isnan(base)) {
        p.setBrush(baseBar);
        p.drawRoundedRect(
            QRectF(xx, by + 10, barW * std::clamp(base, 0.0, 1.0), 8), 2, 2);
      }
      p.setPen(col("text"));
      p.setFont(bold);
      p.drawText(QRectF(xx + barW + 10, y, 44, kRow), Qt::AlignVCenter,
                 QString::number(model, 'f', 2));
      p.setPen(col("muted"));
      p.setFont(small);
      const double d = model - base;
      p.drawText(QRectF(xx + barW + 52, y, 110, kRow), Qt::AlignVCenter,
                 std::isnan(base) ? tr("no baseline")
                                  : QStringLiteral("%1  (%2%3)")
                                        .arg(base, 0, 'f', 2)
                                        .arg(d >= 0 ? QStringLiteral("+")
                                                    : QStringLiteral("−"))
                                        .arg(std::abs(d), 0, 'f', 2));
    };
    pair(x[5], row.testF1, row.baseF1);
    pair(x[6], row.testAuc, row.baseAuc);
  }
}

// ------------------------------------------------------------------ plot

SeriesPlot::SeriesPlot(Theme *theme, QWidget *parent)
    : QWidget(parent), theme_(theme) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  connect(theme_, &Theme::changed, this, qOverload<>(&QWidget::update));
}

QString SeriesPlot::seriesKey(const Series &s) {
  return s.caseId + QLatin1Char('|') + s.station;
}

QStringList SeriesPlot::hiddenSeries() const {
  QStringList keys(off_.begin(), off_.end());
  keys.sort();
  return keys;
}

void SeriesPlot::setHiddenSeries(const QStringList &keys) {
  off_ = QSet<QString>(keys.begin(), keys.end());
  update();
}

bool SeriesPlot::toggleSeries(const QString &key) {
  bool known = false;
  for (const Series &s : series_)
    known = known || seriesKey(s) == key;
  if (!known)
    return false;
  if (!off_.remove(key))
    off_.insert(key);
  update();
  emit hiddenChanged();
  return true;
}

QList<double> SeriesPlot::days() const {
  QList<double> out;
  for (const Series &s : series_) {
    if (off_.contains(seriesKey(s)))
      continue;
    for (size_t k = 0; k < s.values.size(); ++k)
      if (!std::isnan(s.values[k]))
        out << s.daysBefore[k];
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

bool SeriesPlot::setGuide(double day) {
  const QList<double> all = days();
  if (all.isEmpty()) {
    guide_.reset();
    update();
    return false;
  }
  double best = all.first();
  for (const double d : all)
    if (std::abs(d - day) < std::abs(best - day))
      best = d;
  guide_ = best;
  update();
  return true;
}

void SeriesPlot::clearGuide() {
  guide_.reset();
  byKeys_ = false;
  update();
}

SeriesPlot::Readout SeriesPlot::readout() const {
  Readout out;
  if (!guide_)
    return out;
  out.day = *guide_;
  for (const Series &s : series_) {
    if (off_.contains(seriesKey(s)))
      continue;
    // The series' value on that day, if it has one (within half a day).
    double value = std::numeric_limits<double>::quiet_NaN();
    double nearest = 0.5 + 1e-9;
    for (size_t k = 0; k < s.values.size(); ++k) {
      const double off = std::abs(s.daysBefore[k] - *guide_);
      if (off < nearest && !std::isnan(s.values[k])) {
        nearest = off;
        value = s.values[k];
      }
    }
    out.names << seriesLabel(s);
    out.values << value;
  }
  return out;
}

void SeriesPlot::mouseMoveEvent(QMouseEvent *e) {
  if (plotRect_.width() > 0 &&
      plotRect_.adjusted(-6, -6, 6, 6).contains(e->position())) {
    byKeys_ = false;
    setGuide((e->position().x() - plotRect_.left()) / plotRect_.width() * span_ -
             span_);
  } else if (guide_ && !byKeys_) {
    clearGuide();
  }
  // A name in the legend is a switch: say so with the pointer.
  bool onLegend = false;
  for (const QRectF &r : std::as_const(legend_))
    onLegend = onLegend || r.contains(e->position());
  setCursor(onLegend ? Qt::PointingHandCursor : Qt::ArrowCursor);
  QWidget::mouseMoveEvent(e);
}

void SeriesPlot::mousePressEvent(QMouseEvent *e) {
  for (int i = 0; i < int(legend_.size()) && i < int(series_.size()); ++i)
    if (legend_[i].contains(e->position())) {
      toggleSeries(seriesKey(series_[i]));
      return;
    }
  QWidget::mousePressEvent(e);
}

void SeriesPlot::leaveEvent(QEvent *e) {
  if (guide_ && !byKeys_)
    clearGuide();
  QWidget::leaveEvent(e);
}

void SeriesPlot::keyPressEvent(QKeyEvent *e) {
  const QList<double> all = days();
  if (e->key() == Qt::Key_Escape && guide_) {
    clearGuide();
    return;
  }
  if ((e->key() != Qt::Key_Left && e->key() != Qt::Key_Right) ||
      all.isEmpty()) {
    QWidget::keyPressEvent(e);
    return;
  }
  // From the event backwards on the first press; then point by point.
  qsizetype at = all.size() - 1;
  if (guide_) {
    at = std::lower_bound(all.begin(), all.end(), *guide_ - 1e-9) - all.begin();
    at += e->key() == Qt::Key_Left ? -1 : 1;
  }
  guide_ = all[std::clamp<qsizetype>(at, 0, all.size() - 1)];
  byKeys_ = true;
  update();
}

void SeriesPlot::setSeries(const QList<Series> &series, const QString &column,
                           double spanDays, const QStringList &order,
                           int notDrawn) {
  // Eight colours, in a fixed order; further series are not drawn.
  series_ = series.mid(0, kMostSeries);
  hidden_ = notDrawn + int(series.size() - series_.size());
  column_ = column;
  span_ = std::max(1.0, spanDays);
  order_ = order;
  update();
}

void SeriesPlot::paintEvent(QPaintEvent *) {
  QPainter p(this);
  plotRect_ = QRectF();
  legend_.clear();
  paintPlot(p, QRectF(rect()));
  if (guide_ && plotRect_.width() > 0)
    paintGuide(p);
  if (hasFocus()) { // the keys act on the plot
    p.setPen(QPen(theme_->color(QStringLiteral("accent")), 1, Qt::DotLine));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(rect()).adjusted(3, 3, -3, -3), 7, 7);
  }
}

void SeriesPlot::paintGuide(QPainter &p) const {
  const auto col = [this](const char *t) {
    return theme_->color(QLatin1String(t));
  };
  const Readout r = readout();
  const double x =
      plotRect_.left() + (r.day + span_) / span_ * plotRect_.width();
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(col("muted"), 1));
  p.drawLine(QPointF(x, plotRect_.top()), QPointF(x, plotRect_.bottom()));
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.88);
  QFont bold = small;
  bold.setWeight(QFont::DemiBold);
  const QLocale loc;
  // The day: 0 is the event; before it, a true minus sign.
  const QString day =
      std::abs(r.day) < 1e-9
          ? tr("the event's day")
          : tr("%1%2 days")
                .arg(r.day < 0 ? QStringLiteral("−") : QStringLiteral("+"))
                .arg(loc.toString(std::abs(r.day), 'f',
                                  std::abs(r.day - std::round(r.day)) < 1e-6
                                      ? 0
                                      : 1));
  QStringList lines;
  QList<int> which; // the drawn series, in the readout's order
  for (int i = 0; i < int(series_.size()); ++i)
    if (!off_.contains(seriesKey(series_[i])))
      which << i;
  double width = QFontMetricsF(bold).horizontalAdvance(day);
  for (int k = 0; k < int(r.names.size()); ++k) {
    const QString value = std::isnan(r.values[k])
                              ? QStringLiteral("–")
                              : loc.toString(r.values[k], 'g', 5);
    lines << QStringLiteral("%1   %2").arg(r.names[k], value);
    width = std::max(width,
                     16 + QFontMetricsF(small).horizontalAdvance(lines.last()));
    // The point itself, ringed in the surface colour.
    if (!std::isnan(r.values[k])) {
      const double y = plotRect_.bottom() -
                       (r.values[k] - lo_) / (hi_ - lo_) * plotRect_.height();
      p.setPen(QPen(col("surface"), 2));
      p.setBrush(colors_.value(which.value(k), col("muted")));
      p.drawEllipse(QPointF(x, y), 4.5, 4.5);
    }
  }
  const double h = 12 + 18 * (1 + double(lines.size()));
  const double w = width + 20;
  // Beside the guide, on the side with room.
  double left = x + 12;
  if (left + w > plotRect_.right())
    left = x - 12 - w;
  left = std::max(left, plotRect_.left());
  const QRectF box(left, plotRect_.top() + 6, w, h);
  QColor back = col("surface2");
  p.setPen(col("border"));
  p.setBrush(back);
  p.drawRoundedRect(box, 6, 6);
  p.setPen(col("text"));
  p.setFont(bold);
  p.drawText(QPointF(box.left() + 10, box.top() + 19), day);
  p.setFont(small);
  for (int k = 0; k < int(lines.size()); ++k) {
    const double y = box.top() + 19 + 18 * (k + 1);
    p.setPen(Qt::NoPen);
    p.setBrush(colors_.value(which.value(k), col("muted")));
    p.drawEllipse(QPointF(box.left() + 14, y - 4), 4, 4);
    p.setPen(col("text"));
    p.drawText(QPointF(box.left() + 26, y), lines[k]);
  }
}

void SeriesPlot::paintPlot(QPainter &p, const QRectF &rect,
                           bool forFile) const {
  p.setRenderHint(QPainter::Antialiasing);
  // A figure for a file is light whatever the theme.
  const auto col = [this, forFile](const char *t) {
    return forFile ? Theme::lightColor(QLatin1String(t))
                   : theme_->color(QLatin1String(t));
  };
  if (forFile)
    p.fillRect(rect, Qt::white);
  const QRectF r = rect.adjusted(1, 1, -1, -1);
  QPainterPath card;
  card.addRoundedRect(r, 8, 8);
  p.fillPath(card, col("surface"));
  p.setPen(col("border"));
  p.drawPath(card);
  QFont base = p.font();
  QFont small = base;
  small.setPointSizeF(base.pointSizeF() * 0.88);
  QFont bold = base;
  bold.setWeight(QFont::DemiBold);
  if (series_.isEmpty()) {
    p.setPen(col("muted"));
    p.setFont(base);
    p.drawText(r.adjusted(24, 0, -24, 0), Qt::AlignCenter | Qt::TextWordWrap,
               tr("No series to draw yet.\nRun an indicators or a features "
                  "recipe on the Runs page, then choose it above."));
    return;
  }

  // Each series keeps its colour: by case, and by position when a case has
  // several stations.
  QList<QColor> colors;
  const QList<QColor> palette =
      forFile ? Theme::lightSeriesColors() : theme_->seriesColors();
  bool sameCaseTwice = false;
  for (int i = 0; i < int(series_.size()); ++i)
    for (int j = 0; j < i; ++j)
      sameCaseTwice = sameCaseTwice || series_[i].caseId == series_[j].caseId;
  for (int i = 0; i < int(series_.size()); ++i)
    colors << (sameCaseTwice ? palette[i % palette.size()]
                             : caseColor(palette, col("muted"), order_,
                                         series_[i].caseId));

  // Legend, wrapping to further lines when it is long. On the screen a name
  // is a switch: a hidden series stays listed, struck through, with an open
  // mark (never by colour alone); a file lists only what it draws.
  p.setFont(small);
  QFont struck = small;
  struck.setStrikeOut(true);
  double lx = r.left() + 18, ly = r.top() + 20;
  int shown = 0;
  for (int i = 0; i < int(series_.size()); ++i) {
    const bool off = off_.contains(seriesKey(series_[i]));
    if (!forFile)
      legend_ << QRectF();
    if (off && forFile)
      continue;
    shown += off ? 0 : 1;
    const QString text = seriesLabel(series_[i]);
    const double w = 26 + p.fontMetrics().horizontalAdvance(text) + 22;
    if (lx + w > r.right() - 12 && lx > r.left() + 18) {
      lx = r.left() + 18;
      ly += 18;
    }
    if (off) {
      p.setPen(QPen(col("muted"), 1));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(QPointF(lx + 10, ly), 4, 4);
      p.setFont(struck);
      p.drawText(QPointF(lx + 26, ly + 4), text);
      p.setFont(small);
    } else {
      p.setPen(QPen(colors[i], 2,
                    series_[i].reference ? Qt::DashLine : Qt::SolidLine));
      p.drawLine(QPointF(lx, ly), QPointF(lx + 20, ly));
      p.setPen(col("text"));
      p.drawText(QPointF(lx + 26, ly + 4), text);
    }
    if (!forFile)
      legend_[i] = QRectF(lx - 2, ly - 9, w - 14, 18);
    lx += w;
  }
  if (!forFile)
    colors_ = colors;
  if (hidden_ > 0) {
    p.setPen(col("muted"));
    p.drawText(QPointF(lx, ly + 4),
               tr("+%1 more not drawn (choose with Series)").arg(hidden_));
  }

  const bool direct = shown <= 4;
  const QRectF plot(r.left() + 62, ly + 26,
                    r.width() - 62 - (direct ? 156 : 26),
                    r.bottom() - 46 - (ly + 26));
  if (plot.width() < 40 || plot.height() < 40)
    return;

  double lo = std::numeric_limits<double>::infinity(), hi = -lo;
  for (const Series &s : series_) {
    if (off_.contains(seriesKey(s)))
      continue;
    for (double v : s.values)
      if (!std::isnan(v)) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
      }
  }
  if (!(hi >= lo)) {
    lo = 0;
    hi = 1;
  }
  if (hi == lo) {
    lo -= 0.5;
    hi += 0.5;
  }
  const double ystep = niceStep(hi - lo, 5);
  lo = std::floor(lo / ystep) * ystep;
  hi = std::ceil(hi / ystep) * ystep;
  if (!forFile) { // where the guide and the pointer find things
    plotRect_ = plot;
    lo_ = lo;
    hi_ = hi;
  }
  const auto X = [&](double d) {
    return plot.left() + (d + span_) / span_ * plot.width();
  };
  const auto Y = [&](double v) {
    return plot.bottom() - (v - lo) / (hi - lo) * plot.height();
  };

  // One y axis, recessive grid.
  p.setFont(small);
  const int decimals =
      ystep >= 1 ? 0 : std::min(6, int(std::ceil(-std::log10(ystep))) + 0);
  for (double v = lo; v <= hi + ystep * 0.01; v += ystep) {
    p.setPen(QPen(col("grid"), 1));
    p.drawLine(QPointF(plot.left(), Y(v)), QPointF(plot.right(), Y(v)));
    p.setPen(col("muted"));
    p.drawText(QRectF(r.left(), Y(v) - 9, 54, 18),
               Qt::AlignRight | Qt::AlignVCenter,
               QString::number(v, 'f', decimals));
  }
  // Days on the x axis; a span of a day or two gets fractions, not a row
  // of "-1" and "-0".
  const double xstep = niceStep(span_, 6);
  const int xdecimals =
      xstep >= 1 ? 0 : std::min(3, int(std::ceil(-std::log10(xstep))));
  for (int i = 0; i * xstep <= span_ + 1e-9; ++i) {
    const double d = -i * xstep;
    p.setPen(col("muted"));
    p.drawText(QRectF(X(d) - 30, plot.bottom() + 6, 60, 16), Qt::AlignHCenter,
               i == 0 ? QStringLiteral("0") : QString::number(d, 'f', xdecimals));
  }
  p.drawText(QRectF(plot.left(), plot.bottom() + 24, plot.width(), 16),
             Qt::AlignHCenter, tr("Days before the event"));
  p.save();
  p.translate(r.left() + 14, plot.center().y());
  p.rotate(-90);
  p.drawText(QRectF(-120, -8, 240, 16), Qt::AlignHCenter, column_);
  p.restore();

  // The event, at zero.
  p.setPen(QPen(col("text"), 1.4));
  p.drawLine(QPointF(X(0), plot.top() - 4), QPointF(X(0), plot.bottom()));
  p.setFont(bold);
  p.drawText(QRectF(X(0) - 60, plot.top() - 22, 120, 16), Qt::AlignHCenter,
             tr("event"));

  QList<QPair<double, int>> ends;
  QList<QPair<QPointF, QColor>> dots; // lone values, drawn last
  p.save();
  p.setClipRect(plot.adjusted(-2, -2, 2, 2));
  for (int i = 0; i < int(series_.size()); ++i) {
    const Series &s = series_[i];
    if (off_.contains(seriesKey(s)))
      continue;
    QPainterPath path;
    bool pen = false;
    double lastY = std::numeric_limits<double>::quiet_NaN();
    // A value with no neighbour on either side (a series of one window, or
    // one between two gaps) makes no line: it is drawn as a dot, so that it
    // is seen at all.
    QList<QPointF> lone;
    for (size_t k = 0; k < s.values.size(); ++k) {
      if (std::isnan(s.values[k])) {
        pen = false; // a gap, not a line through it
        continue;
      }
      const QPointF q(X(s.daysBefore[k]), Y(s.values[k]));
      if (pen)
        path.lineTo(q);
      else
        path.moveTo(q);
      const bool next = k + 1 < s.values.size() && !std::isnan(s.values[k + 1]);
      if (!pen && !next)
        lone << q;
      pen = true;
      lastY = q.y();
    }
    p.setPen(QPen(colors[i], 2, s.reference ? Qt::DashLine : Qt::SolidLine,
                  Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    for (const QPointF &q : std::as_const(lone))
      dots << qMakePair(q, colors[i]);
    if (!std::isnan(lastY))
      ends << qMakePair(lastY, i);
  }
  p.restore();
  // Outside the clip: a value on the span's first day sits on the edge.
  p.setPen(Qt::NoPen);
  for (const auto &[q, c] : std::as_const(dots)) {
    p.setBrush(c);
    p.drawEllipse(q, 4, 4);
  }
  if (direct) {
    // Names at the line ends, in ink, nudged apart.
    std::sort(ends.begin(), ends.end());
    double prev = -1e9;
    p.setFont(small);
    for (const auto &e : ends) {
      const double y = std::max(e.first, prev + 14);
      prev = y;
      p.setPen(Qt::NoPen);
      p.setBrush(colors[e.second]);
      p.drawEllipse(QPointF(X(0) + 10, y), 4, 4);
      p.setPen(col("text"));
      p.drawText(QPointF(X(0) + 19, y + 4),
                 p.fontMetrics().elidedText(seriesLabel(series_[e.second]),
                                            Qt::ElideRight, 132));
    }
  }
}


// ----------------------------------------------------------------- model

CompareModel *CompareModel::of(const AppContext &ctx) {
  if (!ctx.study)
    return nullptr;
  if (auto *m = ctx.study->findChild<CompareModel *>(
          QString(), Qt::FindDirectChildrenOnly))
    return m;
  return new CompareModel(ctx, ctx.study);
}

CompareModel::CompareModel(const AppContext &ctx, study::StudyStore *store)
    : QObject(store), ctx_(ctx), store_(store) {
  connect(store_, &study::StudyStore::changed, this, &CompareModel::refresh);
}

QString CompareModel::choiceKey(const char *name) const {
  const QString dir = store_->isOpen() ? store_->study().dir : QString();
  return QStringLiteral("compare/%1/%2")
      .arg(QString::fromLatin1(
               QCryptographicHash::hash(dir.toUtf8(), QCryptographicHash::Sha1)
                   .toHex()
                   .left(16)),
           QLatin1String(name));
}

QString CompareModel::exportDir() const {
  if (!store_->isOpen())
    return {};
  const QString dir = QDir(store_->study().dir).filePath(QStringLiteral("exports"));
  QDir().mkpath(dir);
  return dir;
}

QStringList CompareModel::storedHidden() const {
  return ctx_.settings && store_->isOpen()
             ? ctx_.settings->value(choiceKey("hidden")).toStringList()
             : QStringList();
}

void CompareModel::saveHidden(const QStringList &keys) {
  if (ctx_.settings && store_->isOpen())
    ctx_.settings->setValue(choiceKey("hidden"), keys);
}

void CompareModel::save() {
  if (!ctx_.settings || !store_->isOpen())
    return;
  ctx_.settings->setValue(choiceKey("scores"), scoreRecipe_);
  ctx_.settings->setValue(choiceKey("series"), seriesRecipe_);
  ctx_.settings->setValue(choiceKey("column"), column_);
}

void CompareModel::setScoreRecipe(const QString &id) {
  scoreRecipe_ = id;
  save();
  load();
}

void CompareModel::setSeriesRecipe(const QString &id) {
  seriesRecipe_ = id;
  column_.clear(); // the other recipe has other columns
  save();
  load();
}

void CompareModel::setColumn(const QString &column) {
  column_ = column;
  save();
  load();
}

void CompareModel::refresh() {
  if (!store_->isOpen()) {
    ++generation_; // a read under way is for a study that is closed now
    loading_ = false;
    data_ = {};
    emit choicesChanged();
    emit loaded();
    return;
  }
  const Study &s = store_->study();
  // What was chosen stays chosen; a study opened anew gets what it had the
  // last time (kept per study in the settings).
  const bool another = choicesOf_ != s.dir;
  const auto stored = [this, another](const char *name) {
    return another && ctx_.settings
               ? ctx_.settings->value(choiceKey(name)).toString()
               : QString();
  };
  // The wanted recipe when the study still has it, else its first of the
  // tools (or none).
  const auto pick = [&s](const QStringList &tools, const QString &wanted,
                         const QString &current) {
    const QString keep = wanted.isEmpty() ? current : wanted;
    QString first;
    for (const Recipe &r : s.recipes) {
      if (!tools.contains(r.tool))
        continue;
      if (r.id == keep)
        return keep;
      if (first.isEmpty())
        first = r.id;
    }
    return first;
  };
  scoreRecipe_ =
      pick({study::kToolClassification}, stored("scores"), scoreRecipe_);
  seriesRecipe_ = pick({study::kToolIndicators, study::kToolFeatures},
                       stored("series"), seriesRecipe_);
  if (another) {
    choicesOf_ = s.dir;
    const QString column = stored("column");
    if (!column.isEmpty())
      column_ = column; // asked for; the read says what there is
    emit studyChanged();
  }
  emit choicesChanged();
  load();
}

void CompareModel::load() {
  if (!store_->isOpen())
    return;
  // Read on a worker thread; only the answer to the latest question is
  // shown. Until it is back the parts keep what they showed.
  const int generation = ++generation_;
  loading_ = true;
  emit loadingStarted();
  study::CompareRequest q;
  q.scoreRecipe = scoreRecipe_;
  q.seriesRecipe = seriesRecipe_;
  q.column = column_;
  const Study snapshot = store_->study();
  const QPointer<CompareModel> self(this);
  QThreadPool::globalInstance()->start([self, generation, snapshot, q] {
    study::CompareData d;
    try {
      d = study::loadCompare(snapshot, q);
    } catch (const std::exception &e) {
      d.skipped << QString::fromUtf8(e.what());
    }
    QMetaObject::invokeMethod(
        qApp,
        [self, generation, d] {
          if (self && self->generation_ == generation)
            self->apply(d);
        },
        Qt::QueuedConnection);
  });
}

void CompareModel::apply(const study::CompareData &d) {
  loading_ = false;
  data_ = d;
  column_ = d.column;
  emit loaded();
}

namespace {

// "◔ reading the results…", said only when a read takes a moment, so a quick
// one does not flicker.
void followLoading(QObject *owner, CompareModel *model, QLabel *busy) {
  QObject::connect(model, &CompareModel::loadingStarted, owner, [model, busy] {
    QTimer::singleShot(250, busy, [model, busy] {
      busy->setVisible(model->loading());
    });
  });
  QObject::connect(model, &CompareModel::loaded, busy, &QWidget::hide);
}

// A recipe choice filled from the study: the recipes of `tools`, `current`
// chosen.
void fillRecipes(QComboBox *box, const study::StudyStore *store,
                 const QStringList &tools, const QString &current) {
  const QSignalBlocker block(box);
  box->clear();
  if (store->isOpen())
    for (const Recipe &r : store->study().recipes)
      if (tools.contains(r.tool))
        box->addItem(r.name, r.id);
  const int i = box->findData(current);
  if (i >= 0)
    box->setCurrentIndex(i);
}

// Whether a finished job is one whose runs the comparison reads.
bool aRecipeRan(const Job *job) {
  return job && study::recipeTools().contains(job->tool());
}

// After an export: the file's name, and two links, the file itself and the
// folder it is in.
QString writtenNote(const QString &path) {
  return ComparePage::tr("Written: %1 · <a href=\"%2\">Open file</a> · <a "
                         "href=\"%3\">Open folder</a>")
      .arg(QDir::toNativeSeparators(path).toHtmlEscaped(),
           QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded),
           QUrl::fromLocalFile(QFileInfo(path).absolutePath())
               .toString(QUrl::FullyEncoded));
}

} // namespace

// ---------------------------------------------------------------- scores

CompareScores::CompareScores(AppContext &ctx, CompareModel *model,
                             QWidget *parent)
    : QWidget(parent), ctx_(ctx), model_(model) {
  card_ = new Card(this);
  card_->setObjectName(QStringLiteral("scoresCard"));
  card_->setIcon(QStringLiteral("compare"));
  busy_ = new QLabel(card_);
  busy_->setObjectName(QStringLiteral("compareBusy"));
  busy_->hide();
  copyTable_ = new QPushButton(card_);
  copyTable_->setObjectName(QStringLiteral("copyTable"));
  exportTable_ = new QPushButton(card_);
  exportTable_->setObjectName(QStringLiteral("exportTable"));
  card_->addAction(busy_);
  card_->addAction(copyTable_);
  card_->addAction(exportTable_);

  recipeLabel_ = new QLabel(card_);
  recipeLabel_->setObjectName(QStringLiteral("fieldLabel"));
  recipe_ = new QComboBox(card_);
  recipe_->setObjectName(QStringLiteral("scoreRecipe"));
  recipe_->setMinimumWidth(220);
  headline_ = new QLabel(card_);
  headline_->setObjectName(QStringLiteral("fieldLabel"));
  headline_->setWordWrap(true);
  auto *top = new QHBoxLayout;
  top->setSpacing(8);
  top->addWidget(recipeLabel_);
  top->addWidget(recipe_);
  top->addSpacing(10);
  top->addWidget(headline_, 1);

  scores_ = new ScoreTable(ctx_.theme, card_);
  auto *scroll = new QScrollArea(card_);
  scroll->setWidget(scores_);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setObjectName(QStringLiteral("scoreScroll"));
  scroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  scoresHint_ = new QLabel(card_);
  scoresHint_->setObjectName(QStringLiteral("scoresHint"));
  scoresHint_->setWordWrap(true);
  scoresGo_ = new QPushButton(card_);
  scoresGo_->setObjectName(QStringLiteral("scoresGo"));
  auto *hintRow = new QHBoxLayout;
  hintRow->addWidget(scoresHint_, 1);
  hintRow->addWidget(scoresGo_);
  note_ = new QLabel(card_);
  note_->setObjectName(QStringLiteral("scoresNote"));
  note_->setWordWrap(true);
  note_->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                 Qt::LinksAccessibleByMouse |
                                 Qt::LinksAccessibleByKeyboard);
  note_->hide();
  connect(note_, &QLabel::linkActivated, this,
          [](const QString &link) { QDesktopServices::openUrl(QUrl(link)); });

  card_->setBodyMargins(16);
  card_->body()->setSpacing(10);
  card_->body()->addLayout(top);
  card_->body()->addWidget(scroll);
  card_->body()->addLayout(hintRow);
  card_->body()->addWidget(note_);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(card_);

  connect(recipe_, &QComboBox::activated, this, [this] {
    if (model_)
      model_->setScoreRecipe(recipe_->currentData().toString());
  });
  connect(copyTable_, &QPushButton::clicked, this, &CompareScores::copyTable);
  connect(exportTable_, &QPushButton::clicked, this,
          &CompareScores::exportTable);
  connect(scoresGo_, &QPushButton::clicked, this, [this] {
    const QString page = scoresGo_->property("page").toString();
    if (ctx_.nav && !page.isEmpty())
      ctx_.nav->show(page);
  });
  // A row's run folder, by double click or Enter.
  connect(scores_, &ScoreTable::rowActivated, this, [this](const ScoreRow &row) {
    if (!ctx_.study->isOpen() || !model_)
      return;
    const Study &s = ctx_.study->study();
    const Recipe *r = s.findRecipe(model_->scoreRecipe());
    const study::Case *c = s.findCase(row.caseId);
    if (!r || !c)
      return;
    const QString dir = study::runDir(s, *c, row.station, *r);
    if (QDir(dir).exists())
      QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
  });
  if (model_) {
    followLoading(this, model_, busy_);
    connect(model_, &CompareModel::choicesChanged, this,
            &CompareScores::fillChoices);
    connect(model_, &CompareModel::loaded, this, &CompareScores::showData);
  }
  // Only a run of the study changes what is shown here.
  connect(ctx_.jobs, &JobModel::jobFinished, this, [this](Job *job) {
    if (isVisible() && aRecipeRan(job) && model_)
      model_->refresh();
  });
  retranslate();
  fillChoices();
  showData();
  if (model_)
    model_->refresh();
}

bool CompareScores::loading() const { return model_ && model_->loading(); }

const QList<study::ScoreRow> &CompareScores::rows() const {
  return scores_->rows();
}

void CompareScores::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    showData();
  }
  QWidget::changeEvent(e);
}

void CompareScores::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  if (model_)
    model_->refresh(); // runs may have finished since it was last seen
}

void CompareScores::retranslate() {
  card_->setTitle(tr("Scores"));
  recipeLabel_->setText(tr("Scores of"));
  headline_->setText(
      tr("Test days. The model is the one that did best on the validation "
         "days; the baseline is the best of logistic regression and the "
         "SVMs, chosen the same way."));
  exportTable_->setText(tr("Export table…"));
  copyTable_->setText(tr("Copy table"));
  copyTable_->setToolTip(ui::helpText(
      tr("Copies the score table as it is shown, with a heading line and "
         "tabs between the columns, ready to paste into a spreadsheet. "
         "Numbers are written with a decimal point.")));
  busy_->setText(tr("◔  reading the results…"));
  ui::setHelp({recipeLabel_, recipe_},
              tr("The classification recipe whose scores are listed: one "
                 "row per case and station, with the baseline beside the "
                 "best model."));
  exportTable_->setToolTip(ui::helpText(
      tr("Writes the score rows as shown to a CSV file, by default in the "
         "study's exports folder.")));
  scores_->setToolTip(ui::helpText(
      tr("Click a heading to sort; double-click a row to open its run "
         "folder. With the keyboard: Left and Right choose the sort column, "
         "Space turns the order, Up and Down choose a row, Enter opens it.")));
  scoresGo_->setToolTip(
      ui::helpText(tr("Opens the page where what is missing is done.")));
}

void CompareScores::fillChoices() {
  fillRecipes(recipe_, ctx_.study, {study::kToolClassification},
              model_ ? model_->scoreRecipe() : QString());
}

void CompareScores::showData() {
  const bool open = ctx_.study->isOpen() && model_;
  const study::CompareData d = open ? model_->data() : study::CompareData{};
  scores_->setRows(d.scores);
  // As tall as its rows, up to about six of them; then it scrolls.
  if (auto *scroll = findChild<QScrollArea *>(QStringLiteral("scoreScroll")))
    scroll->setFixedHeight(std::min(scores_->minimumSizeHint().height(), 300) +
                           2);
  exportTable_->setEnabled(!d.scores.isEmpty());
  copyTable_->setEnabled(!d.scores.isEmpty());
  card_->setHint(recipe_->currentText());
  if (!open) {
    scoresHint_->clear();
    scoresGo_->hide();
    return;
  }
  int done = 0;
  for (const ScoreRow &row : d.scores)
    done += row.state == study::CellState::Done ? 1 : 0;
  // What the table shows, or what is missing and the page that is done on.
  QString hint, page, go;
  if (!d.hasScoreRecipe) {
    hint = tr("No classification recipe yet. Add one on the Runs page; it "
              "needs a features recipe to take its table from.");
    page = QStringLiteral("runs");
    go = tr("Go to Runs");
  } else if (d.scores.isEmpty()) {
    hint = tr("The study has no case with a station yet. Stations are "
              "ticked on the Cases page.");
    page = QStringLiteral("cases");
    go = tr("Go to Cases");
  } else if (done == 0) {
    hint = tr("None of the %1 rows has a finished run yet. Run the recipe "
              "on the Runs page.")
               .arg(d.scores.size());
    page = QStringLiteral("runs");
    go = tr("Go to Runs");
  } else {
    hint = tr("%1 of %2 rows have a finished run. Click a column heading to "
              "sort; double-click a row to open its folder.")
               .arg(done)
               .arg(d.scores.size());
    int warned = 0;
    for (const study::ScoreRow &r : d.scores)
      warned += r.warnings.isEmpty() ? 0 : 1;
    if (warned > 0)
      hint += QLatin1Char(' ') +
              tr("⚠ marks %n row(s) whose scores were made under a warning "
                 "(a sparse catalog, little data): point at the row to read "
                 "it.",
                 nullptr, warned);
    if (done < d.scores.size()) {
      page = QStringLiteral("runs");
      go = tr("Go to Runs");
    }
  }
  scoresHint_->setText(hint);
  scoresGo_->setText(go);
  scoresGo_->setProperty("page", page);
  scoresGo_->setVisible(!go.isEmpty() && ctx_.nav != nullptr);
}

bool CompareScores::writeTable(const QString &path, QString *error) const {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly) ||
      f.write(study::scoresCsv(scores_->rows()).toUtf8()) < 0) {
    if (error)
      *error = QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(path),
                                            f.errorString());
    return false;
  }
  return true;
}

QString CompareScores::scoresTsv() const {
  // The same columns and numbers as the exported file (a decimal point,
  // whatever the language), with tabs for a spreadsheet's clipboard.
  QString text = study::scoresCsv(scores_->rows());
  text.replace(QLatin1Char('\t'), QLatin1Char(' '));
  text.replace(QLatin1Char(';'), QLatin1Char('\t'));
  return text;
}

void CompareScores::note(const QString &text, bool rich) {
  note_->setTextFormat(rich ? Qt::RichText : Qt::PlainText);
  note_->setText(text);
  note_->setVisible(!text.isEmpty());
}

void CompareScores::copyTable() {
  QApplication::clipboard()->setText(scoresTsv());
  note(tr("Copied: %n row(s) of the score table, ready to paste.", nullptr,
          int(scores_->rows().size())));
}

void CompareScores::exportTable() {
  if (!model_)
    return;
  const QString name =
      QStringLiteral("scores_%1.csv").arg(model_->scoreRecipe());
  // Starts in the study's exports folder; where the reader last saved an
  // export of this study is remembered.
  const QString path = ui::pickSaveFile(
      this, ctx_.settings, model_->choiceKey("exportFolder"),
      tr("Export the score table"), name, tr("CSV (*.csv)"),
      model_->exportDir());
  if (path.isEmpty())
    return;
  QString error;
  if (!writeTable(path, &error)) {
    QMessageBox::warning(this, tr("Export"), error);
    return;
  }
  note(writtenNote(path), true);
  emit exported(path);
}

// ---------------------------------------------------------------- series

CompareSeries::CompareSeries(AppContext &ctx, CompareModel *model,
                             QWidget *parent)
    : QWidget(parent), ctx_(ctx), model_(model) {
  strip_ = new StepStrip(this);
  QPushButton *toScores =
      strip_->addButton(QString(), ui::Look::Dark);
  toScores->setObjectName(QStringLiteral("toScores"));
  toScores->setVisible(ctx_.nav != nullptr);
  connect(toScores, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("classification.results"));
  });

  seriesLabel_ = new QLabel(this);
  seriesLabel_->setObjectName(QStringLiteral("fieldLabel"));
  seriesRecipe_ = new QComboBox(this);
  seriesRecipe_->setObjectName(QStringLiteral("seriesRecipe"));
  seriesRecipe_->setMinimumWidth(220);
  columnLabel_ = new QLabel(this);
  columnLabel_->setObjectName(QStringLiteral("fieldLabel"));
  column_ = new QComboBox(this);
  column_->setObjectName(QStringLiteral("seriesColumn"));
  column_->setMinimumWidth(180);
  pick_ = new QToolButton(this);
  pick_->setObjectName(QStringLiteral("seriesPick"));
  pick_->setPopupMode(QToolButton::InstantPopup);
  auto *pickMenu = new QMenu(pick_);
  pick_->setMenu(pickMenu);
  aligned_ = new QLabel(this);
  aligned_->setObjectName(QStringLiteral("fieldLabel"));
  busy_ = new QLabel(this);
  busy_->setObjectName(QStringLiteral("compareBusy"));
  busy_->hide();
  again_ = new QPushButton(this);
  again_->setObjectName(QStringLiteral("readAgain"));
  again_->hide();
  exportFigure_ = new QPushButton(this);
  exportFigure_->setObjectName(QStringLiteral("exportFigure"));
  auto *mid = new QHBoxLayout;
  mid->setSpacing(8);
  mid->addWidget(seriesLabel_);
  mid->addWidget(seriesRecipe_);
  mid->addWidget(columnLabel_);
  mid->addWidget(column_);
  mid->addWidget(pick_);
  mid->addStretch(1);
  mid->addWidget(busy_);
  mid->addWidget(again_);

  // The series, on the left; where the cases are and what each fitted, on
  // the right.
  plotCard_ = new Card(this);
  plotCard_->setObjectName(QStringLiteral("seriesCard"));
  plotCard_->setIcon(QStringLiteral("compare"));
  plotCard_->addAction(aligned_);
  plotCard_->addAction(exportFigure_);
  plot_ = new SeriesPlot(ctx_.theme, plotCard_);
  seriesNote_ = new QLabel(plotCard_);
  seriesNote_->setObjectName(QStringLiteral("seriesNote"));
  seriesNote_->setWordWrap(true);
  seriesNote_->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                       Qt::LinksAccessibleByMouse |
                                       Qt::LinksAccessibleByKeyboard);
  seriesNote_->hide();
  // After an export the note has links to the file and to its folder.
  connect(seriesNote_, &QLabel::linkActivated, this, [](const QString &link) {
    QDesktopServices::openUrl(QUrl(link));
  });
  plotCard_->setBodyMargins(12);
  plotCard_->body()->addWidget(plot_, 1);
  plotCard_->body()->addWidget(seriesNote_);

  // "Where": the same cases on a map; the card folds away.
  whereCard_ = new Card(this);
  whereCard_->setObjectName(QStringLiteral("whereCard"));
  whereCard_->setIcon(QStringLiteral("map"));
  whereToggle_ = new QToolButton(whereCard_);
  whereToggle_->setObjectName(QStringLiteral("whereToggle"));
  whereToggle_->setAutoRaise(true);
  whereToggle_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  whereCard_->addAction(whereToggle_);
  whereHint_ = new QLabel(whereCard_);
  whereHint_->setObjectName(QStringLiteral("fieldLabel"));
  whereMap_ = new GeoMap(ctx_.theme, whereCard_);
  whereMap_->setObjectName(QStringLiteral("whereMap"));
  whereMap_->setMinimumSize(200, 150);
  whereCard_->setBodyMargins(10);
  whereCard_->body()->setSpacing(6);
  whereCard_->body()->addWidget(whereMap_, 1);
  whereCard_->body()->addWidget(whereHint_);
  const bool whereOpen =
      ctx_.settings
          ? ctx_.settings->value(QStringLiteral("compare/whereOpen"), true)
                .toBool()
          : true;
  whereToggle_->setProperty("open", whereOpen);
  whereToggle_->setArrowType(whereOpen ? Qt::DownArrow : Qt::RightArrow);
  whereMap_->setVisible(whereOpen);
  whereHint_->setVisible(whereOpen);

  fittedCard_ = new Card(this);
  fittedCard_->setObjectName(QStringLiteral("fittedCard"));
  fitted_ = new QTableWidget(fittedCard_);
  fitted_->setObjectName(QStringLiteral("fittedTable"));
  fitted_->verticalHeader()->hide();
  fitted_->setShowGrid(false);
  fitted_->setAlternatingRowColors(true);
  fitted_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  fitted_->setSelectionMode(QAbstractItemView::NoSelection);
  fitted_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft |
                                                   Qt::AlignVCenter);
  fittedNote_ = new QLabel(fittedCard_);
  fittedNote_->setObjectName(QStringLiteral("fieldLabel"));
  fittedNote_->setWordWrap(true);
  fittedCard_->setBodyMargins(12);
  fittedCard_->body()->addWidget(fitted_, 1);
  fittedCard_->body()->addWidget(fittedNote_);

  auto *side = new QWidget(this);
  auto *sideLayout = new QVBoxLayout(side);
  sideLayout->setContentsMargins(0, 0, 0, 0);
  sideLayout->setSpacing(12);
  sideLayout->addWidget(whereCard_, whereOpen ? 5 : 0);
  sideLayout->addWidget(fittedCard_, 4);
  connect(whereToggle_, &QToolButton::clicked, this, [this, sideLayout] {
    const bool open = !whereToggle_->property("open").toBool();
    whereToggle_->setProperty("open", open);
    whereToggle_->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    whereMap_->setVisible(open);
    whereHint_->setVisible(open);
    sideLayout->setStretchFactor(whereCard_, open ? 5 : 0);
    if (ctx_.settings)
      ctx_.settings->setValue(QStringLiteral("compare/whereOpen"), open);
  });
  if (ctx_.theme)
    connect(ctx_.theme, &Theme::changed, this, &CompareSeries::updateWhere);

  auto *split = new QSplitter(Qt::Horizontal, this);
  split->setObjectName(QStringLiteral("seriesSplit"));
  split->setChildrenCollapsible(false);
  split->addWidget(plotCard_);
  // The side column scrolls when the window is short.
  auto *sideScroll = new QScrollArea(this);
  sideScroll->setWidget(side);
  sideScroll->setWidgetResizable(true);
  sideScroll->setFrameShape(QFrame::NoFrame);
  split->addWidget(sideScroll);
  split->setStretchFactor(0, 7);
  split->setStretchFactor(1, 4);
  ui::persistSplitter(split, ctx_.settings, QStringLiteral("compare/split"));

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(10);
  layout->addWidget(strip_);
  layout->addLayout(mid);
  layout->addWidget(split, 1);

  connect(seriesRecipe_, &QComboBox::activated, this, [this] {
    column_->clear(); // the other recipe has other columns
    if (model_)
      model_->setSeriesRecipe(seriesRecipe_->currentData().toString());
  });
  connect(column_, &QComboBox::activated, this, [this] {
    if (model_)
      model_->setColumn(column_->currentText());
  });
  connect(plot_, &SeriesPlot::hiddenChanged, this, [this] {
    if (model_)
      model_->saveHidden(plot_->hiddenSeries());
  });
  connect(again_, &QPushButton::clicked, this, [this] {
    if (model_)
      model_->load();
  });
  connect(exportFigure_, &QPushButton::clicked, this,
          &CompareSeries::exportFigure);
  // The series to draw, when there are more than the eight colours.
  connect(pickMenu, &QMenu::aboutToShow, this, [this, pickMenu] {
    pickMenu->clear();
    if (!model_)
      return;
    for (const Series &series : model_->data().series) {
      const QString k = seriesKey(series);
      QAction *a = pickMenu->addAction(seriesLabel(series));
      a->setCheckable(true);
      a->setChecked(chosen_.contains(k));
      a->setEnabled(a->isChecked() || chosen_.size() < kMostSeries);
      connect(a, &QAction::toggled, this, [this, k](bool on) {
        if (on)
          chosen_.insert(k);
        else
          chosen_.remove(k);
        showSeries();
      });
    }
  });
  if (model_) {
    followLoading(this, model_, busy_);
    connect(model_, &CompareModel::choicesChanged, this,
            &CompareSeries::fillChoices);
    connect(model_, &CompareModel::studyChanged, this, [this] {
      plot_->setHiddenSeries(model_->storedHidden());
    });
    connect(model_, &CompareModel::loaded, this, &CompareSeries::showData);
  }
  connect(ctx_.jobs, &JobModel::jobFinished, this, [this](Job *job) {
    if (isVisible() && aRecipeRan(job) && model_)
      model_->refresh();
  });
  retranslate();
  if (model_)
    plot_->setHiddenSeries(model_->storedHidden());
  fillChoices();
  showData();
  if (model_)
    model_->refresh();
}

bool CompareSeries::loading() const { return model_ && model_->loading(); }

void CompareSeries::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    showData();
  }
  QWidget::changeEvent(e);
}

void CompareSeries::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  if (model_)
    model_->refresh(); // runs may have finished since it was last seen
}

void CompareSeries::retranslate() {
  strip_->setTitle(tr("Comparison: one recipe across every case"));
  strip_->setHint(tr("Each case is placed on the days before its own event, "
                     "so the curves can be read side by side."));
  if (auto *b = strip_->findChild<QPushButton *>(QStringLiteral("toScores")))
    b->setText(tr("Scores: results and comparison →"));
  busy_->setText(tr("◔  reading the results…"));
  again_->setText(tr("Read again"));
  again_->setToolTip(ui::helpText(
      tr("Reads the runs from the disk again. Offered when a finished run "
         "could not be read (its files may have been open elsewhere, or "
         "still being written).")));
  aligned_->setToolTip(ui::helpText(
      tr("Point at the plot to read each series' value on a day: a guide "
         "follows the pointer to the nearest day with a value. With the "
         "plot selected (Tab, or a click), Left and Right move the guide "
         "point by point and Escape removes it. A click on a name in the "
         "legend hides that series or shows it again.")));
  seriesLabel_->setText(tr("Series of"));
  columnLabel_->setText(tr("column"));
  aligned_->setText(tr("Aligned by days before each case's event"));
  exportFigure_->setText(tr("Export figure…"));
  plotCard_->setTitle(tr("Series"));
  whereCard_->setTitle(tr("Where"));
  fittedCard_->setTitle(tr("Fitted per case"));
  whereToggle_->setToolTip(ui::helpText(
      tr("Shows or hides the map of the cases. Each case has the colour of "
         "its curve and its row; a reference date is a hollow diamond.")));
  whereHint_->setText(tr("marker size: magnitude · ◇ reference date"));
  whereMap_->setPlaceholder(tr("The cases of the study appear here."));
  fittedNote_->setText(tr("What each case fitted for itself in this recipe; "
                          "everything else in the recipe is identical."));
  ui::setHelp({seriesLabel_, seriesRecipe_},
              tr("The indicators or features recipe whose values are drawn "
                 "below, one line per case."));
  ui::setHelp({columnLabel_, column_},
              tr("The column that is drawn: an indicator such as the "
                 "b-value, or a feature (the median of each day). Every "
                 "case is placed on days before its own event."));
  pick_->setToolTip(ui::helpText(
      tr("Which series are drawn when there are more than eight (the "
         "figure has eight colours). Untick one to tick another.")));
  exportFigure_->setToolTip(ui::helpText(
      tr("Writes the series figure to a PNG or an SVG file, by default in "
         "the study's exports folder. The file is always on a white "
         "background, whatever the theme.")));
}

QString CompareSeries::seriesKey(const Series &s) {
  return s.caseId + QLatin1Char('|') + s.station;
}

void CompareSeries::fillChoices() {
  fillRecipes(seriesRecipe_, ctx_.study,
              {study::kToolIndicators, study::kToolFeatures},
              model_ ? model_->seriesRecipe() : QString());
  if (model_ && column_->count() == 0 && !model_->column().isEmpty()) {
    const QSignalBlocker block(column_);
    column_->addItem(model_->column()); // asked for; the read says what is there
  }
}

void CompareSeries::showData() {
  const bool open = ctx_.study->isOpen() && model_;
  const study::CompareData d = open ? model_->data() : study::CompareData{};
  again_->setVisible(open && !d.skipped.isEmpty());
  updateWhere();
  {
    const QSignalBlocker block(column_);
    column_->clear();
    column_->addItems(d.columns);
    column_->setCurrentIndex(std::max(0, int(d.columns.indexOf(d.column))));
  }
  const QString seriesId = model_ ? model_->seriesRecipe() : QString();
  if (chosenFor_ != seriesId) {
    chosenFor_ = seriesId;
    chosen_.clear();
  }
  showSeries();
  plotCard_->setHint(d.column);

  // The fitted values: one column per name any case recorded.
  const Recipe *r =
      open ? ctx_.study->study().findRecipe(seriesId) : nullptr;
  QStringList keys;
  for (const study::FittedRow &row : d.fitted)
    for (auto it = row.fitted.begin(); it != row.fitted.end(); ++it)
      if (!keys.contains(it.key()))
        keys << it.key();
  const bool stations = r && study::perStation(r->tool);
  QStringList heads;
  if (r) {
    heads << tr("Case");
    if (stations)
      heads << tr("Station");
    heads << keys;
  }
  fitted_->setColumnCount(int(heads.size()));
  fitted_->setHorizontalHeaderLabels(heads);
  fitted_->setRowCount(r ? int(d.fitted.size()) : 0);
  for (int i = 0; r && i < int(d.fitted.size()); ++i) {
    int c = 0;
    fitted_->setItem(i, c++, new QTableWidgetItem(d.fitted[i].caseName));
    if (stations)
      fitted_->setItem(i, c++, new QTableWidgetItem(d.fitted[i].station));
    for (const QString &k : keys) {
      const QVariant v = d.fitted[i].fitted.value(k);
      QString text = QStringLiteral("–");
      if (v.isValid())
        text = v.metaType().id() == QMetaType::Double
                   ? QString::number(v.toDouble(), 'g', 4)
                   : v.toString();
      fitted_->setItem(i, c++, new QTableWidgetItem(text));
    }
  }
  fitted_->resizeColumnsToContents();
  fitted_->horizontalHeader()->setStretchLastSection(true);

  // Runs that are finished but could not be drawn are named, with why.
  seriesNote_->setTextFormat(Qt::PlainText);
  seriesNote_->setText(
      d.skipped.isEmpty()
          ? QString()
          : tr("⚠  Not drawn (%n run(s)): %1", nullptr, int(d.skipped.size()))
                .arg(d.skipped.join(QStringLiteral("; "))));
  seriesNote_->setVisible(!d.skipped.isEmpty());
}

void CompareSeries::updateWhere() {
  if (!ctx_.study || !ctx_.study->isOpen() || !ctx_.theme) {
    whereMap_->setContent({}, true);
    return;
  }
  // Every case in its series colour (the order of the study's cases, as in
  // the plot), named beside its marker; no stations, the panel is small.
  CaseMapSpec spec;
  spec.stations = false;
  whereMap_->setContent(
      caseMapContent(ctx_.study->study(), *ctx_.theme, spec), false);
}

void CompareSeries::showSeries() {
  QStringList order;
  double span = 1;
  if (ctx_.study->isOpen())
    for (const study::Case &c : ctx_.study->study().cases) {
      order << c.id;
      span = std::max(span, double(c.spanDays));
    }
  const study::CompareData empty;
  const study::CompareData &data = model_ ? model_->data() : empty;
  const QList<Series> &all = data.series;
  QList<Series> drawn = all;
  if (all.size() > kMostSeries) {
    // More than the eight colours: the first eight, until the user chooses.
    QSet<QString> present;
    for (const Series &series : all)
      present.insert(seriesKey(series));
    chosen_.intersect(present);
    if (chosen_.isEmpty())
      for (int i = 0; i < kMostSeries; ++i)
        chosen_.insert(seriesKey(all[i]));
    drawn.clear();
    for (const Series &series : all)
      if (chosen_.contains(seriesKey(series)))
        drawn << series;
  }
  pick_->setVisible(all.size() > kMostSeries);
  pick_->setText(
      tr("Series: %1 of %2").arg(drawn.size()).arg(all.size()));
  plot_->setSeries(drawn, data.column, span, order,
                   int(all.size() - drawn.size()));
  exportFigure_->setEnabled(!drawn.isEmpty());
}

bool CompareSeries::writeFigure(const QString &path, QString *error) const {
  const auto fail = [&](const QString &why) {
    if (error)
      *error = QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(path), why);
    return false;
  };
  if (plot_->isEmpty())
    return fail(tr("there is no series to draw"));
  const QSizeF size(960, 540);
  if (path.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive)) {
    // QSvgGenerator does not say when it cannot write: ask the file first,
    // and look at what is there afterwards.
    QFile probe(path);
    if (!probe.open(QIODevice::WriteOnly))
      return fail(probe.errorString());
    probe.close();
    QSvgGenerator svg;
    svg.setFileName(path);
    svg.setSize(size.toSize());
    svg.setViewBox(QRectF(QPointF(0, 0), size));
    QPainter p;
    if (!p.begin(&svg))
      return fail(tr("the SVG could not be started"));
    p.setFont(font());
    plot_->paintPlot(p, QRectF(QPointF(0, 0), size), true);
    p.end();
    if (QFileInfo(path).size() <= 0)
      return fail(tr("nothing was written"));
    return true;
  }
  QImage img((size * 2).toSize(), QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::white);
  QPainter p(&img);
  p.scale(2, 2);
  p.setFont(font());
  plot_->paintPlot(p, QRectF(QPointF(0, 0), size), true);
  p.end();
  if (!img.save(path))
    return fail(tr("the image could not be written"));
  return true;
}

void CompareSeries::noteExport(const QString &path) {
  seriesNote_->setTextFormat(Qt::RichText);
  seriesNote_->setText(writtenNote(path));
  seriesNote_->show();
  emit exported(path);
}

void CompareSeries::exportFigure() {
  if (!model_)
    return;
  const QString name = QStringLiteral("%1_%2.png")
                           .arg(model_->seriesRecipe(), column_->currentText());
  QString path = ui::pickSaveFile(
      this, ctx_.settings, model_->choiceKey("exportFolder"),
      tr("Export the figure"), name,
      tr("PNG image (*.png);;SVG drawing (*.svg)"), model_->exportDir());
  if (path.isEmpty())
    return;
  if (QFileInfo(path).suffix().isEmpty())
    path += QStringLiteral(".png");
  QString error;
  if (!writeFigure(path, &error)) {
    QMessageBox::warning(this, tr("Export"), error);
    return;
  }
  noteExport(path);
}

// ------------------------------------------------------- the series step

CompareSeriesStep::CompareSeriesStep(AppContext &ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx) {
  stack_ = new QStackedWidget(this);
  noStudy_ = new QLabel(this);
  noStudy_->setObjectName(QStringLiteral("bigHint"));
  noStudy_->setAlignment(Qt::AlignCenter);
  noStudy_->setWordWrap(true);
  stack_->addWidget(noStudy_);
  series_ = new CompareSeries(ctx_, CompareModel::of(ctx_), this);
  stack_->addWidget(series_);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(stack_);
  connect(ctx_.study, &study::StudyStore::changed, this,
          &CompareSeriesStep::follow);
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if ((id != QLatin1String("compare") &&
                   id != QLatin1String("compare.series")) ||
                  !asksForScores(args))
                return;
              const QString recipe =
                  args.value(QStringLiteral("scoreRecipe")).toString();
              if (!recipe.isEmpty() && series_->model())
                series_->model()->setScoreRecipe(recipe);
              // After the window has shown this step for the request.
              const QPointer<Navigator> nav = ctx_.nav;
              QMetaObject::invokeMethod(
                  this,
                  [nav, args] {
                    if (nav)
                      nav->show(QStringLiteral("classification.results"),
                                args);
                  },
                  Qt::QueuedConnection);
            });
  if (CompareModel *m = series_->model()) {
    connect(m, &CompareModel::loadingStarted, this,
            &CompareSeriesStep::showStatus);
    connect(m, &CompareModel::loaded, this, &CompareSeriesStep::showStatus);
  }
  retranslate();
  follow();
}

void CompareSeriesStep::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  showStatus();
}

void CompareSeriesStep::showStatus() {
  ContextBar *bar = isVisible() ? ContextBar::forWidget(this) : nullptr;
  if (!bar)
    return;
  // Across every case: the station choice does not apply.
  bar->setStationVisible(false);
  const CompareModel *m = series_->model();
  if (!m || !ctx_.study->isOpen()) {
    bar->setStatus(QString());
    return;
  }
  if (m->loading()) {
    bar->setStatus(tr("reading the runs"), Pill::Kind::Running);
    return;
  }
  const int n = int(m->data().series.size());
  if (!m->data().hasSeriesRecipe)
    bar->setStatus(tr("no indicators or features recipe"), Pill::Kind::Missing);
  else if (n == 0)
    bar->setStatus(tr("no finished run yet"), Pill::Kind::Missing);
  else
    bar->setStatus(tr("%n series", nullptr, n), Pill::Kind::Ok);
}

bool CompareSeriesStep::asksForScores(const QVariantMap &args) {
  return args.value(QStringLiteral("scores")).toBool() ||
         !args.value(QStringLiteral("scoreRecipe")).toString().isEmpty();
}

void CompareSeriesStep::follow() {
  stack_->setCurrentIndex(ctx_.study->isOpen() ? 1 : 0);
}

void CompareSeriesStep::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void CompareSeriesStep::retranslate() {
  noStudy_->setText(ComparePage::tr(
      "No study is open.\nA study is a folder that holds the cases, the "
      "recipes and every result. Start or open one with the buttons "
      "above."));
}

// ------------------------------------------------------------- both parts

ComparePage::ComparePage(AppContext &ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx) {
  stack_ = new QStackedWidget(this);
  // No study open: the window's own bar above offers New and Open.
  noStudy_ = new QLabel(this);
  noStudy_->setObjectName(QStringLiteral("bigHint"));
  noStudy_->setAlignment(Qt::AlignCenter);
  noStudy_->setWordWrap(true);
  stack_->addWidget(noStudy_);

  CompareModel *model = CompareModel::of(ctx_);
  auto *main = new QWidget(this);
  scores_ = new CompareScores(ctx_, model, main);
  series_ = new CompareSeries(ctx_, model, main);
  series_->strip()->hide(); // a page, not a step
  auto *mainLayout = new QVBoxLayout(main);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(12);
  mainLayout->addWidget(scores_);
  mainLayout->addWidget(series_, 1);
  stack_->addWidget(main);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(stack_);

  const auto remember = [this](const QString &path) { lastExport_ = path; };
  connect(scores_, &CompareScores::exported, this, remember);
  connect(series_, &CompareSeries::exported, this, remember);
  connect(ctx_.study, &study::StudyStore::changed, this, &ComparePage::follow);
  retranslate();
  follow();
}

bool ComparePage::loading() const { return scores_->loading(); }

bool ComparePage::writeTable(const QString &path, QString *error) const {
  return scores_->writeTable(path, error);
}

bool ComparePage::writeFigure(const QString &path, QString *error) const {
  return series_->writeFigure(path, error);
}

QString ComparePage::scoresTsv() const { return scores_->scoresTsv(); }

QString ComparePage::exportDir() const {
  return scores_->model() ? scores_->model()->exportDir() : QString();
}

void ComparePage::follow() {
  stack_->setCurrentIndex(ctx_.study->isOpen() ? 1 : 0);
}

void ComparePage::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void ComparePage::retranslate() {
  noStudy_->setText(tr("No study is open.\nA study is a folder that holds "
                       "the cases, the recipes and every result. Start or "
                       "open one with the buttons above."));
}

} // namespace skg
