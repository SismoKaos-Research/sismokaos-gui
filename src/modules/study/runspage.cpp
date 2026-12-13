#include "modules/study/runspage.h"

#include "modules/study/settinghelp.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHelpEvent>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <iterator>

#include "api/backend.h"
#include "api/jobsservice.h"
#include "api/runsservice.h"
#include "core/card.h"
#include "core/theme.h"
#include "core/ui.h"
#include "jobs/job.h"
#include "modules/study/runlog.h"
#include "modules/study/runtext.h"
#include "modules/study/studydisk.h"
#include "study/runinfo.h"
#include "study/store.h"

namespace skg {

using study::Case;
using study::Cell;
using study::CellState;
using study::Recipe;
using study::Study;

namespace {

constexpr double kLabelWidth = 250, kHeaderHeight = 58, kRowHeight = 44;

QString toolName(const QString &tool) {
  if (tool == study::kToolIndicators)
    return QCoreApplication::translate("skg::RunsPage", "Indicators");
  if (tool == study::kToolFeatures)
    return QCoreApplication::translate("skg::RunsPage", "Features");
  if (tool == study::kToolClassification)
    return QCoreApplication::translate("skg::RunsPage", "Classification");
  return tool;
}

// The service's forms of a setting's value (api/runsservice.h).
QString valueText(const QVariant &v) {
  return api::RunsService::settingText(v);
}

bool isLongText(const QVariant &v) { return api::RunsService::isLongText(v); }

QVariant parseAs(const QVariant &old, const QString &text, bool *ok) {
  return api::RunsService::parseSetting(old, text, ok);
}

} // namespace

// ---------------------------------------------------------------- matrix

RunMatrix::RunMatrix(Theme *theme, QWidget *parent)
    : QWidget(parent), theme_(theme) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setFocusPolicy(Qt::StrongFocus);
  connect(theme_, &Theme::changed, this, qOverload<>(&QWidget::update));
}

void RunMatrix::setContents(const QStringList &rowLabels,
                            const QList<QPair<QString, QString>> &columns,
                            const QList<QList<MatrixCell>> &cells,
                            const QList<RowName> &names) {
  rows_ = rowLabels;
  names_ = names.size() == rowLabels.size() ? names : QList<RowName>{};
  columns_ = columns;
  cells_ = cells;
  if (row_ >= rows_.size())
    row_ = -1;
  if (column_ >= columns_.size())
    column_ = columns_.isEmpty() ? -1 : 0;
  if (column_ < 0 && !columns_.isEmpty())
    column_ = 0;
  for (auto it = more_.begin(); it != more_.end();)
    it = (*it / 65536 >= rows_.size() || *it % 65536 >= columns_.size())
             ? more_.erase(it)
             : std::next(it);
  updateGeometry();
  update();
}

QList<QPair<int, int>> RunMatrix::selectedCells() const {
  QList<QPair<int, int>> out;
  if (row_ >= 0 && column_ >= 0)
    out << qMakePair(row_, column_);
  QList<qint64> rest(more_.begin(), more_.end());
  std::sort(rest.begin(), rest.end());
  for (const qint64 v : rest) {
    const auto cell = qMakePair(int(v / 65536), int(v % 65536));
    if (!out.contains(cell))
      out << cell;
  }
  return out;
}

void RunMatrix::toggle(int row, int column) {
  if (row < 0 || column < 0 || row >= rows_.size() ||
      column >= columns_.size())
    return;
  const qint64 v = qint64(row) * 65536 + column;
  if (row == row_ && column == column_) {
    // The main cell leaves: another selected one takes its place.
    more_.remove(v);
    if (more_.isEmpty()) {
      row_ = -1;
    } else {
      const qint64 next = *std::min_element(more_.begin(), more_.end());
      more_.remove(next);
      row_ = int(next / 65536);
      column_ = int(next % 65536);
    }
  } else if (more_.contains(v)) {
    more_.remove(v);
  } else if (row_ < 0) {
    row_ = row;
    column_ = column;
  } else {
    more_.insert(v);
  }
  update();
  emit selectionChanged();
}

bool RunMatrix::hit(const QPointF &pos, int *row, int *column) const {
  *row = *column = -1;
  if (pos.y() >= kHeaderHeight) {
    const int r = int((pos.y() - kHeaderHeight) / kRowHeight);
    if (r < rows_.size())
      *row = r;
  }
  if (pos.x() >= kLabelWidth)
    for (int c = 0; c < int(columns_.size()); ++c)
      if (pos.x() >= cellRect(0, c).left() && pos.x() < cellRect(0, c).right())
        *column = c;
  if (pos.y() >= kHeaderHeight && *row < 0)
    return false; // under the last row
  if (pos.x() >= kLabelWidth && *column < 0)
    return false; // right of the last column
  return *row >= 0 || *column >= 0;
}

QString RunMatrix::labelTip(int row, int column) const {
  if (row >= 0 && column < 0 && row < rows_.size())
    return rows_[row];
  if (row < 0 && column >= 0 && column < columns_.size())
    return tr("%1 (%2)").arg(columns_[column].first,
                             toolName(columns_[column].second));
  return {};
}

void RunMatrix::select(int row, int column) {
  if (row == row_ && column == column_ && more_.isEmpty())
    return;
  more_.clear();
  row_ = row;
  column_ = column;
  update();
  // Keep the cell in view when the matrix scrolls.
  if (row_ >= 0 && column_ >= 0)
    for (QWidget *w = parentWidget(); w; w = w->parentWidget())
      if (auto *area = qobject_cast<QScrollArea *>(w)) {
        const QPointF c = cellRect(row_, column_).center();
        area->ensureVisible(int(c.x()), int(c.y()), 90, int(kRowHeight));
        break;
      }
  emit selectionChanged();
}

QSize RunMatrix::minimumSizeHint() const {
  return {int(kLabelWidth + 170 * std::max<qsizetype>(1, columns_.size()) + 24),
          int(kHeaderHeight +
              kRowHeight * std::max<qsizetype>(1, rows_.size()) + 16)};
}

QRectF RunMatrix::cellRect(int row, int column) const {
  const double w = (width() - kLabelWidth - 24) /
                   double(std::max<qsizetype>(1, columns_.size()));
  return {kLabelWidth + column * w, kHeaderHeight + row * kRowHeight, w,
          kRowHeight};
}

QString RunMatrix::stateText(const MatrixCell &c) {
  if (c.running)
    return c.fraction >= 0 ? tr("◔  Running %1%").arg(qRound(c.fraction * 100))
                           : tr("◔  Running");
  // Asked for and waiting its turn: said as that, whatever the cell was
  // before (missing, stale, failed).
  if (c.queued)
    return c.place > 0 ? tr("⋯  Queued %1").arg(c.place) : tr("⋯  Queued");
  switch (c.state) {
  case CellState::Done:
    return c.warnings.isEmpty() ? tr("✓  Done") : tr("✓  Done  ⚠");
  case CellState::Missing:
    return tr("○  Missing");
  case CellState::Stale:
    return tr("↻  Stale");
  case CellState::Failed:
    return tr("✕  Failed");
  case CellState::Blocked:
    return tr("⏸  Waiting");
  case CellState::NotApplicable:
    break;
  }
  return QStringLiteral("–");
}

