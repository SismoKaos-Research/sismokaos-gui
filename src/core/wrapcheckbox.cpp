#include "core/wrapcheckbox.h"

#include <QPainter>
#include <QStyle>
#include <QStyleOptionButton>

#include <algorithm>

namespace skg {

namespace {
constexpr int kTextFlags = Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap |
                           Qt::TextShowMnemonic;
}

WrapCheckBox::WrapCheckBox(QWidget *parent) : QCheckBox(parent) {
  QSizePolicy p(QSizePolicy::Preferred, QSizePolicy::Preferred);
  p.setHeightForWidth(true);
  setSizePolicy(p);
}

WrapCheckBox::WrapCheckBox(const QString &text, QWidget *parent)
    : WrapCheckBox(parent) {
  setText(text);
}

QSize WrapCheckBox::indicator() const {
  QStyleOptionButton opt;
  initStyleOption(&opt);
  return {style()->pixelMetric(QStyle::PM_IndicatorWidth, &opt, this),
          style()->pixelMetric(QStyle::PM_IndicatorHeight, &opt, this)};
}

int WrapCheckBox::gap() const {
  QStyleOptionButton opt;
  initStyleOption(&opt);
  return style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing, &opt, this);
}

QSize WrapCheckBox::sizeHint() const {
  const QSize box = indicator();
  const QSize text =
      fontMetrics().size(Qt::TextShowMnemonic | Qt::TextSingleLine, this->text());
  return {box.width() + gap() + text.width() + 2,
          std::max(box.height(), text.height())};
}

QSize WrapCheckBox::minimumSizeHint() const {
  const QSize one = sizeHint();
  const int few = indicator().width() + gap() +
                  fontMetrics().horizontalAdvance(QStringLiteral("MMMMMMMMMMMM"));
  const int width = std::min(one.width(), few);
  return {width, heightForWidth(width)};
}

int WrapCheckBox::heightForWidth(int width) const {
  const QSize box = indicator();
  const int room = std::max(1, width - box.width() - gap());
  const int text = fontMetrics()
                       .boundingRect(QRect(0, 0, room, 100000), kTextFlags,
                                     this->text())
                       .height();
  return std::max(box.height(), text);
}

bool WrapCheckBox::hitButton(const QPoint &pos) const {
  return rect().contains(pos);
}

void WrapCheckBox::paintEvent(QPaintEvent *) {
  QPainter p(this);
  QStyleOptionButton opt;
  initStyleOption(&opt);
  const QSize box = indicator();
  // The box beside the first line.
  const int line = fontMetrics().height();
  QStyleOptionButton mark = opt;
  mark.rect = QRect(0, std::max(0, (line - box.height()) / 2), box.width(),
                    box.height());
  style()->drawPrimitive(QStyle::PE_IndicatorCheckBox, &mark, &p, this);
  const QRect text(box.width() + gap(), 0,
                   std::max(1, width() - box.width() - gap()), height());
  style()->drawItemText(&p, text, kTextFlags, opt.palette, isEnabled(),
                        this->text(), QPalette::WindowText);
  if (hasFocus() && (opt.state & QStyle::State_KeyboardFocusChange)) {
    QStyleOptionFocusRect focus;
    focus.initFrom(this);
    focus.rect = text;
    style()->drawPrimitive(QStyle::PE_FrameFocusRect, &focus, &p, this);
  }
}

} // namespace skg
