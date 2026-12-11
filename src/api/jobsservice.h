// jobs.*: the work of this session (tool runs, fetches, scans) as a list a
// client can watch and cancel. Every service starts its long work through
// start(), so a client follows all of it the same way:
//
//   job.added     { job }          a job was started
//   job.changed   { job }          its state or progress moved (at most ten
//                                  times a second per job)
//   job.output    { id, lines }    lines of its log (gathered the same way)
//   job.finished  { job }          it ended: done, failed or cancelled
//
// The jobs panel of the window shows the same JobModel.
#pragma once

#include <QHash>
#include <QList>
#include <QStringList>
#include <QTimer>

#include "api/service.h"

namespace skg {
class Job;
} // namespace skg

namespace skg::api {

class JobsService : public Service {
  Q_OBJECT
public:
  explicit JobsService(Backend &backend);
  void install(Dispatcher &d) override;

  // The jobs in the table, oldest first.
  QList<Job *> list() const;
  // A job by id (Job::id()), also one cleared from the table; null when none.
  Job *find(quint64 id) const;
  // Starts `job` (the job model takes it) and returns its id.
  quint64 start(Job *job);
  // False when there is no such job or it has ended.
  bool cancel(quint64 id);
  void clearFinished();

private:
  void watch(Job *job);
  void flush();
  struct Pending {
    bool changed = false;
    QStringList lines;
  };
  QHash<quint64, Pending> pending_;
  QTimer flush_;
};

} // namespace skg::api