void RunMatrix::paintEvent(QPaintEvent *) {
  // A table on its card (the page's Card draws the frame): a heading band,
  // a line between the rows, the case and its station on the left, and each
  // cell's state as a pill with its glyph and word (core/pill.h's colours).
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const auto col = [this](const char *t) {
    return theme_->color(QLatin1String(t));
  };
  QFont bold = font();
  bold.setWeight(QFont::DemiBold);
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.85);
  QFont pill = small;
  pill.setWeight(QFont::Bold);
  const bool twoNames = !names_.isEmpty();
  const double caseWidth = twoNames ? kLabelWidth - 90 : kLabelWidth;

  // The heading band.
  p.setPen(Qt::NoPen);
  p.setBrush(col("surface2"));
  p.drawRect(QRectF(0, 0, width(), kHeaderHeight - 4));
  p.setPen(col("border"));
  p.drawLine(QPointF(0, kHeaderHeight - 4), QPointF(width(), kHeaderHeight - 4));
  p.setFont(bold);
  p.setPen(col("strong"));
  if (twoNames) {
    p.drawText(QRectF(16, 0, caseWidth - 20, kHeaderHeight - 4),
               Qt::AlignLeft | Qt::AlignVCenter, tr("Case"));
    p.drawText(QRectF(caseWidth, 0, kLabelWidth - caseWidth - 4,
                      kHeaderHeight - 4),
               Qt::AlignLeft | Qt::AlignVCenter, tr("Station"));
  }
  for (int c = 0; c < int(columns_.size()); ++c) {
    const QRectF h = cellRect(-1, c).adjusted(8, 0, -4, 0);
    if (c == column_) {
      // The selected recipe's column, from its heading down, with an accent
      // line over its heading.
      p.setPen(Qt::NoPen);
      p.setBrush(col("surface2"));
      p.drawRoundedRect(QRectF(h.left() - 6, 4, h.width() + 4,
                               kHeaderHeight - 8 +
                                   kRowHeight * double(rows_.size())),
                        6, 6);
      p.setBrush(col("accent"));
      p.drawRoundedRect(QRectF(h.left() - 6, 0, h.width() + 4, 3), 1.5, 1.5);
    }
    p.setPen(col("strong"));
    p.setFont(bold);
    p.drawText(QRectF(h.left(), 9, h.width(), 22),
               Qt::AlignLeft | Qt::AlignVCenter,
               p.fontMetrics().elidedText(columns_[c].first, Qt::ElideRight,
                                          int(h.width())));
    p.setPen(col("muted"));
    p.setFont(small);
    p.drawText(QRectF(h.left(), 29, h.width(), 18),
               Qt::AlignLeft | Qt::AlignVCenter, toolName(columns_[c].second));
  }
  for (int i = 0; i < int(rows_.size()); ++i) {
    const double y = kHeaderHeight + i * kRowHeight;
    if (i > 0) {
      p.setPen(col("border"));
      // A case's further stations are set off by a shorter line.
      const bool sameCase = twoNames && !names_[i].firstOfCase;
      p.drawLine(QPointF(sameCase ? caseWidth : 0, y), QPointF(width(), y));
    }
    if (twoNames) {
      const RowName &n = names_[i];
      if (n.firstOfCase) {
        p.setPen(col("strong"));
        p.setFont(bold);
        const QRectF top(16, y + 4, caseWidth - 22, kRowHeight / 2 - 2);
        p.drawText(n.caseNote.isEmpty()
                       ? QRectF(16, y, caseWidth - 22, kRowHeight)
                       : top,
                   n.caseNote.isEmpty() ? Qt::AlignVCenter
                                        : Qt::AlignBottom | Qt::AlignLeft,
                   p.fontMetrics().elidedText(n.caseName, Qt::ElideRight,
                                              int(caseWidth - 22)));
        if (!n.caseNote.isEmpty()) {
          p.setPen(col("muted"));
          p.setFont(small);
          p.drawText(QRectF(16, y + kRowHeight / 2 + 1, caseWidth - 22,
                            kRowHeight / 2 - 4),
                     Qt::AlignTop | Qt::AlignLeft,
                     p.fontMetrics().elidedText(n.caseNote, Qt::ElideRight,
                                                int(caseWidth - 22)));
        }
      }
      p.setPen(col("text"));
      p.setFont(font());
      p.drawText(QRectF(caseWidth, y, kLabelWidth - caseWidth - 4, kRowHeight),
                 Qt::AlignVCenter,
                 p.fontMetrics().elidedText(
                     n.station.isEmpty() ? QStringLiteral("–") : n.station,
                     Qt::ElideRight, int(kLabelWidth - caseWidth - 6)));
    } else {
      p.setPen(col("text"));
      p.setFont(font());
      p.drawText(QRectF(16, y, kLabelWidth - 22, kRowHeight), Qt::AlignVCenter,
                 p.fontMetrics().elidedText(rows_[i], Qt::ElideRight,
                                            int(kLabelWidth - 22)));
    }
    for (int c = 0; c < int(columns_.size()); ++c) {
      const MatrixCell &cell = cells_[i][c];
      const QRectF whole = cellRect(i, c);
      const QString text = stateText(cell);
      p.setFont(pill);
      const double w =
          std::min(whole.width() - 16,
                   double(p.fontMetrics().horizontalAdvance(text)) + 20);
      const QRectF chip(whole.left() + 8, whole.top() + 10, std::max(40.0, w),
                        24);
      if (!cell.running && cell.state == CellState::NotApplicable) {
        p.setPen(col("muted"));
        p.drawText(chip.adjusted(10, 0, 0, 0), Qt::AlignVCenter, text);
        continue;
      }
      // A state's colours with a glyph and a word, never the colour alone:
      // the pills' (core/pill.h). Queued: the neutral pill with an accent
      // outline, so it is told from a missing one.
      const char *bg = "neutralBg", *fg = "neutralText";
      if (cell.running) {
        bg = "infoBg";
        fg = "infoText";
      } else if (cell.queued) {
        bg = "neutralBg";
        fg = "neutralText";
      } else if (cell.state == CellState::Done) {
        bg = "okBg";
        fg = "okText";
      } else if (cell.state == CellState::Stale) {
        bg = "warnBg";
        fg = "warnText";
      } else if (cell.state == CellState::Failed) {
        bg = "dangerBg";
        fg = "dangerText";
      }
      p.setPen(cell.queued && !cell.running ? QPen(col("accentText"), 1)
                                            : QPen(Qt::NoPen));
      p.setBrush(col(bg));
      p.drawRoundedRect(chip, 6, 6);
      const bool main = i == row_ && c == column_;
      if (main || more_.contains(qint64(i) * 65536 + c)) {
        // A selected cell; a second, dotted ring on the one the keys act on.
        p.setPen(QPen(col("accent"), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(chip.adjusted(-3, -3, 3, 3), 8, 8);
        if (main && hasFocus()) {
          p.setPen(QPen(col("text"), 1, Qt::DotLine));
          p.drawRoundedRect(chip.adjusted(-6, -6, 6, 6), 10, 10);
        }
      }
      p.setPen(col(fg));
      p.setFont(pill);
      p.drawText(chip.adjusted(10, 0, -6, 0), Qt::AlignVCenter,
                 p.fontMetrics().elidedText(text, Qt::ElideRight,
                                            int(chip.width() - 16)));
    }
  }
}


// What a cell says on hover: its state in words, the place in the queue and
// what it waits for, why it waits or failed, and what to know about its run.
QString RunMatrix::cellTip(const MatrixCell &c) {
  QStringList lines;
  if (c.queued && !c.running) {
    lines << (!c.waitsFor.isEmpty()
                  ? tr("Queued: waiting for %1, which it is run after")
                        .arg(c.waitsFor)
                  : tr("Queued, number %1 in the queue").arg(c.place));
  } else {
    lines << stateText(c).trimmed();
    if (c.running && c.elapsedMs >= 0)
      lines << tr("running for %1").arg(RunWords::duration(c.elapsedMs / 1000));
    if (c.running && !c.doing.isEmpty())
      lines << c.doing; // "2/3 Calibrating … · about 4 min left"
    if (!c.running && !c.why.isEmpty())
      lines << c.why;
  }
  for (const QString &w : c.warnings)
    lines << QStringLiteral("⚠  ") + w;
  return lines.join(QLatin1Char('\n'));
}

bool RunMatrix::event(QEvent *e) {
  if (e->type() == QEvent::ToolTip) {
    const auto *help = static_cast<QHelpEvent *>(e);
    for (int i = 0; i < int(rows_.size()); ++i)
      for (int c = 0; c < int(columns_.size()); ++c)
        if (cellRect(i, c).contains(help->pos()) &&
            cells_[i][c].state != CellState::NotApplicable) {
          QToolTip::showText(help->globalPos(),
                             ui::helpText(cellTip(cells_[i][c])), this);
          return true;
        }
    // The full name where a row's name or a heading is cut short.
    int row = -1, column = -1;
    if (hit(help->pos(), &row, &column) && (row < 0 || column < 0)) {
      QToolTip::showText(help->globalPos(), labelTip(row, column), this);
      return true;
    }
    QToolTip::hideText();
    e->ignore();
    return true;
  }
  return QWidget::event(e);
}

void RunMatrix::mousePressEvent(QMouseEvent *e) {
  const QPointF pos = e->position();
  int column = column_, row = -1;
  for (int c = 0; c < int(columns_.size()); ++c)
    if (pos.x() >= cellRect(0, c).left() && pos.x() < cellRect(0, c).right())
      column = c;
  if (pos.y() >= kHeaderHeight)
    row = int((pos.y() - kHeaderHeight) / kRowHeight);
  if (row >= rows_.size())
    row = -1;
  if (pos.x() < kLabelWidth)
    column = column_;
  const bool onCell = row >= 0 && pos.x() >= kLabelWidth;
  if (e->button() == Qt::RightButton) {
    // The menu acts on the selection when the click is in it; else on what
    // is under the pointer (contextMenuEvent).
    const bool inSelection =
        onCell && selectedCells().contains(qMakePair(row, column));
    if (!inSelection)
      select(row, column);
    return;
  }
  if (onCell && (e->modifiers() & Qt::ControlModifier)) {
    toggle(row, column);
    return;
  }
  if (onCell && (e->modifiers() & Qt::ShiftModifier) && row_ >= 0 &&
      column_ >= 0) {
    // The block between the main cell and this one.
    const int r0 = std::min(row_, row), r1 = std::max(row_, row);
    const int c0 = std::min(column_, column), c1 = std::max(column_, column);
    more_.clear();
    for (int r = r0; r <= r1; ++r)
      for (int c = c0; c <= c1; ++c)
        if (r != row_ || c != column_)
          more_.insert(qint64(r) * 65536 + c);
    update();
    emit selectionChanged();
    return;
  }
  select(row, column);
}

void RunMatrix::contextMenuEvent(QContextMenuEvent *e) {
  int row = -1, column = -1;
  if (e->reason() == QContextMenuEvent::Keyboard) {
    if (row_ >= 0 && column_ >= 0)
      emit menuRequested(row_, column_,
                         mapToGlobal(cellRect(row_, column_).center().toPoint()));
    return;
  }
  if (hit(QPointF(e->pos()), &row, &column))
    emit menuRequested(row, column, e->globalPos());
}

void RunMatrix::mouseDoubleClickEvent(QMouseEvent *e) {
  if (e->position().y() >= kHeaderHeight && e->position().x() >= kLabelWidth &&
      row_ >= 0 && column_ >= 0)
    emit opened();
}

void RunMatrix::keyPressEvent(QKeyEvent *e) {
  const int rows = int(rows_.size()), columns = int(columns_.size());
  if (columns == 0) {
    QWidget::keyPressEvent(e);
    return;
  }
  int row = row_, column = std::max(0, column_);
  switch (e->key()) {
  case Qt::Key_Left:
    column = std::max(0, column - 1);
    break;
  case Qt::Key_Right:
    column = std::min(columns - 1, column + 1);
    break;
  case Qt::Key_Up:
    row = std::max(rows > 0 ? 0 : -1, row - 1);
    break;
  case Qt::Key_Down:
    row = std::min(rows - 1, row + 1);
    break;
  case Qt::Key_Home:
    row = rows > 0 ? 0 : -1;
    break;
  case Qt::Key_End:
    row = rows - 1;
    break;
  case Qt::Key_A:
    if (e->modifiers() & Qt::ControlModifier) {
      more_.clear();
      for (int r = 0; r < rows; ++r)
        for (int c = 0; c < columns; ++c)
          if (r != row_ || c != column_)
            more_.insert(qint64(r) * 65536 + c);
      if (row_ < 0 && rows > 0) {
        row_ = 0;
        column_ = std::max(0, column_);
        more_.remove(qint64(row_) * 65536 + column_);
      }
      update();
      emit selectionChanged();
      return;
    }
    QWidget::keyPressEvent(e);
    return;
  case Qt::Key_Return:
  case Qt::Key_Enter:
  case Qt::Key_Space:
    if (row_ >= 0 && column_ >= 0)
      emit activated();
    return;
  default:
    QWidget::keyPressEvent(e);
    return;
  }
  select(row, column);
}

void RunMatrix::focusInEvent(QFocusEvent *e) {
  QWidget::focusInEvent(e);
  if (row_ < 0 && !rows_.isEmpty() && !columns_.isEmpty())
    select(0, std::max(0, column_));
  update();
}

void RunMatrix::focusOutEvent(QFocusEvent *e) {
  QWidget::focusOutEvent(e);
  update();
}

// ---------------------------------------------------------------- recipe

namespace {

const QString kConfigKey = QStringLiteral("config_json");
const QString kFeaturesKey = QStringLiteral("features_recipe");

} // namespace

RecipeDialog::RecipeDialog(const Study &s, const Recipe &r, QWidget *parent)
    : QDialog(parent), recipe_(r) {
  setWindowTitle(tr("Recipe: %1").arg(toolName(r.tool)));
  name_ = new QLineEdit(r.name, this);
  table_ = new QTableWidget(this);
  table_->setObjectName(QStringLiteral("settingsTable"));
  table_->setColumnCount(2);
  table_->setHorizontalHeaderLabels({tr("Setting"), tr("Value")});
  table_->verticalHeader()->hide();
  table_->setShowGrid(false);
  table_->setAlternatingRowColors(true);
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft |
                                                  Qt::AlignVCenter);
  table_->setRowCount(int(r.settings.size()));
  int row = 0;
  for (auto it = r.settings.begin(); it != r.settings.end(); ++it, ++row) {
    // The readable name is shown; the key travels in the item.
    const SettingInfo info = settingInfo(r.tool, it.key());
    auto *k = new QTableWidgetItem(info.label);
    k->setData(Qt::UserRole, it.key());
    k->setToolTip(info.tooltip(it.key()));
    k->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    auto *v = new QTableWidgetItem(valueText(it.value()));
    v->setData(Qt::UserRole, it.value());
    v->setToolTip(info.tooltip(it.key()));
    if (isLongText(it.value()))
      v->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    table_->setItem(row, 0, k);
    table_->setItem(row, 1, v);
    if (r.tool == study::kToolClassification && it.key() == kFeaturesKey) {
      // Chosen from the study's features recipes, not typed as an id.
      featuresBox_ = new QComboBox(table_);
      featuresBox_->setObjectName(QStringLiteral("featuresRecipe"));
      featuresBox_->addItem(tr("(none)"), QString());
      for (const Recipe &o : s.recipes)
        if (o.tool == study::kToolFeatures)
          featuresBox_->addItem(o.name, o.id);
      const QString id = it.value().toString();
      if (!id.isEmpty() && featuresBox_->findData(id) < 0)
        featuresBox_->addItem(tr("%1 (no longer in the study)").arg(id), id);
      featuresBox_->setCurrentIndex(std::max(0, featuresBox_->findData(id)));
      ui::setHelp(featuresBox_, info.help);
      v->setText(QString());
      v->setFlags(Qt::ItemIsEnabled);
      table_->setCellWidget(row, 1, featuresBox_);
    }
    if (r.tool == study::kToolFeatures &&
        it.key() == QLatin1String("channels")) {
      // The sensors the scanned waveforms hold for the cases' stations are
      // offered; another one can still be typed (a location code, say).
      channelsBox_ = new QComboBox(table_);
      channelsBox_->setObjectName(QStringLiteral("channels"));
      channelsBox_->setEditable(true);
      channelsBox_->addItem(QString());
      channelsBox_->addItems(study::sensorChoices(s));
      channelsBox_->lineEdit()->setPlaceholderText(
          tr("automatic: the only sensor, or the one with the most data"));
      channelsBox_->setCurrentText(it.value().toString());
      ui::setHelp(channelsBox_, info.help);
      v->setText(QString());
      v->setFlags(Qt::ItemIsEnabled);
      table_->setCellWidget(row, 1, channelsBox_);
    }
  }
  table_->setColumnWidth(0, 250);

  QString note =
      tr("Values keep their kind: true/false, a number, text, or a list "
         "separated by commas. Changing a setting makes the recipe's earlier "
         "runs stale.");
  if (r.tool == study::kToolClassification) {
    note += QLatin1Char('\n') +
            (featuresBox_ && featuresBox_->count() > 1
                 ? tr("\"Features recipe\" is the recipe whose feature table "
                      "is classified. Classes are ranges of days before the "
                      "event.")
                 : tr("The study has no features recipe yet, and a "
                      "classification needs one to take its table from: add "
                      "a Features recipe, then choose it here. Classes are "
                      "ranges of days before the event."));
  } else if (r.tool == study::kToolFeatures) {
    note += QLatin1Char('\n') +
            tr("\"Features configuration\" is a config.json of the Features "
               "page; load it with the button below. Empty uses the "
               "defaults.");
  }
  auto *noteLabel = new QLabel(note, this);
  noteLabel->setObjectName(QStringLiteral("fieldLabel"));
  noteLabel->setWordWrap(true);
  auto *load =
      new QPushButton(tr("Load a file into the selected setting…"), this);
  load->setToolTip(ui::helpText(
      tr("Reads a text file (a config.json, a project.toml) into the "
         "selected setting. Only settings that hold text take a file.")));
  connect(load, &QPushButton::clicked, this, &RecipeDialog::loadFile);
  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  ui::setPrimary(buttons->button(QDialogButtonBox::Ok));
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  auto *form = new QFormLayout;
  form->addRow(tr("Name"), name_);
  auto *bottom = new QHBoxLayout;
  bottom->addWidget(load);
  bottom->addStretch(1);
  bottom->addWidget(buttons);
  auto *layout = new QVBoxLayout(this);
  layout->addLayout(form);
  layout->addWidget(table_, 1);
  layout->addWidget(noteLabel);
  if (r.tool == study::kToolFeatures) {
    // Which catalog the calibration reads is said, never left implicit in
    // the configuration's text.
    override_ = new QLabel(this);
    override_->setObjectName(QStringLiteral("calibrationCatalog"));
    override_->setWordWrap(true);
    override_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    clearOverride_ = new QPushButton(tr("Use the study's catalog"), this);
    clearOverride_->setObjectName(QStringLiteral("clearOverride"));
    clearOverride_->setToolTip(ui::helpText(
        tr("Takes the configuration's own calibration catalog out, so that "
           "this recipe reads the study's catalog like every other.")));
    connect(clearOverride_, &QPushButton::clicked, this, [this] {
      const int cfg = rowOf(kConfigKey);
      if (cfg >= 0)
        loadText(kConfigKey,
                 table_->item(cfg, 1)->data(Qt::UserRole).toString(), false);
    });
    auto *line = new QHBoxLayout;
    line->addWidget(override_, 1);
    line->addWidget(clearOverride_);
    layout->addLayout(line);
    showOverride();
  }
  layout->addLayout(bottom);
  resize(640, 620);
  ui::setHelp(name_, tr("The recipe's name: the column heading on the Runs "
                        "page and the entry in the Compare lists. The "
                        "result folders use an id made from the first "
                        "name, which does not change on a rename."));
}

