// The strip at the top of a step: "CURRENT STEP" (or a caption of the
// step's own), what the step is about, an optional hint, and the step's
// actions on the right, typically "← Back to cases" and "Next: … →".
//
//   auto *strip = new StepStrip(parent);
//   strip->setTitle(tr("Missing waveforms: Elbistan M7.5"));
//   strip->setHint(tr("Settings are part of the recipe …"));
//   QPushButton *next = strip->addButton(tr("Next: preprocessing →"),
//                                        ui::Look::Dark);
//   connect(next, &QPushButton::clicked, …);
//   strip->addWidget(new Pill(Pill::Kind::Running, tr("GAZ at 40%")));
//
// The caption defaults to tr("Current step") in capitals and follows the
// language by itself; the title, the hint and the buttons' texts are the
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

class StepStrip : public QFrame {
  Q_OBJECT
public:
  explicit StepStrip(QWidget *parent = nullptr);

  void setTitle(const QString &title);
  void setHint(const QString &hint);
  // Replaces "Current step" (empty: back to it), e.g. "Current step ·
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
  QHBoxLayout *actions_;
  QString ownCaption_;
};

} // namespace skg
