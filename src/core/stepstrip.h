// The strip at the top of a step, one line high: what the step is about, an
// optional hint beside it, and the step's actions on the right, typically
// "← Back to cases" and "Next: … →". A caption of the step's own, when it
// sets one, goes over the title.
//
//   auto *strip = new StepStrip(parent);
//   strip->setTitle(tr("Missing waveforms: Elbistan M7.5"));
//   strip->setHint(tr("Settings are part of the recipe …"));
//   QPushButton *next = strip->addButton(tr("Next: preprocessing →"),
//                                        ui::Look::Dark);
//   connect(next, &QPushButton::clicked, …);
//   strip->addWidget(new Pill(Pill::Kind::Running, tr("GAZ at 40%")));
//
// There is no caption unless the step sets one (the tab over the page says
// which step is current); the title, the hint and the buttons' texts are the
// caller's to set again on a language change. Style: theme.qss
// QFrame#stepStrip, QLabel#stepCaption, #stepTitle, #stepHint.
#pragma once

#include <QFrame>
#include <QString>

#include "core/ui.h"

class QHBoxLayout;
class QLabel;
class QPushButton;

namespace skg {

class FlowLayout;

class StepStrip : public QFrame {
  Q_OBJECT
public:
  explicit StepStrip(QWidget *parent = nullptr);

  void setTitle(const QString &title);
  void setHint(const QString &hint);
  // A line over the title (empty: none), e.g. "Current step ·
  // recipe "Features" revision 2". Put in capitals here.
  void setCaption(const QString &caption);
  // A button at the right end, after those added before.
  QPushButton *addButton(const QString &text, ui::Look look = ui::Look::Plain);
  // Any other widget there (a Pill, a label).
  void addWidget(QWidget *w);

  QLabel *titleLabel() const { return title_; }

protected:
  void changeEvent(QEvent *e) override;

private:
  void retranslate();

  QLabel *caption_;
  QLabel *title_;
  QLabel *hint_;
  FlowLayout *actions_;
  QString ownCaption_;
};

} // namespace skg