int RecipeDialog::rowOf(const QString &key) const {
  for (int row = 0; row < table_->rowCount(); ++row)
    if (table_->item(row, 0)->data(Qt::UserRole).toString() == key)
      return row;
  return -1;
}

QString RecipeDialog::ownCatalog() const {
  const int row = rowOf(kConfigKey);
  if (recipe_.tool != study::kToolFeatures || row < 0)
    return {};
  Recipe r = recipe_;
  r.settings.insert(kConfigKey, table_->item(row, 1)->data(Qt::UserRole));
  return study::calibrationOverride(r);
}

void RecipeDialog::showOverride() {
  if (!override_)
    return;
  const QString own = ownCatalog();
  override_->setText(
      own.isEmpty()
          ? tr("Calibration catalog: the study's.")
          : tr("⚠  Calibration catalog: the configuration's own, %1. This "
               "recipe does not read the study's catalog.")
                .arg(QDir::toNativeSeparators(own)));
  clearOverride_->setVisible(!own.isEmpty());
}

bool RecipeDialog::loadText(const QString &key, const QString &text,
                            bool keepOwnCatalog) {
  const int row = rowOf(key);
  if (row < 0)
    return false;
  QTableWidgetItem *v = table_->item(row, 1);
  if (v->data(Qt::UserRole).metaType().id() != QMetaType::QString ||
      table_->cellWidget(row, 1))
    return false;
  QString value = text;
  if (recipe_.tool == study::kToolFeatures && key == kConfigKey &&
      !keepOwnCatalog)
    // The study's catalog is used: the configuration's own name is cleared.
    value = api::RunsService::withStudyCatalog(text);
  v->setData(Qt::UserRole, value);
  v->setText(valueText(value));
  v->setFlags(isLongText(value) ? Qt::ItemIsEnabled | Qt::ItemIsSelectable
                                : Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                                      Qt::ItemIsEditable);
  showOverride();
  return true;
}

void RecipeDialog::loadFile() {
  int row = table_->currentRow();
  if (row < 0 && recipe_.tool == study::kToolFeatures)
    row = rowOf(kConfigKey); // the only setting a file can go into
  if (row < 0) {
    QMessageBox::information(
        this, windowTitle(),
        tr("Select the setting the file is for first (a setting that holds "
           "text)."));
    return;
  }
  const QTableWidgetItem *v = table_->item(row, 1);
  if (v->data(Qt::UserRole).metaType().id() != QMetaType::QString ||
      table_->cellWidget(row, 1)) {
    QMessageBox::information(this, windowTitle(),
                             tr("Only a text setting can take a file."));
    return;
  }
  const QString path = ui::pickFile(this, settings,
                                    QStringLiteral("recipeFile"), windowTitle());
  if (path.isEmpty())
    return;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    QMessageBox::warning(this, windowTitle(), f.errorString());
    return;
  }
  const QString text = QString::fromUtf8(f.readAll());
  const QString key = table_->item(row, 0)->data(Qt::UserRole).toString();
  bool keep = true;
  if (recipe_.tool == study::kToolFeatures && key == kConfigKey) {
    Recipe probe = recipe_;
    probe.settings.insert(kConfigKey, text);
    const QString own = study::calibrationOverride(probe);
    if (!own.isEmpty()) {
      QMessageBox box(QMessageBox::Question, windowTitle(),
                      tr("This configuration names a calibration catalog of "
                         "its own:\n%1\n\nIn a study every case is normally "
                         "calibrated on the study's catalog. Which one "
                         "should this recipe read?")
                          .arg(QDir::toNativeSeparators(own)),
                      QMessageBox::NoButton, this);
      QPushButton *studys =
          box.addButton(tr("The study's catalog"), QMessageBox::AcceptRole);
      box.addButton(tr("The configuration's own"), QMessageBox::RejectRole);
      box.setDefaultButton(studys);
      box.exec();
      keep = box.clickedButton() != studys;
    }
  }
  loadText(key, text, keep);
}

