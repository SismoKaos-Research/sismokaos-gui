// Home: where the open study stands and what to do next. The first step of
// the "home" group (the Runs page is its second).
//
// From the top: a line with the next step and a button to it (the first
// thing missing: a study, cases, the waveforms of a case's stations, runs;
// else the comparison), a band with the study's name, three tiles (cases,
// station rows with waveforms, cells done), and a card per module listing
// its steps, with the state of those whose state can be told. With no study
// open, the band offers New study and Open study, and the first steps of a
// new user are shown until dismissed.
//
// Everything comes from the study as the store holds it, the waveform index
// as it was last saved (nothing is scanned) and the run folders' records,
// read the way the Runs page reads them; and only while Home is on screen
// (a change made elsewhere is caught up with when Home is shown again).
#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "core/module.h"

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace skg {

namespace study {
class Study;
}

class Card;
class StatTile;

namespace home {

// What Home says of a study, counted once.
struct Summary {
  bool open = false;
  QString name;
  // The file name of the study's own earthquake catalog; empty when the
  // study has none (the built-in list is used).
  QString catalog;
  int cases = 0, earthquakes = 0, references = 0;
  // Ticked stations over all cases ("rows", as on the Runs page), and how
  // many of them have waveforms in their case's span (or a folder of their
  // own).
  int stationRows = 0, rowsWithData = 0;
  // The first case with a ticked station that has no waveforms in the span,
  // and those stations.
  QString caseMissingData;
  QStringList stationsMissingData;
  int recipes = 0;
  // The Runs page's cells: a per-case recipe counts once per case, a
  // per-station one once per ticked station; cells that do not apply are
  // left out.
  int cellsTotal = 0, cellsDone = 0, cellsMissing = 0, cellsStale = 0,
      cellsFailed = 0, cellsBlocked = 0;
  struct Tool {
    int total = 0, done = 0, missing = 0, stale = 0, failed = 0, blocked = 0;
  };
  QHash<QString, Tool> tools; // by tool id (study/runs.h)
};

// `s` null: no study is open.
Summary summarize(const study::Study *s);

// The first thing missing (see the top of this file).
enum class Next { OpenStudy, AddCases, GetData, Run, Compare };
Next nextStep(const Summary &summary);

} // namespace home

class HomeModule : public Module {
  Q_OBJECT
public:
  // `manualUrl`: where the first steps send a new user to read on.
  explicit HomeModule(QString manualUrl = {}, QObject *parent = nullptr);
  QString id() const override { return QStringLiteral("home"); }
  QString group() const override { return groups::kHome; }
  QString title() const override { return tr("Overview"); }
  QString description() const override {
    return tr("Where the open study stands, and what to do next");
  }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;

private:
  QString manualUrl_;
};

class HomePage : public QWidget {
  Q_OBJECT
public:
  HomePage(AppContext ctx, const QString &manualUrl,
           QWidget *parent = nullptr);

  // Counts again now (tests; Home itself does it when shown).
  void refresh();
  const home::Summary &summary() const { return summary_; }
  // What the next-step line says and where its button goes.
  QString nextText() const;
  home::Next next() const { return home::nextStep(summary_); }

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void retranslate();
  void render();
  void markDirty();
  void goNext();
  void fillCard(int index);

  AppContext ctx_;
  QString manualUrl_;
  home::Summary summary_;
  bool dirty_ = true;

  QWidget *banner_;
  QLabel *bannerIcon_;
  QLabel *bannerText_;
  QPushButton *bannerButton_;
  QWidget *hero_;
  QLabel *heroCaption_, *heroTitle_, *heroText_;
  QPushButton *heroFirst_, *heroSecond_;
  QWidget *firstRun_;
  QLabel *firstRunText_;
  QPushButton *firstRunClose_;
  QWidget *tiles_;
  StatTile *casesTile_, *rowsTile_, *cellsTile_;
  struct ModuleCard {
    QString group;
    Card *card = nullptr;
    QLabel *text = nullptr;
    QVBoxLayout *steps = nullptr;
    QPushButton *go = nullptr;
  };
  QList<ModuleCard> cards_;
};

} // namespace skg
