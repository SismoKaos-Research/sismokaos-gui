// home.*: the overview Home shows: what the open study has and what is done,
// missing or stale, and the next step: the first thing missing (a study,
// cases, the waveforms of a case's stations, runs; else the comparison).
//
//   home.changed  {}   something the summary counts may have changed:
//                      home.summary has news
//
// The summary is counted when asked for after such a change, not before
// (the window asks only while Home is on screen): from the study as the
// store holds it, the waveform index as it was last saved (nothing is
// scanned; CasesService::hasWaveformsIn) and the cells as the Runs service
// reads them (RunsService::cellInfo).
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "api/service.h"

namespace skg::api {

// What Home says of a study, counted once.
struct HomeSummary {
  bool open = false;
  QString name, dir;
  // The file name of the study's own earthquake catalog; empty when the
  // study has none (the built-in list is used).
  QString catalog;
  int cases = 0, earthquakes = 0, references = 0;
  // Ticked stations over all cases ("rows", as on the Runs page), and how
  // many of them have waveforms in their case's span.
  int stationRows = 0, rowsWithData = 0;
  // The first case with a ticked station that has no waveforms in the span
  // (its id and name), and those stations.
  QString caseMissingData, caseMissingDataName;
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

// The first thing missing.
enum class HomeNext { OpenStudy, AddCases, GetData, Run, Compare };

class HomeService : public Service {
  Q_OBJECT
public:
  explicit HomeService(Backend &backend);
  void install(Dispatcher &d) override;

  // The summary, counted again when something may have changed since.
  const HomeSummary &summary();
  static HomeNext nextStep(const HomeSummary &s);
  static QString nextName(HomeNext n); // "openStudy", "addCases", …
  // What the next step is, in a sentence for people.
  static QString nextText(const HomeSummary &s);
  // For the next step GetData: what the Data page needs to get the missing
  // waveforms of that case (the navigation arguments of the "tdvms" page,
  // see DEVELOPING); empty otherwise.
  QJsonObject dataRequest(const HomeSummary &s) const;
  // A new user's first steps are shown, with no study open, until
  // dismissed for good.
  bool firstStepsDismissed() const;
  void dismissFirstSteps();
  // HomeSummary as home.summary answers it.
  QJsonObject toJson(const HomeSummary &s) const;

signals:
  void changed(); // home.changed

private:
  void markChanged();
  HomeSummary count() const;
  HomeSummary summary_;
  bool dirty_ = true;
  QTimer announce_; // one home.changed for a burst of changes
};

} // namespace skg::api