void RecipeDialog::accept() {
  Recipe next = recipe_;
  if (!name_->text().trimmed().isEmpty())
    next.name = name_->text().trimmed();
  for (int row = 0; row < table_->rowCount(); ++row) {
    const QString k = table_->item(row, 0)->data(Qt::UserRole).toString();
    const QTableWidgetItem *v = table_->item(row, 1);
    const QVariant old = v->data(Qt::UserRole);
    if (featuresBox_ && table_->cellWidget(row, 1) == featuresBox_) {
      next.settings.insert(k, featuresBox_->currentData().toString());
      continue;
    }
    if (channelsBox_ && table_->cellWidget(row, 1) == channelsBox_) {
      next.settings.insert(k, channelsBox_->currentText().trimmed().toUpper());
      continue;
    }
    if (isLongText(old) || v->text() == valueText(old)) {
      next.settings.insert(k, old);
      continue;
    }
    bool ok = false;
    const QVariant parsed = parseAs(old, v->text(), &ok);
    if (!ok) {
      QMessageBox::warning(
          this, windowTitle(),
          tr("%1: \"%2\" is not the kind of value this setting takes.")
              .arg(table_->item(row, 0)->text(), v->text()));
      return;
    }
    next.settings.insert(k, parsed);
  }
  if (next.settings != recipe_.settings)
    next.revision = recipe_.revision + 1;
  recipe_ = next;
  QDialog::accept();
}

// ------------------------------------------------------------------ page

RunsPage::RunsPage(AppContext &ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx) {
  confirm = [this](const QString &title, const QString &text) {
    return QMessageBox::question(this, title, text) == QMessageBox::Yes;
  };
  stack_ = new QStackedWidget(this);

  // No study open: the window's own bar above offers New and Open.
  noStudy_ = new QLabel(this);
  noStudy_->setObjectName(QStringLiteral("bigHint"));
  noStudy_->setAlignment(Qt::AlignCenter);
  noStudy_->setWordWrap(true);
  stack_->addWidget(noStudy_);

  auto *main = new QWidget(this);
  run_ = new QPushButton(main);
  run_->setObjectName(QStringLiteral("runAll"));
  ui::setPrimary(run_);
  stop_ = new QPushButton(main);
  stop_->setObjectName(QStringLiteral("stopBatch"));
  runOne_ = new QPushButton(main);
  runOne_->setObjectName(QStringLiteral("runOne"));
  new_ = new QToolButton(main);
  new_->setObjectName(QStringLiteral("studySwitch"));
  new_->setPopupMode(QToolButton::InstantPopup);
  auto *menu = new QMenu(new_);
  new_->setMenu(menu);
  connect(menu, &QMenu::aboutToShow, this, [this, menu] {
    menu->clear();
    for (const QString &tool : study::recipeTools())
      menu->addAction(toolName(tool), this, [this, tool] { newRecipe(tool); });
  });
  edit_ = new QPushButton(main);
  remove_ = new QPushButton(main);
  hint_ = new QLabel(main);
  hint_->setObjectName(QStringLiteral("fieldLabel"));
  hint_->setWordWrap(true);
  recal_ = new QPushButton(main);
  recal_->setObjectName(QStringLiteral("recalibrate"));
  recal_->hide();
  // The recipes are made and changed under the table.
  auto *recipeRow = new QHBoxLayout;
  recipeRow->setSpacing(8);
  recipeRow->addWidget(new_);
  recipeRow->addWidget(edit_);
  recipeRow->addWidget(remove_);
  recipeRow->addSpacing(8);
  recipeRow->addWidget(hint_, 1);

  // What to do next, when the matrix alone does not say it.
  guide_ = new QLabel(main);
  guide_->setObjectName(QStringLiteral("runsGuide"));
  guide_->setWordWrap(true);
  guideGo_ = new QPushButton(main);
  guideGo_->setObjectName(QStringLiteral("runsGuideGo"));
  auto *guideRow = new QHBoxLayout;
  guideRow->addWidget(guide_, 1);
  guideRow->addWidget(guideGo_);

  // Which rows are shown, when the study has many.
  filter_ = new QLineEdit(main);
  filter_->setObjectName(QStringLiteral("runsFilter"));
  filter_->setClearButtonEnabled(true);
  filter_->setMinimumWidth(250);
  filter_->setMaximumWidth(320);
  show_ = new QComboBox(main);
  show_->setObjectName(QStringLiteral("runsShow"));
  shown_ = new QLabel(main);
  shown_->setObjectName(QStringLiteral("fieldLabel"));
  disk_ = new QPushButton(main);
  disk_->setObjectName(QStringLiteral("studyOnDisk"));
  auto *filterRow = new QHBoxLayout;
  filterRow->addWidget(filter_);
  filterRow->addWidget(show_);
  filterRow->addWidget(shown_, 1);
  filterRow->addWidget(disk_);

  matrix_ = new RunMatrix(ctx_.theme, main);
  auto *scroll = new QScrollArea(main);
  scroll->setWidget(matrix_);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  cellInfo_ = new QLabel(main);
  cellInfo_->setObjectName(QStringLiteral("cellInfo"));
  cellInfo_->setWordWrap(true);
  cellInfo_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  fix_ = new QPushButton(main);
  fix_->setObjectName(QStringLiteral("fixCell"));
  showLog_ = new QPushButton(main);
  showLog_->setObjectName(QStringLiteral("showLog"));
  openFolder_ = new QPushButton(main);
  openFolder_->setObjectName(QStringLiteral("openFolder"));
  // The selected cell: what it says, and what can be done with it.
  auto *cellCard = new Card(main);
  cellCard->setObjectName(QStringLiteral("cellCard"));
  cellCard_ = cellCard;
  cellCard->setBodyMargins(14);
  cellCard->body()->setSpacing(8);
  cellCard->body()->addWidget(cellInfo_);
  auto *cellButtons = new QHBoxLayout;
  cellButtons->setSpacing(8);
  cellButtons->addWidget(runOne_);
  cellButtons->addWidget(recal_);
  cellButtons->addStretch(1);
  cellButtons->addWidget(fix_);
  cellButtons->addWidget(showLog_);
  cellButtons->addWidget(openFolder_);
  cellCard->body()->addLayout(cellButtons);
  ui::setLook(runOne_, ui::Look::Outline);

  auto *card = new QFrame(main);
  card->setObjectName(QStringLiteral("card"));
  recipeTitle_ = new QLabel(card);
  recipeTitle_->setObjectName(QStringLiteral("cardTitle"));
  // A recipe's name and tool can be long: the title wraps.
  recipeTitle_->setWordWrap(true);
  recipeTable_ = new QTableWidget(card);
  recipeTable_->setObjectName(QStringLiteral("recipeTable"));
  recipeTable_->setColumnCount(3);
  recipeTable_->verticalHeader()->hide();
  recipeTable_->setShowGrid(false);
  recipeTable_->setAlternatingRowColors(true);
  recipeTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  recipeTable_->setSelectionMode(QAbstractItemView::NoSelection);
  recipeTable_->horizontalHeader()->setStretchLastSection(true);
  recipeTable_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft |
                                                        Qt::AlignVCenter);
  auto *cardLayout = new QVBoxLayout(card);
  cardLayout->setContentsMargins(16, 12, 16, 12);
  cardLayout->addWidget(recipeTitle_);
  cardLayout->addWidget(recipeTable_, 1);

  // What ran, when, how long and how it ended: read from the run folders.
  auto *activityPage = new QWidget(main);
  activity_ = new QTableWidget(activityPage);
  activity_->setObjectName(QStringLiteral("activityTable"));
  activity_->setColumnCount(7);
  activity_->verticalHeader()->hide();
  activity_->setShowGrid(false);
  activity_->setAlternatingRowColors(true);
  activity_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  activity_->setSelectionBehavior(QAbstractItemView::SelectRows);
  activity_->setSelectionMode(QAbstractItemView::SingleSelection);
  activity_->horizontalHeader()->setStretchLastSection(true);
  activity_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft |
                                                     Qt::AlignVCenter);
  activity_->setSortingEnabled(true);
  zone_ = new QLabel(activityPage);
  zone_->setObjectName(QStringLiteral("fieldLabel"));
  auto *activityLayout = new QVBoxLayout(activityPage);
  activityLayout->setContentsMargins(0, 8, 0, 0);
  activityLayout->addWidget(activity_, 1);
  activityLayout->addWidget(zone_);
  tabs_ = new QTabWidget(main);
  tabs_->setObjectName(QStringLiteral("runsTabs"));
  tabs_->addTab(card, QString());
  tabs_->addTab(activityPage, QString());

  // The table on a card whose header has the page's two main actions; the
  // rows it shows above it, the recipes under it.
  matrixCard_ = new Card(main);
  matrixCard_->setObjectName(QStringLiteral("runsCard"));
  matrixCard_->setIcon(QStringLiteral("runs"));
  matrixCard_->addAction(stop_);
  matrixCard_->addAction(run_);
  matrixCard_->setBodyMargins(14);
  matrixCard_->body()->setSpacing(10);
  // The recipes first, right under the banner that names "New recipe"; the
  // matrix they fill follows.
  matrixCard_->body()->addLayout(recipeRow);
  matrixCard_->body()->addLayout(filterRow);
  matrixCard_->body()->addWidget(scroll, 1);

  // What to do next, over everything, when there is something to say.
  auto *guideBox = new QFrame(main);
  guideBox->setObjectName(QStringLiteral("runsGuideBox"));
  guideBox->setLayout(guideRow);
  guideRow->setContentsMargins(14, 8, 10, 8);
  ui::setLook(guideGo_, ui::Look::Dark);
  guideBox_ = guideBox;

  auto *lower = new QWidget(main);
  auto *lowerLayout = new QVBoxLayout(lower);
  lowerLayout->setContentsMargins(0, 0, 0, 0);
  lowerLayout->setSpacing(10);
  lowerLayout->addWidget(cellCard);
  lowerLayout->addWidget(tabs_, 1);
  auto *split = new QSplitter(Qt::Vertical, main);
  split->setObjectName(QStringLiteral("runsSplit"));
  split->setChildrenCollapsible(false);
  split->addWidget(matrixCard_);
  // The selected cell and the tabs scroll when the window is short.
  auto *lowerScroll = new QScrollArea(main);
  lowerScroll->setWidget(lower);
  lowerScroll->setWidgetResizable(true);
  lowerScroll->setFrameShape(QFrame::NoFrame);
  split->addWidget(lowerScroll);
  split->setStretchFactor(0, 3);
  split->setStretchFactor(1, 2);
  ui::persistSplitter(split, ctx_.settings, QStringLiteral("runs/split"));

  auto *mainLayout = new QVBoxLayout(main);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(10);
  mainLayout->addWidget(guideBox);
  mainLayout->addWidget(split, 1);
  stack_->addWidget(main);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(stack_);

  // While jobs run their progress is redrawn; the service reads the disk
  // again when a job ends.
  tick_ = new QTimer(this);
  tick_->setInterval(700);
  connect(tick_, &QTimer::timeout, this, [this] {
    render(false);
    if (runs().status().running == 0)
      tick_->stop();
  });
  connect(run_, &QPushButton::clicked, this, &RunsPage::runAll);
  connect(stop_, &QPushButton::clicked, this, &RunsPage::stopBatch);
  connect(runOne_, &QPushButton::clicked, this, [this] { runSelected(); });
  connect(recal_, &QPushButton::clicked, this, [this] { runSelected(true); });
  connect(edit_, &QPushButton::clicked, this, &RunsPage::editRecipe);
  connect(remove_, &QPushButton::clicked, this, &RunsPage::removeRecipe);
  connect(fix_, &QPushButton::clicked, this, &RunsPage::fixSelected);
  connect(showLog_, &QPushButton::clicked, this,
          [this] { showLog(showLog_->property("log").toString()); });
  connect(openFolder_, &QPushButton::clicked, this,
          &RunsPage::openSelectedFolder);
  connect(guideGo_, &QPushButton::clicked, this, [this] {
    const QString page = guideGo_->property("page").toString();
    if (ctx_.nav && !page.isEmpty())
      ctx_.nav->show(page);
  });
  connect(matrix_, &RunMatrix::selectionChanged, this,
          &RunsPage::showSelection);
  // Enter runs the cell when it can run; otherwise it does what the cell
  // needs (go to Cases, edit the recipe). A double click opens the folder.
  connect(matrix_, &RunMatrix::activated, this, [this] {
    if (runOne_->isEnabled())
      runSelected();
    else if (!fix_->isHidden())
      fixSelected();
  });
  connect(matrix_, &RunMatrix::opened, this, &RunsPage::openSelectedFolder);
  connect(matrix_, &RunMatrix::menuRequested, this, &RunsPage::showMenu);
  connect(filter_, &QLineEdit::textChanged, this, &RunsPage::applyFilter);
  connect(show_, &QComboBox::activated, this, &RunsPage::applyFilter);
  connect(disk_, &QPushButton::clicked, this,
          [this] { showStudyOnDisk(ctx_, this); });
  connect(activity_->horizontalHeader(), &QHeaderView::sectionClicked, this,
          [this] { activity_->setProperty("sorted", true); });
  // A double click on a line of the activity list selects its cell.
  connect(activity_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
    const QTableWidgetItem *it = activity_->item(row, 0);
    if (!it || !ctx_.study->isOpen())
      return;
    const QString k = it->data(Qt::UserRole).toString();
    const int recipes = int(ctx_.study->study().recipes.size());
    for (int i = 0; k.split('|').size() == 3 && i < int(runs().rows().size());
         ++i)
      for (int j = 0; j < recipes; ++j)
        if (runs().keyAt(i, j) == k)
          matrix_->select(i, j);
  });
  // The widths the reader gave the columns are kept.
  if (ctx_.settings) {
    const auto keep = [this](QTableWidget *t, const char *name) {
      const QString key = QStringLiteral("runs/") + QLatin1String(name);
      const QByteArray state = ctx_.settings->value(key).toByteArray();
      if (!state.isEmpty())
        t->horizontalHeader()->restoreState(state);
      connect(t->horizontalHeader(), &QHeaderView::sectionResized, this,
              [this, t, key] {
                ctx_.settings->setValue(key, t->horizontalHeader()->saveState());
              });
    };
    keep(activity_, "activityColumns");
    tabs_->setCurrentIndex(
        std::clamp(ctx_.settings->value(QStringLiteral("runs/tab")).toInt(), 0, 1));
    connect(tabs_, &QTabWidget::currentChanged, this, [this](int i) {
      ctx_.settings->setValue(QStringLiteral("runs/tab"), i);
    });
  }
  // The service reads the cells (when the study changes, a run ends, …) and
  // keeps the queue; the page draws what it has.
  connect(&runs(), &api::RunsService::changed, this, [this] {
    render();
    fillActivity();
  });
  connect(&runs(), &api::RunsService::queueChanged, this, [this] {
    render();
    if (runs().status().running > 0 && !tick_->isActive())
      tick_->start();
  });
  // A step's "Run" (runRecipe() says what it does). Whether the window
  // brings this page forward is the window's business: a step's Run button
  // asks it not to ({kNavShow: false}, core/module.h).
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              const QString recipe =
                  args.value(QStringLiteral("runRecipe")).toString();
              if (id != QLatin1String("runs") || recipe.isEmpty())
                return;
              runRecipe(recipe, args.value(QStringLiteral("case")).toString(),
                        args.value(QStringLiteral("station")).toString());
            });

  retranslate();
  applyFilter(); // reads the cells, for this page's filter
}

