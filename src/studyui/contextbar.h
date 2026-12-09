// The context bar over a module's steps: which case of the study the steps
// work on (a choice), its time and span, its station (a choice), and a
// status the page may set. Choosing here changes the study's active case
// (study/activecase.h), and every other page follows; a change made
// elsewhere shows here.
//
//   auto *bar = new ContextBar(ctx.study, ctx.active, parent);
//   bar->setStatus(tr("1 cell stale"), Pill::Kind::Stale);
//   bar->addWidget(someButton);   // at the right end
//
// It hides itself while no study is open (the pages then work on their own
// inputs) and when there is no ActiveCase. Group pages make one for the
// catalog, waveform and machine-learning groups (app/grouppage.h); a page
// reaches it with GroupPage::contextBar(). Style: theme.qss
// QFrame#contextBar, QLabel#contextCaption, #contextValue,
// #contextStatus[kind=…]; the choices are QComboBox#contextCase and
// #contextStation.
#pragma once

#include <QFrame>
#include <QString>

#include "core/pill.h"

class QComboBox;
class QHBoxLayout;
class QLabel;

namespace skg {

namespace study {
class StudyStore;
class ActiveCase;
} // namespace study

class ContextBar : public QFrame {
  Q_OBJECT
public:
  ContextBar(study::StudyStore *store, study::ActiveCase *active,
             QWidget *parent = nullptr);

  // What the page has to say about the active case (empty: nothing shown).
  void setStatus(const QString &text, Pill::Kind kind = Pill::Kind::Missing);
  // The station choice (off for a page that works on the whole case).
  void setStationVisible(bool on);
  // Another widget at the right end.
  void addWidget(QWidget *w);

  // The context bar over the page that `w` is on, or null (no bar there, or
  // `w` not on a page yet: a step's widget is put on its page after it is
  // made, so ask from showEvent() or later, not from the constructor).
  static ContextBar *forWidget(const QWidget *w);

protected:
  void changeEvent(QEvent *e) override;

private:
  void retranslate();
  void refill();

  study::StudyStore *store_;
  study::ActiveCase *active_;
  bool stationWanted_ = true;
  QHBoxLayout *row_;
  QLabel *caseCaption_, *timeCaption_, *stationCaption_, *statusCaption_;
  QComboBox *case_, *station_;
  QLabel *time_, *noStation_, *status_;
  QWidget *stationBox_, *statusBox_;
};

} // namespace skg
