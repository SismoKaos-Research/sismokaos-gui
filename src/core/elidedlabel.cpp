#include "core/elidedlabel.h"

#include <QPainter>
#include <QResizeEvent>
#include <QStyle>

#include <algorithm>

namespace skg {

QSize ElidedLabel::minimumSizeHint() const {
  const QSize full = QLabel::minimumSizeHint();
  const QMargins m = contentsMargins();
  const int few = fontMetrics().horizontalAdvance(QStringLiteral("MMMMMM")) +
                  m.left() + m.right();
  return {std::min(full.width(), few), full.height()};
}

void ElidedLabel::paintEvent(QPaintEvent *) {
  const QRect r = contentsRect();
  const QString shown =
      fontMetrics().elidedText(text(), Qt::ElideRight, r.width());
  QPainter p(this);
  style()->drawItemText(&p, r, int(alignment()) | Qt::TextSingleLine,
                        palette(), isEnabled(), shown, foregroundRole());
}

void ElidedLabel::resizeEvent(QResizeEvent *e) {
  QLabel::resizeEvent(e);
  // A tool tip the caller set (a help text) stays; the label's own says the
  // whole text while it is shortened.
  if (!toolTip().isEmpty() && toolTip() != ownTip_)
    return;
  ownTip_ = fontMetrics().horizontalAdvance(text()) > contentsRect().width()
                ? text()
                : QString();
  setToolTip(ownTip_);
}

} // namespace skg