RunsPage::~RunsPage() {
  reportQueue(0); // nothing waits on a page that is gone
}

api::RunsService &RunsPage::runs() const { return ctx_.api->runs(); }

void RunsPage::reportQueue(int waiting) {
  if (ctx_.queue)
    ctx_.queue->set(QStringLiteral("runs"), waiting);
}

void RunsPage::applyFilter() {
  const int mode = std::max(0, show_->currentIndex());
  runs().setFilter(filter_->text(), mode == 1   ? api::RunsShow::Attention
                                    : mode == 2 ? api::RunsShow::NotDone
                                    : mode == 3 ? api::RunsShow::Going
                                                : api::RunsShow::All);
}

void RunsPage::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    if (ctx_.api)
      runs().refresh(); // the reasons are text, too
  }
  QWidget::changeEvent(e);
}

void RunsPage::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  // Another page, or the user, may have changed what is on disk.
  runs().refresh();
}

void RunsPage::retranslate() {
  noStudy_->setText(tr("No study is open.\nA study is a folder that holds "
                       "the cases, the recipes and every result. Start or "
                       "open one with the buttons above."));
  stop_->setText(tr("Stop"));
  matrixCard_->setTitle(tr("Runs: which recipe on which case"));
  cellCard_->setTitle(tr("Selected cell"));
  recal_->setText(tr("Recalibrate"));
  recal_->setToolTip(ui::helpText(
      tr("Runs the selected features cell with a new calibration. A "
         "features run keeps its calibration (the chaos parameters fitted "
         "on the station's quiet periods) and a later run of the same cell "
         "uses it again as long as the data, the catalog, the station, the "
         "span and the calibration settings are the same; this button makes "
         "it afresh all the same.")));
  runOne_->setText(tr("Run the selected cell"));
  // Wide enough for either of its two labels (see showSelection).
  runOne_->setMinimumWidth(
      std::max({runOne_->fontMetrics().horizontalAdvance(
                    tr("Run the selected cell")),
                runOne_->fontMetrics().horizontalAdvance(
                    tr("Take out of the queue")),
                runOne_->fontMetrics().horizontalAdvance(tr("Stop this run")),
                runOne_->fontMetrics().horizontalAdvance(
                    tr("Run the %n selected cell(s)", nullptr, 99))}) +
      40);
  filter_->setPlaceholderText(tr("show rows with… (case or station)"));
  ui::setHelp(filter_,
              tr("Shows only the rows whose case name or station contains "
                 "this text. The buttons then act on the rows shown; runs "
                 "of hidden rows go on."));
  {
    const int was = std::max(0, show_->currentIndex());
    show_->clear();
    show_->addItem(tr("All rows"));
    show_->addItem(tr("Rows with a failed or waiting cell"));
    show_->addItem(tr("Rows with a cell that is not done"));
    show_->addItem(tr("Rows that are running or queued"));
    show_->setCurrentIndex(was);
  }
  ui::setHelp(show_, tr("Which rows are shown: all of them, or only those "
                        "that need attention. \"Not done\" is missing, "
                        "stale, failed or waiting."));
  disk_->setText(tr("Study on disk…"));
  disk_->setToolTip(ui::helpText(
      tr("Shows what the study's results take on disk, per case and "
         "recipe, and what is left over (working folders of runs that "
         "crashed, files of failed runs, results of removed cases and "
         "recipes), with a way to remove the leftovers.")));
  tabs_->setTabText(0, tr("Recipe"));
  tabs_->setTabText(1, tr("Activity"));
  tabs_->setTabToolTip(
      1, ui::helpText(tr("What ran, when, for how long and how it ended, "
                         "read from the run folders: also what ran while "
                         "you were away. A stopped run leaves nothing and is "
                         "not listed.")));
  activity_->setHorizontalHeaderLabels({tr("Ended"), tr("Case"), tr("Station"),
                                        tr("Recipe"), tr("Outcome"),
                                        tr("Took"), tr("Note")});
  activity_->setToolTip(ui::helpText(
      tr("Latest first; click a heading to sort. A double click selects "
         "the run's cell in the table above.")));
  zone_->setText(RunWords::zoneNote());
  new_->setText(tr("New recipe  ▾"));
  edit_->setText(tr("Edit recipe…"));
  remove_->setText(tr("Remove recipe"));
  showLog_->setText(tr("Show log"));
  openFolder_->setText(tr("Open folder"));
  hint_->setText(tr("A recipe is one tool's saved settings; the same recipe "
                    "on every case is the same analysis."));
  run_->setToolTip(ui::helpText(
      tr("Queues every cell that is missing or stale. A few run at a time "
         "(the number is on the Settings page), the others show Queued; "
         "it goes on to the cells they unblock (a classification after its "
         "features).")));
  stop_->setToolTip(ui::helpText(
      tr("Stops the runs this page started and empties the queue: the "
         "waiting cells are what they were before. A stopped run leaves "
         "nothing behind; what was finished before stays as it was.")));
  runOne_->setToolTip(ui::helpText(
      tr("Runs the recipe of the selected cell on its case and station. A "
         "cell that is already done is run again only after you confirm; "
         "its results are replaced when the new run has succeeded. On a "
         "cell that is running the button stops that one run, on a queued "
         "one it takes it out of the queue; the other runs go on. With "
         "several cells selected (Ctrl or Shift and a click) it runs them "
         "all. A right click on a cell, a row or a heading has more.")));
  new_->setToolTip(ui::helpText(
      tr("Adds a recipe: one tool's settings under a name, run on every "
         "case. Indicators run once per case; Features and Classification "
         "once per station. A classification needs a features recipe.")));
  edit_->setToolTip(ui::helpText(
      tr("Changes the settings of the selected column's recipe. A changed "
         "setting raises the revision and marks its finished runs stale; "
         "you are asked first when there are any.")));
  remove_->setToolTip(ui::helpText(
      tr("Takes the selected column's recipe out of the study. The result "
         "folders stay on disk.")));
  showLog_->setToolTip(ui::helpText(
      tr("Shows what the selected cell's last run wrote (run.log in its "
         "folder), also for a run that failed.")));
  openFolder_->setToolTip(ui::helpText(
      tr("Opens the selected cell's result folder in the file manager.")));
  guideGo_->setToolTip(
      ui::helpText(tr("Opens the page where the next step is done.")));
  recipeTable_->setHorizontalHeaderLabels(
      {tr("Setting"), tr("Value"), tr("Across cases")});
}

