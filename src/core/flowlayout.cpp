#include "core/flowlayout.h"

#include <QWidget>

#include <algorithm>

namespace skg {

FlowLayout::FlowLayout(QWidget *parent, int hSpacing, int vSpacing)
    : QLayout(parent), hSpacing_(hSpacing), vSpacing_(vSpacing) {
  setContentsMargins(0, 0, 0, 0);
}

FlowLayout::~FlowLayout() {
  while (QLayoutItem *item = takeAt(0))
    delete item;
}

void FlowLayout::addItem(QLayoutItem *item) { items_ << item; }

int FlowLayout::count() const { return int(items_.size()); }

QLayoutItem *FlowLayout::itemAt(int index) const {
  return index >= 0 && index < items_.size() ? items_[index] : nullptr;
}

QLayoutItem *FlowLayout::takeAt(int index) {
  return index >= 0 && index < items_.size() ? items_.takeAt(index) : nullptr;
}

Qt::Orientations FlowLayout::expandingDirections() const { return {}; }

bool FlowLayout::hasHeightForWidth() const { return true; }

int FlowLayout::heightForWidth(int width) const {
  return place(QRect(0, 0, width, 0), false);
}

QSize FlowLayout::minimumSize() const {
  // The widest item, on a line of its own.
  QSize size;
  for (const QLayoutItem *item : items_)
    if (!item->isEmpty())
      size = size.expandedTo(item->minimumSize());
  const QMargins m = contentsMargins();
  return size + QSize(m.left() + m.right(), m.top() + m.bottom());
}

QSize FlowLayout::sizeHint() const {
  // Everything on one line.
  int width = 0, height = 0, shown = 0;
  for (const QLayoutItem *item : items_) {
    if (item->isEmpty())
      continue;
    const QSize s = item->sizeHint();
    width += s.width() + (shown++ > 0 ? hSpacing_ : 0);
    height = std::max(height, s.height());
  }
  const QMargins m = contentsMargins();
  return QSize(width + m.left() + m.right(), height + m.top() + m.bottom());
}

void FlowLayout::setGeometry(const QRect &rect) {
  QLayout::setGeometry(rect);
  place(rect, true);
}

int FlowLayout::place(const QRect &rect, bool apply) const {
  const QMargins m = contentsMargins();
  const QRect area = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
  // The items line by line, then each line placed at its own height.
  struct Line {
    QList<QLayoutItem *> items;
    int height = 0;
  };
  QList<Line> lines(1);
  int x = 0;
  for (QLayoutItem *item : items_) {
    if (item->isEmpty())
      continue;
    const QSize s = item->sizeHint();
    Line &line = lines.last();
    if (!line.items.isEmpty() && x + hSpacing_ + s.width() > area.width()) {
      lines.append(Line{});
      x = 0;
    }
    Line &current = lines.last();
    x += (current.items.isEmpty() ? 0 : hSpacing_) + s.width();
    current.items << item;
    current.height = std::max(current.height, s.height());
  }
  int y = area.y();
  for (const Line &line : std::as_const(lines)) {
    if (line.items.isEmpty())
      continue;
    int lx = area.x();
    for (QLayoutItem *item : line.items) {
      const QSize s = item->sizeHint();
      const int w = std::min(s.width(), area.width());
      if (apply)
        item->setGeometry(
            QRect(lx, y + (line.height - s.height()) / 2, w, s.height()));
      lx += w + hSpacing_;
    }
    y += line.height + vSpacing_;
  }
  return y - vSpacing_ - area.y() + m.top() + m.bottom();
}

} // namespace skg
