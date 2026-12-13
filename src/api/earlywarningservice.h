// earlyWarning.*: the bundled ayzek (third_party/ayzek, GPL-3.0-or-later),
// which is shipped beside the application and not ported: whether it is
// there and where its models are, the form of a run (remembered in the
// settings), starting and stopping it as a job, and the events it reports.
//
//   earlyWarning.changed  { state }   a run started or ended, or the events
//                                     were cleared for a new one
//   earlyWarning.events   { from, events }  tagged lines of the running
//                                     ayzek (ALARM, PLOC, …), from the
//                                     from-th on (gathered, ten a second)
//
// Its log is the job's (job.output). One run at a time.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <optional>

#include "api/service.h"
#include "ayzek/launcher.h"

namespace skg {
class Job;
} // namespace skg

namespace skg::api {

// Where ayzek is and what it brings.
struct EarlyWarningInstall {
  bool found = false;
  QString source;        // SettingsToolSource: "none", "explicit", "bundled", …
  QString sourceText;    // the same, for people
  QString program;       // what runs; empty when not found
  QString executable;    // the chosen executable; empty: the shipped copy
  QString modelsDir;     // the models beside it; empty when there are none
  bool canReset = false; // a chosen executable can be forgotten
  QJsonObject toJson() const;
};

// The settings of a run as the Early warning page has them; remembered in
// the settings ("earlywarning/…") when a run starts.
struct EarlyWarningForm {
  ayzek::Mode mode = ayzek::Mode::Replay;
  QStringList files;
  double speed = 1; // 0: as fast as possible
  QString from;     // UTC "yyyy-MM-ddTHH:mm:ss", or ""
  QString catalog, server, streams, archive;
  int durationS = 0; // 0: until stopped
  QString models;    // empty: the models of the installation
  QString stations;
  ayzek::Detector detector = ayzek::Detector::Model;
  int minStations = 0, triggerWindows = 0; // 0: ayzek's default
  // Empty: ayzek's default.
  std::optional<double> threshold, instantThreshold, release;
  ayzek::Locate locate = ayzek::Locate::Default;
  bool assess = false, scores = false, noMagnitude = false, verbose = false;
  QString output; // the run's working folder; empty: the home folder
  QString sites;  // NAME,LAT,LON lines
  QString extra;  // other options, as on the command line

  QJsonObject toJson() const;
  // Fields absent keep what `out` held.
  static bool fromJson(const QJsonObject &o, EarlyWarningForm *out,
                       Error *error);
};

// What a finished run said in its final report, and how it ended.
struct EarlyWarningResult {
  QString state; // "done", "failed", "cancelled"
  int exitCode = 0;
  ayzek::Summary summary;
  QString text; // the state and the counts, for people
  QJsonObject toJson() const;
};

class EarlyWarningService : public Service {
  Q_OBJECT
public:
  explicit EarlyWarningService(Backend &backend);
  void install(Dispatcher &d) override;

  EarlyWarningInstall installation() const;
  // Runs another copy of ayzek (empty: the shipped one again).
  void setExecutable(const QString &path);

  // The form as last remembered.
  EarlyWarningForm form() const;
  void saveForm(const EarlyWarningForm &f);
  // ayzek's options for `f`: the models of the installation when the form
  // names none, the assessment and scores in the output folder.
  ayzek::Options options(const EarlyWarningForm &f) const;
  // Checks `f`, remembers it and starts ayzek as a job; its id, or 0 with
  // `error` set: earlyWarning.running, earlyWarning.notFound,
  // earlyWarning.badFrom, earlyWarning.invalid (what is missing),
  // earlyWarning.outputFolder. `started` says what was run, for people.
  quint64 run(const EarlyWarningForm &f, QString *started, Error *error);
  // Stops the run; false when none is running.
  bool stop();
  // A station chosen elsewhere (the Map) into the settings `f`: a replay
  // reads files, not a station, so the input becomes the live stream and
  // NET.STA joins its streams (once). Without a network, or while a run
  // goes on, `f` is left alone. `message` says what was done or why not.
  // True when the station was taken.
  bool takeStation(EarlyWarningForm *f, const QString &station,
                   const QString &network, QString *message) const;

  bool running() const { return !job_.isNull(); }
  quint64 jobId() const;
  // The tagged lines of the running or last run, oldest first.
  const QList<ayzek::Event> &events() const { return events_; }
  // How the last run ended; empty while one runs and before the first.
  const std::optional<EarlyWarningResult> &result() const { return result_; }
  // EarlyWarningState: running, the job, the events, the result.
  QJsonObject state() const;

signals:
  void changed();                        // earlyWarning.changed
  void eventsAdded(int from, int count); // earlyWarning.events

private:
  void onLine(const QString &line);
  void flush();
  void finished();
  QPointer<Job> job_;
  QList<ayzek::Event> events_;
  int announced_ = 0; // events_ sent with earlyWarning.events
  std::optional<EarlyWarningResult> result_;
  QTimer flush_;
};

} // namespace skg::api