api::RunsCellRef RunsPage::refAt(int row, int column) const {
  return runs().refAt(row, column);
}

std::optional<api::RunsCellInfo> RunsPage::infoAt(int row, int column) const {
  const api::RunsCellRef ref = refAt(row, column);
  if (ref.recipeId.isEmpty())
    return std::nullopt;
  return runs().cellInfo(ref);
}

void RunsPage::fillActivity() {
  if (!ctx_.study->isOpen())
    return;
  // Sorts by the number it holds (a duration), not by its text.
  class Number : public QTableWidgetItem {
  public:
    Number(const QString &text, qint64 value) : QTableWidgetItem(text) {
      setData(Qt::UserRole + 1, value);
    }
    bool operator<(const QTableWidgetItem &o) const override {
      return data(Qt::UserRole + 1).toLongLong() <
             o.data(Qt::UserRole + 1).toLongLong();
    }
  };
  const QList<study::Activity> list = runs().activity();
  const int column = activity_->horizontalHeader()->sortIndicatorSection();
  const Qt::SortOrder order = activity_->horizontalHeader()->sortIndicatorOrder();
  const bool chosen = activity_->property("sorted").toBool();
  activity_->setSortingEnabled(false);
  activity_->setRowCount(int(list.size()));
  for (int i = 0; i < int(list.size()); ++i) {
    const study::Activity &a = list[i];
    const QString k = api::RunsService::key(a.caseId, a.station, a.recipeId);
    const QString outcome =
        a.ok ? (a.warnings.isEmpty() ? tr("✓  Done") : tr("✓  Done  ⚠"))
             : tr("✕  Failed");
    const QString note =
        a.ok ? a.warnings.join(QStringLiteral(" · ")) : a.error;
    const QStringList cols{RunWords::moment(a.finished), a.caseName,
                           a.station.isEmpty() ? QStringLiteral("–") : a.station,
                           a.recipeName, outcome};
    for (int j = 0; j < int(cols.size()); ++j) {
      auto *item = new QTableWidgetItem(cols[j]);
      item->setData(Qt::UserRole, k);
      item->setToolTip(QDir::toNativeSeparators(a.dir));
      activity_->setItem(i, j, item);
    }
    auto *took = new Number(RunWords::duration(a.seconds()), a.seconds());
    took->setData(Qt::UserRole, k);
    took->setToolTip(
        tr("started %1, ended %2")
            .arg(RunWords::moment(a.started), RunWords::moment(a.finished)));
    activity_->setItem(i, 5, took);
    auto *why = new QTableWidgetItem(note.simplified());
    why->setData(Qt::UserRole, k);
    why->setToolTip(note.isEmpty() ? QString() : ui::helpText(note));
    activity_->setItem(i, 6, why);
  }
  activity_->setSortingEnabled(true);
  // Latest first until the reader sorts by something else.
  if (chosen)
    activity_->sortByColumn(column, order);
  else
    activity_->sortByColumn(0, Qt::DescendingOrder);
  tabs_->setTabText(1, list.isEmpty() ? tr("Activity")
                                      : tr("Activity (%1)").arg(list.size()));
}

namespace {
// What the matrix draws of a cell: its state from disk and what goes on in
// it, with the running job's progress.
MatrixCell drawn(const Cell *cell, const api::RunsLive &live, const Job *job) {
  MatrixCell m;
  if (cell) {
    m.state = cell->state;
    m.why = cell->why;
    m.warnings = cell->warnings;
  }
  if (live.running && job) {
    m.running = true;
    m.fraction = job->progress().fraction;
    m.doing = job->progress().text;
    m.elapsedMs = job->elapsedMs();
  } else if (live.queued) {
    m.queued = true;
    m.place = live.place;
  } else if (!live.waitsFor.isEmpty()) {
    // In a batch, behind the cell it stands on.
    m.queued = true;
    m.waitsFor = live.waitsFor;
  }
  return m;
}
} // namespace

void RunsPage::render(bool selection) {
  const bool open = ctx_.study->isOpen();
  stack_->setCurrentIndex(open ? 1 : 0);
  if (!open) {
    reportQueue(0);
    return;
  }
  const api::RunsService &service = runs();
  const Study &s = ctx_.study->study();
  const QList<api::RunsRow> &rows = service.rows();
  shown_->setText(
      service.allRows() != rows.size()
          ? tr("%1 of %2 rows shown").arg(rows.size()).arg(service.allRows())
          : QString());
  QStringList labels;
  QList<RunMatrix::RowName> names;
  QString lastCase;
  for (const api::RunsRow &row : rows) {
    const Case *c = s.findCase(row.caseId);
    const QString name = c ? c->name : row.caseId;
    labels << (row.station.isEmpty()
                   ? name
                   : name + QStringLiteral(" · ") + row.station);
    RunMatrix::RowName n;
    n.caseName = name;
    if (c) {
      const QString date =
          c->time.toUTC().date().toString(QStringLiteral("yyyy-MM-dd"));
      n.caseNote = c->reference
                       ? tr("reference · %1").arg(date)
                       : QStringLiteral("M%1 · %2")
                             .arg(QString::number(c->magnitude, 'f', 1), date);
    }
    n.station = row.station;
    n.firstOfCase = row.caseId != lastCase;
    lastCase = row.caseId;
    names << n;
  }
  QList<QPair<QString, QString>> columns;
  for (const Recipe &r : s.recipes)
    columns << qMakePair(r.name, r.tool);
  QList<QList<MatrixCell>> cells;
  int waiting = 0, done = 0;
  for (int i = 0; i < int(rows.size()); ++i) {
    QList<MatrixCell> line;
    for (int j = 0; j < int(s.recipes.size()); ++j) {
      const Cell *cell = service.cellAt(i, j);
      const api::RunsLive live = service.liveAt(i, j);
      const Job *job =
          live.running ? ctx_.api->jobs().find(live.jobId) : nullptr;
      waiting += cell && cell->state == CellState::Blocked ? 1 : 0;
      done += cell && cell->state == CellState::Done ? 1 : 0;
      line << drawn(cell, live, job);
    }
    cells << line;
  }
  matrix_->setContents(labels, columns, cells, names);
  const api::RunsStatus st = service.status();
  const int todo = st.runnable;
  const QString &locked = st.locked;
  run_->setText(tr("Run missing and stale (%1)").arg(todo));
  run_->setEnabled(todo > 0 && locked.isEmpty());
  stop_->setEnabled(st.batch || st.running > 0 || st.queueLength > 0);

  // The next step, in words, with the page that it is done on.
  QString guide, page, go;
  const int inQueue = st.queued;
  // The shell counts what waits here (status strip, the quit question).
  reportQueue(inQueue);
  if (!locked.isEmpty()) {
    // Before anything else: why no run can be started here, and where the
    // study's folder is looked at.
    guide = locked;
    page = QStringLiteral("cases");
    go = tr("Go to Cases");
  } else if (st.running > 0 || inQueue > 0) {
    // What is going on: how many run, how many wait their turn.
    guide = tr("%1 running, %2 queued (%3 at a time; the number is on the "
               "Settings page).")
                .arg(st.running)
                .arg(inQueue)
                .arg(st.atOnce);
    if (st.batchStarted.isValid() && st.batchAsked > 0) {
      // How the batch is doing; a time left only once a run of it has ended,
      // and as an estimate from those.
      guide +=
          QLatin1Char(' ') + tr("Started %1: %2 of %3 done")
                                 .arg(RunWords::clock(st.batchStarted))
                                 .arg(st.batchDone)
                                 .arg(std::max(st.batchAsked, st.batchDone));
      const int left = st.running + inQueue;
      if (st.batchDone > 0 && left > 0)
        guide += tr(", about %1 left")
                     .arg(RunWords::duration(st.batchMs / st.batchDone / 1000 *
                                             left / st.atOnce));
      guide += QLatin1Char('.');
    }
    if (!st.note.isEmpty())
      guide += QLatin1Char(' ') + st.note;
  } else if (!st.note.isEmpty()) {
    guide = st.note;
  } else if (s.cases.isEmpty()) {
    guide = tr("This study has no cases yet. A case is an earthquake (or a "
               "reference date) and the stations it is studied from.");
    page = QStringLiteral("cases");
    go = tr("Add cases…");
  } else if (s.recipes.isEmpty()) {
    guide = tr("No recipes yet. Use New recipe to save one tool's settings; "
               "the recipe is then run on every case.");
  } else if (todo == 0 && st.running == 0 && done > 0 && waiting == 0) {
    guide = tr("Every cell has a finished run.");
    page = QStringLiteral("compare");
    go = tr("Compare the results");
  } else if (todo == 0 && st.running == 0 && waiting > 0) {
    guide = tr("%n cell(s) are waiting for something. Select one to see "
               "what it needs and where that is set.",
               nullptr, waiting);
  }
  guide_->setText(guide);
  guideBox_->setVisible(!guide.isEmpty());
  guideGo_->setText(go);
  guideGo_->setProperty("page", page);
  guideGo_->setVisible(!go.isEmpty() && ctx_.nav != nullptr);
  if (selection)
    showSelection();
}

