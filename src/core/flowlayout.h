// A row of widgets that wraps: the items stand side by side, in order, and
// go on to the next line when the line is full. For a row of chips, or of
// groups of controls, that must not make a page wider than a small screen
// (1280 × 800): its minimum width is that of its widest item.
//
//   auto *row = new FlowLayout;
//   row->addWidget(group1);  // a QWidget with its own QHBoxLayout, say
//   row->addWidget(group2);  // goes under group1 when there is no room
//
// Items are laid out at their size hint, centred in the height of their
// line; hidden widgets take no room.
#pragma once

#include <QLayout>
#include <QList>

namespace skg {

class FlowLayout : public QLayout {
public:
  explicit FlowLayout(QWidget *parent = nullptr, int hSpacing = 8,
                      int vSpacing = 8);
  ~FlowLayout() override;

  void addItem(QLayoutItem *item) override;
  int count() const override;
  QLayoutItem *itemAt(int index) const override;
  QLayoutItem *takeAt(int index) override;
  Qt::Orientations expandingDirections() const override;
  bool hasHeightForWidth() const override;
  int heightForWidth(int width) const override;
  QSize minimumSize() const override;
  QSize sizeHint() const override;
  void setGeometry(const QRect &rect) override;

private:
  // Places the items in `rect` (or only measures, with `apply` false) and
  // returns the height they take.
  int place(const QRect &rect, bool apply) const;

  QList<QLayoutItem *> items_;
  int hSpacing_, vSpacing_;
};

} // namespace skg
