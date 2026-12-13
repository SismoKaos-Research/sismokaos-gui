// The colour scale of a density layer: the bands of density::bandColor from
// 0 to the top of the scale (the lowest band, which the layer leaves
// transparent, as an empty box), with a few values under it and a caption.
// Drawn on screen under the map and on the saved PNGs.
#pragma once

#include <QColor>
#include <QFont>
#include <QRectF>
#include <QString>
#include <QWidget>

class QPainter;

namespace skg {

class Theme;

class DensityLegend : public QWidget {
  Q_OBJECT
public:
  explicit DensityLegend(Theme *theme, QWidget *parent = nullptr);
  // `top` <= 0: no scale (nothing to show).
  void setScale(double top, const QString &caption);
  double top() const { return top_; }
  QString caption() const { return caption_; }

  QSize sizeHint() const override { return {360, 54}; }
  QSize minimumSizeHint() const override { return {200, 54}; }

  // Draws the scale into `r` (the bar on top, the values and the caption
  // under it) in `text` colour.
  static void paint(QPainter &p, const QRectF &r, double top,
                    const QString &caption, const QColor &text,
                    const QFont &font);
  // The values written under the bar for a scale top.
  static QList<double> ticks(double top);

protected:
  void paintEvent(QPaintEvent *) override;

private:
  Theme *theme_;
  double top_ = 0;
  QString caption_;
};

} // namespace skg