void RunsPage::showSelection() {
  if (!ctx_.study->isOpen())
    return;
  const api::RunsService &service = runs();
  const Study &s = ctx_.study->study();
  const int col = matrix_->selectedColumn(), row = matrix_->selectedRow();
  const Recipe *r =
      col >= 0 && col < s.recipes.size() ? &s.recipes[col] : nullptr;
  edit_->setEnabled(r != nullptr);
  remove_->setEnabled(r != nullptr);
  QString info, dir, log, fixText, fixHelp;
  study::Fix fix = study::Fix::None;
  bool canRun = false, isQueued = false, isRunning = false;
  const std::optional<api::RunsCellInfo> ci =
      r ? infoAt(row, col) : std::nullopt;
  if (ci) {
    const Cell *cell = &ci->cell;
    const Job *job =
        ci->live.running ? ctx_.api->jobs().find(ci->live.jobId) : nullptr;
    MatrixCell m;
    m.state = cell->state;
    m.running = ci->live.running;
    if (job) {
      m.fraction = job->progress().fraction;
      m.doing = job->progress().text;
    }
    m.queued = ci->live.queued;
    m.place = ci->live.place;
    isQueued = m.queued;
    info = RunMatrix::stateText(m).trimmed();
    if (m.queued)
      info = tr("⋯  Queued, number %1 of %2: it starts when a run before it "
                "has ended (%3 run at a time)")
                 .arg(m.place)
                 .arg(service.status().queueLength)
                 .arg(service.atOnce());
    else if (m.running && !m.doing.isEmpty())
      info += QStringLiteral(" — ") + m.doing;
    else if (!m.running && !cell->why.isEmpty())
      info += QStringLiteral(" — ") + cell->why;
    for (const QString &w : cell->warnings)
      info += QStringLiteral("\n⚠  ") + w;
    if (m.running && job)
      info +=
          QStringLiteral(" · ") +
          tr("running for %1").arg(RunWords::duration(job->elapsedMs() / 1000));
    if (cell->record && cell->record->finished.isValid()) {
      // When the finished run ended and how long it took (local time; the
      // zone is said under the activity list).
      const qint64 took = cell->record->started.isValid()
                              ? cell->record->started.secsTo(
                                    cell->record->finished)
                              : -1;
      info += QStringLiteral(" · ") +
              (took >= 0 ? tr("last run ended %1, took %2")
                               .arg(RunWords::moment(cell->record->finished),
                                    RunWords::duration(took))
                         : tr("last run ended %1")
                               .arg(RunWords::moment(cell->record->finished)));
    }
    if (!cell->note.isEmpty())
      info += QStringLiteral(" · ⚠ ") + cell->note;
    dir = ci->folder;
    log = ci->log;
    // Where a waiting cell is put right; also a failed one with a known
    // remedy (too little data: Cases; the catalog's events: the recipe).
    if (!m.running && !m.queued &&
        (cell->state == CellState::Blocked || cell->state == CellState::Failed))
      fix = cell->fix;
    isRunning = m.running;
    canRun = ci->canRun;
  } else if (s.recipes.isEmpty()) {
    info = tr("No recipes yet. Use New recipe to add one.");
  } else if (service.rows().isEmpty()) {
    info = tr("No cases yet: the rows of this table are the study's cases.");
  } else {
    info = tr("Select a cell to see why it is waiting, what its last run "
              "said, or where its files are. The arrow keys move, Enter "
              "runs.");
  }
  switch (fix) {
  case study::Fix::Cases:
    fixText = tr("Go to Cases");
    fixHelp = tr("Opens the Cases page, where the catalog, the stations and "
                 "the waveform folder are set.");
    break;
  case study::Fix::Recipe:
    fixText = tr("Edit recipe…");
    fixHelp = tr("Opens this recipe's settings, where what it waits for is "
                 "chosen.");
    break;
  case study::Fix::RunFirst:
    fixText = tr("Select the cell it needs");
    fixHelp = tr("Selects the features cell this classification waits for, "
                 "so that it can be run or looked at.");
    break;
  case study::Fix::None:
    break;
  }
  const bool locked = !service.lockProblem().isEmpty();
  const int many = int(matrix_->selectedCells().size());
  cellInfo_->setText(
      many > 1 ? tr("%n cell(s) selected. Run them with the button, or "
                    "right-click for more (stop, open the folders).",
                    nullptr, many)
               : info);
  runOne_->setEnabled(canRun || (many > 1 && !locked));
  runOne_->setText(many > 1    ? tr("Run the %n selected cell(s)", nullptr, many)
                   : isRunning ? tr("Stop this run")
                   : isQueued  ? tr("Take out of the queue")
                               : tr("Run the selected cell"));
  // A features cell that has a calibration kept: it can be made anew.
  const bool hasKept = ci && ci->recalibrate;
  recal_->setVisible(hasKept);
  recal_->setEnabled(hasKept && canRun && !isQueued && !isRunning);
  fix_->setText(fixText);
  fix_->setToolTip(fixHelp.isEmpty() ? QString() : ui::helpText(fixHelp));
  fix_->setProperty("fix", int(fix));
  fix_->setVisible(fix != study::Fix::None &&
                   (fix != study::Fix::Cases || ctx_.nav != nullptr));
  showLog_->setEnabled(!log.isEmpty());
  showLog_->setProperty("log", log);
  openFolder_->setEnabled(!dir.isEmpty());
  openFolder_->setProperty("dir", dir);

  if (!r) {
    recipeTitle_->setText(tr("RECIPE"));
    recipeTable_->setRowCount(0);
    return;
  }
  recipeTitle_->setText(tr("RECIPE · %1 · %2 · REVISION %3")
                            .arg(toolName(r->tool).toUpper(), r->name.toUpper())
                            .arg(r->revision));
  const QList<api::RecipeLine> lines = service.recipeLines(r->id);
  recipeTable_->setRowCount(int(lines.size()));
  for (int i = 0; i < int(lines.size()); ++i) {
    // Readable name in the first column; the key and what the setting does
    // on hover.
    const api::RecipeLine &l = lines[i];
    const SettingInfo help = settingInfo(r->tool, l.key);
    const QStringList texts{help.label, l.value,
                            l.fitted ? tr("fitted per case") : tr("fixed")};
    for (int j = 0; j < 3; ++j) {
      auto *item = new QTableWidgetItem(texts[j]);
      item->setData(Qt::UserRole, l.key);
      item->setToolTip(help.tooltip(l.key));
      recipeTable_->setItem(i, j, item);
    }
  }
  recipeTable_->setColumnWidth(0, 200);
  recipeTable_->setColumnWidth(1, 430);
}

void RunsPage::newRecipe(const QString &tool) {
  if (!ctx_.study->isOpen())
    return;
  api::RunsService &service = runs();
  api::Error error;
  bool needsFeatures = false;
  std::optional<Recipe> draft =
      service.draftRecipe(tool, &needsFeatures, &error);
  if (!draft)
    return;
  if (needsFeatures &&
      confirm(tr("New recipe"),
              tr("A classification is trained on the feature table of a "
                 "features recipe, and this study has none yet.\n\nAdd a "
                 "features recipe with the default settings first? (It can "
                 "be edited afterwards.)"))) {
    const std::optional<Recipe> features =
        service.draftRecipe(study::kToolFeatures, nullptr, &error);
    if (!features || service.addRecipe(*features, &error).isEmpty()) {
      QMessageBox::warning(this, tr("Recipe"), error.message);
      return;
    }
    draft = service.draftRecipe(tool, nullptr, &error);
    if (!draft)
      return;
  }
  RecipeDialog dialog(ctx_.study->study(), *draft, this);
  dialog.settings = ctx_.settings;
  if (dialog.exec() != QDialog::Accepted)
    return;
  if (service.addRecipe(dialog.recipe(), &error).isEmpty())
    QMessageBox::warning(this, tr("Recipe"), error.message);
  else
    matrix_->select(-1, int(ctx_.study->study().recipes.size()) - 1);
}

void RunsPage::editRecipe() {
  const Study &s = ctx_.study->study();
  const int col = matrix_->selectedColumn();
  if (col < 0 || col >= s.recipes.size())
    return;
  const Recipe original = s.recipes[col];
  Recipe shown = original;
  for (;;) {
    RecipeDialog dialog(ctx_.study->study(), shown, this);
    dialog.settings = ctx_.settings;
    if (dialog.exec() != QDialog::Accepted)
      return;
    const Recipe edited = dialog.recipe();
    // A changed setting that makes finished runs stale is asked about; a no
    // goes back to the dialog with what was typed.
    api::Error error;
    int stale = 0;
    if (runs().updateRecipe(edited, false, &stale, &error))
      return;
    if (error.code == QLatin1String("recipes.makesStale")) {
      if (!confirm(tr("Edit recipe"), error.message)) {
        shown = edited;
        shown.revision = original.revision;
        continue;
      }
      if (runs().updateRecipe(edited, true, &stale, &error))
        return;
    }
    QMessageBox::warning(this, tr("Recipe"), error.message);
    return;
  }
}

void RunsPage::removeRecipe() {
  const Study &s = ctx_.study->study();
  const int col = matrix_->selectedColumn();
  if (col < 0 || col >= s.recipes.size())
    return;
  const QString id = s.recipes[col].id;
  // The recipes that take their table from this one are named.
  const QStringList dependants = runs().dependants(id);
  QString text =
      tr("Remove the recipe \"%1\"? The folders of its runs stay on disk.")
          .arg(s.recipes[col].name);
  if (!dependants.isEmpty())
    text += QStringLiteral("\n\n") +
            tr("%n recipe(s) take their feature table from it and will wait "
               "until they are given another features recipe: %1.",
               nullptr, int(dependants.size()))
                .arg(dependants.join(QStringLiteral(", ")));
  if (!confirm(tr("Remove recipe"), text))
    return;
  api::Error error;
  if (!runs().removeRecipe(id, &error))
    QMessageBox::warning(this, tr("Recipe"), error.message);
}

bool RunsPage::answer(const api::Error &error, api::RunsQueueOptions *o) {
  if (error.code == QLatin1String("runs.confirmAgain")) {
    if (!confirm(tr("Run again"), error.message))
      return false;
    o->confirmed = true;
    return true;
  }
  if (error.code == QLatin1String("runs.confirm")) {
    if (!confirm(tr("Run cells"), error.message))
      return false;
    o->confirmed = true;
    return true;
  }
  if (error.code == QLatin1String("runs.littleSpace")) {
    if (!confirm(tr("Little disk space"), error.message))
      return false;
    o->littleSpaceOk = true;
    return true;
  }
  // Locked, nothing to run, no room: the guide line says it.
  return false;
}

void RunsPage::request(const QList<api::RunsCellRef> &cells, bool fresh,
                       bool bulk) {
  if (!ctx_.study->isOpen())
    return;
  api::RunsQueueOptions o;
  o.fresh = fresh;
  o.bulk = bulk;
  for (;;) {
    api::Error error;
    runs().queue(cells, o, &error);
    if (error.code.isEmpty() || !answer(error, &o))
      break;
  }
  render();
}

void RunsPage::runAll() {
  if (!ctx_.study->isOpen())
    return;
  api::RunsQueueOptions o;
  for (;;) {
    api::Error error;
    if (runs().queueMissing(o.littleSpaceOk, &error) || !answer(error, &o))
      break;
  }
  render();
}

