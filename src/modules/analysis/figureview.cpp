#include "modules/analysis/figureview.h"

#include <QPaintEvent>
#include <QPainter>

#include <algorithm>

namespace skg {

FigureView::FigureView(QWidget *parent) : QWidget(parent) {
  setMinimumHeight(160);
  setAutoFillBackground(true);
  QPalette pal = palette();
  pal.setColor(QPalette::Window, Qt::white);
  setPalette(pal);
}

void FigureView::setFile(const QString &path) {
  setImage(path.isEmpty() ? QImage() : QImage(path));
}

void FigureView::setImage(const QImage &image) {
  image_ = image;
  update();
}

void FigureView::clearFigure() {
  image_ = QImage();
  update();
}

void FigureView::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.fillRect(rect(), Qt::white);
  if (image_.isNull()) {
    p.setPen(Qt::gray);
    p.drawText(rect(), Qt::AlignCenter, tr("No figure yet."));
    return;
  }
  // Fit the figure's aspect into the widget.
  const QSize natural = image_.size();
  const double s = std::min(double(width()) / natural.width(),
                            double(height()) / natural.height());
  const QSizeF size(natural.width() * s, natural.height() * s);
  const QRectF target(
      QPointF((width() - size.width()) / 2, (height() - size.height()) / 2),
      size);
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  p.drawImage(target, image_);
}

} // namespace skg
