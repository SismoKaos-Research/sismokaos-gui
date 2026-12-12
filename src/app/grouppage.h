// A page of the window: its steps as tabs on a grey strip ("1 · Cases",
// "2 · Data", …), an optional context bar with the active case
// (studyui/contextbar.h), and the current step's widget below. A page with
// one step shows no tabs. The main window makes one per group (core/
// module.h: groups::k…) and one per module that has a page of its own, and
// puts the page's title, its "Next: … →" button and the bars over it.
//
// It also knows what the window says of the four groups: their names in
// the sidebar, their titles over the page, their icons, and which of them
// are numbered and have a context bar.
#pragma once

#include <QList>
#include <QString>
#include <QWidget>

#include "core/module.h"

class QStackedWidget;
class QTabBar;

namespace skg {

class ContextBar;

class GroupPage : public QWidget {
  Q_OBJECT
public:
  // `id`: the group's id, or the id of the module whose own page this is.
  // `numbered`: tabs read "1 · Cases". `contextBar`: an active-case bar over
  // the steps (it hides itself while no study is open).
  GroupPage(const QString &id, const AppContext &ctx, bool numbered,
            bool contextBar, QWidget *parent = nullptr);

  QString id() const { return id_; }
  // Takes the step's widget (it gets the page's margins).
  void addStep(const Step &step);
  int count() const { return int(steps_.size()); }
  const Step &step(int index) const { return steps_[index]; }
  int indexOf(const QString &stepId) const;
  int current() const;
  void setCurrent(int index);
  // The tab texts again (after a language change).
  void retranslate();
  // The tab text of a step: "2 · Data", or the title alone.
  QString tabText(int index) const;
  // Null on a page without one.
  ContextBar *contextBar() const { return contextBar_; }

  // What the window says of a group (empty for an id that is not one).
  static bool isGroup(const QString &id);
  // 1, 2, 3 for the module groups, 0 otherwise.
  static int number(const QString &group);
  static QString navTitle(const QString &group);   // "2. Waveforms"
  static QString pageTitle(const QString &group);  // the same, over the page
  static QString description(const QString &group);
  static QString iconId(const QString &group);
  static bool hasContextBar(const QString &group);

signals:
  void currentChanged(int index);

protected:
  void changeEvent(QEvent *e) override;

private:
  QString id_;
  bool numbered_;
  QList<Step> steps_;
  QWidget *tabStrip_;
  QTabBar *tabs_;
  ContextBar *contextBar_ = nullptr;
  QStackedWidget *stack_;
};

} // namespace skg
