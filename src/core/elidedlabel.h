// A label on one line that gives way: at its full width when there is room,
// shortened with "…" when there is not (its tool tip then says the text
// whole). An ordinary QLabel is never narrower than its text, so a long
// title, or a font wider than the one a page was laid out with (another
// platform's), makes the whole page wider than a small screen. For titles
// and hints in a row with other things (StepStrip, Card); text that should
// be read whole wraps instead (QLabel::setWordWrap).
//
// text() stays the whole text. Plain text only.
#pragma once

#include <QLabel>

namespace skg {

class ElidedLabel : public QLabel {
public:
  using QLabel::QLabel;
  // Room for a few letters and the "…".
  QSize minimumSizeHint() const override;

protected:
  void paintEvent(QPaintEvent *e) override;
  void resizeEvent(QResizeEvent *e) override;

private:
  QString ownTip_; // the tool tip this label set itself
};

} // namespace skg
