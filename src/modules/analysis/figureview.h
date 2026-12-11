// A widget that shows a figure the backend drew into a file (PNG), fitted
// to the widget with the figure's aspect kept.
#pragma once

#include <QImage>
#include <QSize>
#include <QWidget>

namespace skg {

class FigureView : public QWidget {
  Q_OBJECT
public:
  explicit FigureView(QWidget *parent = nullptr);
  // Shows the picture in `path` (read at once, so the file may be written
  // again afterwards); a file that cannot be read clears the view.
  void setFile(const QString &path);
  void setImage(const QImage &image);
  void clearFigure();
  bool hasFigure() const { return !image_.isNull(); }
  QSize naturalSize() const { return image_.size(); }

protected:
  void paintEvent(QPaintEvent *e) override;

private:
  QImage image_;
};

} // namespace skg
