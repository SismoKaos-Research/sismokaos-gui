#include "modules/density/legend.h"

#include <QFontMetricsF>
#include <QList>
#include <QPainter>

#include <cmath>

#include "core/theme.h"
#include "density/layer.h"

namespace skg {

DensityLegend::DensityLegend(Theme *theme, QWidget *parent)
    : QWidget(parent), theme_(theme) {
  setObjectName(QStringLiteral("densityLegend"));
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  if (theme_)
    connect(theme_, &Theme::changed, this, qOverload<>(&QWidget::update));
}

void DensityLegend::setScale(double top, const QString &caption) {
  top_ = top;
  caption_ = caption;
  update();
}

QList<double> DensityLegend::ticks(double top) {
  if (!(top > 0))
    return {};
  return {0, top / 4, top / 2, top * 3 / 4, top};
}

namespace {
QString number(double v, double top) {
  const int decimals = top >= 20 ? 0 : top >= 2 ? 1 : 2;
  return QString::number(v, 'f', decimals);
}
} // namespace

void DensityLegend::paint(QPainter &p, const QRectF &r, double top,
                          const QString &caption, const QColor &text,
                          const QFont &font) {
  if (!(top > 0))
    return;
  p.save();
  p.setFont(font);
  const QFontMetricsF fm(font);
  const double barH = std::max(8.0, r.height() * 0.32);
  const double pad = fm.horizontalAdvance(number(top, top)) / 2 + 2;
  const QRectF bar(r.left() + pad, r.top(), r.width() - 2 * pad, barH);
  const double w = bar.width() / density::kBands;
  for (int b = 0; b < density::kBands; ++b) {
    const QRectF cell(bar.left() + b * w, bar.top(), w + 0.5, bar.height());
    const QColor c = density::bandColor(b);
    if (c.alpha() > 0)
      p.fillRect(cell, c);
  }
  p.setPen(QPen(text, 1));
  p.setBrush(Qt::NoBrush);
  p.drawRect(bar);
  // The transparent band: where the layer draws nothing.
  p.drawLine(QPointF(bar.left() + w, bar.top()),
             QPointF(bar.left() + w, bar.bottom()));
  const double y = bar.bottom() + 2;
  for (double v : ticks(top)) {
    const double x = bar.left() + bar.width() * v / top;
    p.drawLine(QPointF(x, bar.bottom()), QPointF(x, y + 1));
    const QString s = number(v, top);
    const double tw = fm.horizontalAdvance(s);
    p.drawText(QPointF(x - tw / 2, y + fm.ascent() + 1), s);
  }
  if (!caption.isEmpty()) {
    const double cy = y + fm.height() + fm.ascent() + 2;
    if (cy <= r.bottom() + 2)
      p.drawText(QPointF(bar.left(), cy),
                 fm.elidedText(caption, Qt::ElideRight, bar.width()));
  }
  p.restore();
}

void DensityLegend::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, false);
  const QColor text = theme_ ? theme_->color(QStringLiteral("text"))
                             : palette().color(QPalette::WindowText);
  QFont f = font();
  f.setPointSizeF(std::max(7.0, f.pointSizeF() * 0.9));
  paint(p, QRectF(rect()).adjusted(0, 2, 0, -1), top_, caption_, text, f);
}

} // namespace skg