void RunsPage::runSelected(bool fresh) {
  if (!ctx_.study->isOpen())
    return;
  const QList<QPair<int, int>> chosen = matrix_->selectedCells();
  if (chosen.size() > 1) {
    runCells(chosen, fresh);
    return;
  }
  const int col = matrix_->selectedColumn(), row = matrix_->selectedRow();
  const std::optional<api::RunsCellInfo> ci = infoAt(row, col);
  if (!ci)
    return;
  // A queued cell: the button takes it out again, and the cell is what it
  // was before. A running one: the button stops that run, and no other.
  if (ci->live.queued || ci->live.running) {
    runs().stop({ci->ref});
    return;
  }
  request({ci->ref}, fresh, false);
}

void RunsPage::runCells(const QList<QPair<int, int>> &cells, bool fresh) {
  if (!ctx_.study->isOpen())
    return;
  QList<api::RunsCellRef> wants;
  for (const auto &cell : cells) {
    const api::RunsCellRef ref = refAt(cell.first, cell.second);
    if (!ref.recipeId.isEmpty())
      wants << ref;
  }
  request(wants, fresh, cells.size() > 1);
}

void RunsPage::runRow(int row) {
  const QList<api::RunsRow> &rows = runs().rows();
  if (!ctx_.study->isOpen() || row < 0 || row >= rows.size())
    return;
  QList<QPair<int, int>> cells;
  for (int j = 0; j < int(ctx_.study->study().recipes.size()); ++j)
    cells << qMakePair(row, j);
  runCells(cells);
}

void RunsPage::runCase(int row) {
  const QList<api::RunsRow> &rows = runs().rows();
  if (!ctx_.study->isOpen() || row < 0 || row >= rows.size())
    return;
  QList<QPair<int, int>> cells;
  for (int i = 0; i < int(rows.size()); ++i)
    if (rows[i].caseId == rows[row].caseId)
      for (int j = 0; j < int(ctx_.study->study().recipes.size()); ++j)
        cells << qMakePair(i, j);
  runCells(cells);
}

void RunsPage::runColumn(int column) {
  if (!ctx_.study->isOpen() || column < 0 ||
      column >= ctx_.study->study().recipes.size())
    return;
  QList<QPair<int, int>> cells;
  for (int i = 0; i < int(runs().rows().size()); ++i)
    cells << qMakePair(i, column);
  runCells(cells);
}

int RunsPage::runRecipe(const QString &recipeId, const QString &caseId,
                        const QString &station) {
  if (!ctx_.study->isOpen())
    return 0;
  api::RunsQueueOptions o;
  for (;;) {
    api::Error error;
    const int n = runs().queueRecipe(recipeId, caseId, station, o, &error);
    if (error.code.isEmpty())
      return n;
    if (!answer(error, &o)) {
      render();
      return 0;
    }
  }
}

void RunsPage::stopCells(const QList<QPair<int, int>> &cells) {
  if (!ctx_.study->isOpen())
    return;
  QList<api::RunsCellRef> refs;
  for (const auto &cell : cells) {
    const api::RunsCellRef ref = refAt(cell.first, cell.second);
    if (!ref.recipeId.isEmpty())
      refs << ref;
  }
  runs().stop(refs);
}

void RunsPage::stopBatch() { runs().stopAll(); }

QString RunsPage::duplicateRecipe(const QString &asName) {
  if (!ctx_.study->isOpen())
    return {};
  const Study &s = ctx_.study->study();
  const int col = matrix_->selectedColumn();
  if (col < 0 || col >= s.recipes.size())
    return {};
  const Recipe original = s.recipes[col];
  QString name = asName.trimmed();
  if (name.isEmpty()) {
    bool ok = false;
    name = QInputDialog::getText(
               this, tr("Duplicate recipe"),
               tr("A copy of \"%1\" with the same settings, to change one of "
                  "them in. Its name:")
                   .arg(original.name),
               QLineEdit::Normal, tr("%1 (copy)").arg(original.name), &ok)
               .trimmed();
    if (!ok || name.isEmpty())
      return {};
  }
  api::Error error;
  const QString id = runs().duplicateRecipe(original.id, name, &error);
  if (id.isEmpty()) {
    QMessageBox::warning(this, tr("Recipe"), error.message);
    return {};
  }
  matrix_->select(-1, int(ctx_.study->study().recipes.size()) - 1);
  return id;
}

QMenu *RunsPage::menuFor(int row, int column) {
  auto *menu = new QMenu(this);
  if (!ctx_.study->isOpen())
    return menu;
  const Study &s = ctx_.study->study();
  const QList<api::RunsRow> &rows = runs().rows();
  const auto add = [menu](const QString &text, const char *name,
                          std::function<void()> act, bool enabled = true) {
    QAction *a = menu->addAction(text);
    a->setObjectName(QLatin1String(name));
    a->setEnabled(enabled);
    QObject::connect(a, &QAction::triggered, menu, [act] { act(); });
    return a;
  };
  const bool onColumn = column >= 0 && column < s.recipes.size();
  const bool onRow = row >= 0 && row < rows.size();
  if (onRow && onColumn) {
    const Recipe &r = s.recipes[column];
    const std::optional<api::RunsCellInfo> ci = infoAt(row, column);
    const Cell *cell = ci ? &ci->cell : nullptr;
    const bool isRunning = ci && ci->live.running;
    const bool isQueued = ci && ci->live.queued;
    const bool runnable = ci && ci->runnable;
    const QList<QPair<int, int>> chosen = matrix_->selectedCells();
    const QPair<int, int> here(row, column);
    if (chosen.size() > 1 && chosen.contains(here)) {
      add(tr("Run the %n selected cell(s)", nullptr, int(chosen.size())),
          "actRunSelected", [this, chosen] { runCells(chosen); });
      add(tr("Stop the selected cells"), "actStopSelected",
          [this, chosen] { stopCells(chosen); });
      menu->addSeparator();
    }
    if (isRunning)
      add(tr("Stop this run"), "actStop",
          [this, here] { stopCells({here}); });
    else if (isQueued)
      add(tr("Take out of the queue"), "actStop",
          [this, here] { stopCells({here}); });
    else
      add(cell && cell->state == CellState::Done ? tr("Run again…")
                                                 : tr("Run"),
          "actRun", [this, here] { runCells({here}); }, runnable);
    if (r.tool == study::kToolFeatures && ci && ci->recalibrate)
      add(tr("Recalibrate"), "actRecalibrate",
          [this, here] { runCells({here}, true); }, runnable);
    menu->addSeparator();
    // A running cell's log is the one in its working folder.
    const QString shownLog = ci ? ci->log : QString();
    add(
        tr("Show log"), "actLog", [this, shownLog] { showLog(shownLog); },
        !shownLog.isEmpty());
    const QString dir = ci ? ci->folder : QString();
    add(tr("Open folder"), "actFolder",
        [dir] { QDesktopServices::openUrl(QUrl::fromLocalFile(dir)); },
        !dir.isEmpty());
    const QString path = cell ? cell->dir : QString();
    add(tr("Copy the folder's path"), "actCopyPath",
        [path] {
          QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
        },
        !path.isEmpty());
    menu->addSeparator();
    const QString caseId = rows[row].caseId, station = rows[row].station;
    add(tr("Go to Cases"), "actCases",
        [this, caseId, station] {
          if (ctx_.nav)
            ctx_.nav->show(QStringLiteral("cases"),
                           {{QStringLiteral("case"), caseId},
                            {QStringLiteral("station"), station}});
        },
        ctx_.nav != nullptr);
  } else if (onRow) {
    const Case *c = s.findCase(rows[row].caseId);
    add(tr("Run this row"), "actRunRow", [this, row] { runRow(row); },
        !s.recipes.isEmpty());
    add(
        tr("Run this case (%1)").arg(c ? c->name : rows[row].caseId),
        "actRunCase", [this, row] { runCase(row); }, !s.recipes.isEmpty());
    menu->addSeparator();
    const QString caseId = rows[row].caseId, station = rows[row].station;
    add(tr("Go to Cases"), "actCases",
        [this, caseId, station] {
          if (ctx_.nav)
            ctx_.nav->show(QStringLiteral("cases"),
                           {{QStringLiteral("case"), caseId},
                            {QStringLiteral("station"), station}});
        },
        ctx_.nav != nullptr);
  } else if (onColumn) {
    add(
        tr("Run this recipe on every row"), "actRunRecipe",
        [this, column] { runColumn(column); }, !rows.isEmpty());
    menu->addSeparator();
    add(tr("Edit recipe…"), "actEdit", [this, column] {
      matrix_->select(matrix_->selectedRow(), column);
      editRecipe();
    });
    add(tr("Duplicate recipe…"), "actDuplicate", [this, column] {
      matrix_->select(matrix_->selectedRow(), column);
      duplicateRecipe();
    });
    add(tr("Remove recipe…"), "actRemove", [this, column] {
      matrix_->select(matrix_->selectedRow(), column);
      removeRecipe();
    });
  }
  return menu;
}

void RunsPage::showMenu(int row, int column, const QPoint &globalPos) {
  QMenu *menu = menuFor(row, column);
  menu->setAttribute(Qt::WA_DeleteOnClose);
  if (menu->isEmpty())
    delete menu;
  else
    menu->popup(globalPos);
}

void RunsPage::fixSelected() {
  const int col = matrix_->selectedColumn(), row = matrix_->selectedRow();
  const std::optional<api::RunsCellInfo> ci = infoAt(row, col);
  if (!ci || !ctx_.study->isOpen())
    return;
  const Study &s = ctx_.study->study();
  switch (ci->cell.fix) {
  case study::Fix::Cases:
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("cases"),
                     {{QStringLiteral("case"), ci->ref.caseId},
                      {QStringLiteral("station"), ci->ref.station}});
    break;
  case study::Fix::Recipe:
    editRecipe();
    break;
  case study::Fix::RunFirst:
    for (int j = 0; j < int(s.recipes.size()); ++j)
      if (s.recipes[j].id == ci->upstream)
        matrix_->select(row, j);
    break;
  case study::Fix::None:
    break;
  }
}

void RunsPage::openSelectedFolder() {
  const QString dir = openFolder_->property("dir").toString();
  if (!dir.isEmpty())
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void RunsPage::showLog(const QString &path) {
  if (path.isEmpty())
    return;
  // One window per log: asked for again, it comes to the front.
  for (RunLogDialog *open : findChildren<RunLogDialog *>())
    if (open->path() == path) {
      open->refresh();
      open->raise();
      open->activateWindow();
      return;
    }
  auto *dialog = new RunLogDialog(path, this);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->show();
}

QStringList RunsPage::queued() const { return runs().queued(); }

bool RunsPage::batchRunning() const { return runs().batchRunning(); }

int RunsPage::atOnce() const { return runs().atOnce(); }

} // namespace skg
