#include "api/jobsservice.h"

#include "api/backend.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "jobs/job.h"
#include "jobs/jobmodel.h"

namespace skg::api {

namespace {
QString s(const char *text) { return QString::fromLatin1(text); }

bool ended(const Job *j) {
  return j->state() == Job::State::Done || j->state() == Job::State::Failed ||
         j->state() == Job::State::Cancelled;
}
} // namespace

JobsService::JobsService(Backend &backend) : Service(backend) {
  flush_.setSingleShot(true);
  flush_.setInterval(100);
  connect(&flush_, &QTimer::timeout, this, &JobsService::flush);
  JobModel *model = backend.jobModel();
  // Jobs added to the model by anyone (the window's pages still add some
  // directly) are followed as well as those started here.
  connect(model, &JobModel::jobAdded, this, [this](Job *job) {
    watch(job);
    emitEvent(s("job.added"), {{s("job"), toJson(*job)}});
  });
}

void JobsService::install(Dispatcher &d) {
  d.addEvent({s("job.added"), s("A job was started."), s("{ job: Job }")});
  d.addEvent({s("job.changed"),
              s("A job's state or progress moved (at most ten times a "
                "second per job)."),
              s("{ job: Job }")});
  d.addEvent({s("job.output"), s("New lines of a job's log."),
              s("{ id: number; lines: string[] }")});
  d.addEvent({s("job.finished"), s("A job ended: done, failed or cancelled."),
              s("{ job: Job }")});

  d.add({s("jobs.list"), s("The jobs of this session, oldest first."), s("{}"),
         s("Job[]")},
        [this](const QJsonObject &) {
          QJsonArray out;
          for (const Job *j : list())
            out.append(toJson(*j));
          return Result(out);
        });
  d.add({s("jobs.get"), s("One job, with its whole log when log is true."),
         s("{ id: number; log?: boolean }"), s("{ job: Job; log?: string[] }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const qint64 id = p.integer64("id");
          const bool withLog = p.boolean("log", false);
          if (!p.ok())
            return p.error();
          const Job *j = find(quint64(id));
          if (!j)
            return Result::fail(errors::kNotFound,
                                tr("There is no job %1.").arg(id));
          QJsonObject out{{s("job"), toJson(*j)}};
          if (withLog)
            out.insert(s("log"), jsonStrings(j->log()));
          return out;
        });
  d.add({s("jobs.cancel"), s("Asks a job to stop."), s("{ id: number }"),
         s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const qint64 id = p.integer64("id");
          if (!p.ok())
            return p.error();
          if (!cancel(quint64(id)))
            return Result::fail(errors::kNotFound,
                                tr("There is no running job %1.").arg(id));
          return {};
        });
  d.add({s("jobs.clearFinished"),
         s("Takes the jobs that have ended out of the list."), s("{}"),
         s("null")},
        [this](const QJsonObject &) {
          clearFinished();
          return Result();
        });
}

QList<Job *> JobsService::list() const {
  QList<Job *> out;
  JobModel *m = backend().jobModel();
  for (int row = 0; row < m->rowCount(); ++row)
    out << m->jobAt(row);
  return out;
}

Job *JobsService::find(quint64 id) const {
  return backend().jobModel()->jobById(id);
}

quint64 JobsService::start(Job *job) {
  backend().jobModel()->add(job);
  return job->id();
}

bool JobsService::cancel(quint64 id) {
  Job *j = find(id);
  if (!j || ended(j))
    return false;
  j->cancel();
  return true;
}

void JobsService::clearFinished() { backend().jobModel()->clearFinished(); }

void JobsService::watch(Job *job) {
  const quint64 id = job->id();
  connect(job, &Job::lineReceived, this, [this, id](const QString &line) {
    pending_[id].lines << line;
    if (!flush_.isActive())
      flush_.start();
  });
  connect(job, &Job::progressChanged, this, [this, id] {
    pending_[id].changed = true;
    if (!flush_.isActive())
      flush_.start();
  });
  connect(job, &Job::stateChanged, this, [this, job, id] {
    if (!ended(job)) {
      pending_[id].changed = true;
      if (!flush_.isActive())
        flush_.start();
      return;
    }
    // Its last lines first, then the end.
    const Pending p = pending_.take(id);
    if (!p.lines.isEmpty())
      emitEvent(s("job.output"),
                {{s("id"), double(id)}, {s("lines"), jsonStrings(p.lines)}});
    emitEvent(s("job.finished"), {{s("job"), toJson(*job)}});
  });
}

void JobsService::flush() {
  const QHash<quint64, Pending> pending = std::exchange(pending_, {});
  for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
    const Job *job = find(it.key());
    if (!job)
      continue;
    if (!it->lines.isEmpty())
      emitEvent(s("job.output"), {{s("id"), double(it.key())},
                                  {s("lines"), jsonStrings(it->lines)}});
    if (it->changed)
      emitEvent(s("job.changed"), {{s("job"), toJson(*job)}});
  }
}

} // namespace skg::api
