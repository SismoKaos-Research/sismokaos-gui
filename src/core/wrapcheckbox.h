// A check box whose text goes on to further lines when the box is narrower
// than the text. QCheckBox draws its text on one line and is never narrower
// than it, so one long option made its whole page wider than a small screen
// (more so with a wider font: another platform's, a translation). Used as a
// QCheckBox in every other way; a click anywhere on it toggles it.
#pragma once

#include <QCheckBox>

namespace skg {

class WrapCheckBox : public QCheckBox {
public:
  explicit WrapCheckBox(QWidget *parent = nullptr);
  explicit WrapCheckBox(const QString &text, QWidget *parent = nullptr);

  // The text on one line; the least is the box and a few words.
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override;

protected:
  void paintEvent(QPaintEvent *e) override;
  bool hitButton(const QPoint &pos) const override;

private:
  // The indicator's size and the gap to the text, as the style has them.
  QSize indicator() const;
  int gap() const;
};

} // namespace skg
