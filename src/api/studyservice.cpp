#include "api/studyservice.h"

#include <QDir>

#include "api/backend.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "study/activecase.h"
#include "study/store.h"

namespace skg::api {

namespace {
QString s(const char *text) { return QString::fromLatin1(text); }
} // namespace

StudyService::StudyService(Backend &backend) : Service(backend) {
  connect(backend.store(), &study::StudyStore::changed, this,
          [this] { emitEvent(s("study.changed"), {{s("state"), state()}}); });
  connect(backend.active(), &study::ActiveCase::changed, this,
          [this] { emitEvent(s("active.changed"), active()); });
}

void StudyService::install(Dispatcher &d) {
  d.addType({s("StudyState"),
             s("{ open: boolean; dir: string; name: string; holdsLock: "
               "boolean; changedOnDisk: boolean; missingInputs: "
               "MissingInput[]; caseCount: number; recipeCount: number }"),
             s("Whether a study is open and how it stands. holdsLock false "
               "on an open study: it is on read-only media and nothing may "
               "be run into it.")});
  d.addType({s("ActiveCase"), s("{ caseId: string; station: string }"),
             s("The case and station every page works on; empty strings "
               "when there is none.")});
  d.addType({s("RecentStudy"), s("{ dir: string; name: string }"), {}});

  d.addEvent({s("study.changed"),
              s("A study was opened, closed, edited or read again."),
              s("{ state: StudyState }")});
  d.addEvent({s("active.changed"), s("Another active case or station."),
              s("ActiveCase")});

  d.add({s("study.state"), s("Whether a study is open, and how it stands."),
         s("{}"), s("StudyState")},
        [this](const QJsonObject &) { return Result(state()); });
  d.add({s("study.get"), s("The open study: its inputs, cases and recipes."),
         s("{}"), s("Study")},
        [this](const QJsonObject &) -> Result {
          const study::StudyStore *st = backend().store();
          if (!st->isOpen())
            return noStudy();
          return toJson(st->study());
        });
  d.add({s("study.open"),
         s("Opens the study in a folder. Refused with study.locked (details: "
           "{ holder: LockHolder }) while another window holds it; "
           "breakLock opens one held from another computer anyway."),
         s("{ dir: string; breakLock?: boolean }"), s("StudyState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString dir = p.string("dir");
          const bool breakLock = p.boolean("breakLock", false);
          if (!p.ok())
            return p.error();
          Error e;
          if (!open(dir, breakLock, &e))
            return e;
          return state();
        });
  d.add({s("study.create"), s("Makes a new study in a folder and opens it."),
         s("{ dir: string; name: string }"), s("StudyState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString dir = p.string("dir");
          const QString name = p.string("name");
          if (!p.ok())
            return p.error();
          Error e;
          if (!create(dir, name, &e))
            return e;
          return state();
        });
  d.add({s("study.close"), s("Closes the open study."), s("{}"), s("null")},
        [this](const QJsonObject &) {
          close();
          return Result();
        });
  d.add({s("study.reload"),
         s("Reads study.toml again (after another program changed it)."),
         s("{}"), s("StudyState")},
        [this](const QJsonObject &) -> Result {
          Error e;
          if (!reload(&e))
            return e;
          return state();
        });
  d.add({s("study.recent"), s("The studies opened lately, newest first."),
         s("{}"), s("RecentStudy[]")},
        [this](const QJsonObject &) { return Result(recent()); });
  d.add({s("active.get"), s("The case and station every page works on."),
         s("{}"), s("ActiveCase")},
        [this](const QJsonObject &) { return Result(active()); });
  d.add({s("active.set"),
         s("Makes a case (and station) the active one. Without station, or "
           "with one the case does not have, the station stays when the "
           "case has it, else becomes the case's first."),
         s("{ caseId: string; station?: string }"), s("ActiveCase")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString caseId = p.string("caseId");
          const QString station = p.string("station", QString());
          if (!p.ok())
            return p.error();
          Error e;
          if (!setActive(caseId, station, &e))
            return e;
          return active();
        });
}

QJsonObject StudyService::state() const {
  const study::StudyStore *st = backend().store();
  if (!st->isOpen())
    return {{s("open"), false},          {s("dir"), QString()},
            {s("name"), QString()},      {s("holdsLock"), false},
            {s("changedOnDisk"), false}, {s("missingInputs"), QJsonArray()},
            {s("caseCount"), 0},         {s("recipeCount"), 0}};
  QJsonArray missing;
  for (const study::MissingInput &m : st->study().missingInputs())
    missing.append(toJson(m));
  return {{s("open"), true},
          {s("dir"), st->study().dir},
          {s("name"), st->study().name},
          {s("holdsLock"), st->holdsLock()},
          {s("changedOnDisk"), st->changedOnDisk()},
          {s("missingInputs"), missing},
          {s("caseCount"), int(st->study().cases.size())},
          {s("recipeCount"), int(st->study().recipes.size())}};
}

Error StudyService::lockOrFailure(const QString &fallbackCode,
                                  const QString &message) const {
  const study::StudyStore::LockHolder &h = backend().store()->refusedBy();
  if (h.refused)
    return Error{s("study.locked"), message,
                 QJsonObject{{s("holder"), toJson(h)}}};
  return Error{fallbackCode, message, {}};
}

bool StudyService::open(const QString &dir, bool breakLock, Error *error) {
  QString why;
  if (backend().store()->open(dir, &why, breakLock))
    return true;
  if (error)
    *error = lockOrFailure(s("study.openFailed"), why);
  return false;
}

bool StudyService::create(const QString &dir, const QString &name,
                          Error *error) {
  QString why;
  if (backend().store()->create(dir, name, &why))
    return true;
  if (error)
    *error = lockOrFailure(s("study.createFailed"), why);
  return false;
}

void StudyService::close() { backend().store()->close(); }

bool StudyService::reload(Error *error) {
  if (!backend().store()->isOpen()) {
    if (error)
      *error = noStudy().error();
    return false;
  }
  QString why;
  if (backend().store()->reload(&why))
    return true;
  if (error)
    *error = Error{s("study.reloadFailed"), why, {}};
  return false;
}

QJsonArray StudyService::recent() const {
  QJsonArray out;
  for (const QString &dir : backend().store()->recent())
    out.append(QJsonObject{{s("dir"), dir},
                           {s("name"), study::StudyStore::nameOf(dir)}});
  return out;
}

QJsonObject StudyService::active() const {
  const study::ActiveCase *a = backend().active();
  return {{s("caseId"), a->caseId()}, {s("station"), a->station()}};
}

bool StudyService::setActive(const QString &caseId, const QString &station,
                             Error *error) {
  const study::StudyStore *st = backend().store();
  if (!st->isOpen()) {
    if (error)
      *error = noStudy().error();
    return false;
  }
  if (!st->study().findCase(caseId)) {
    if (error)
      *error =
          Error{errors::kNotFound, tr("The study has no case %1.").arg(caseId),
                QJsonObject{{s("caseId"), caseId}}};
    return false;
  }
  backend().active()->set(caseId, station);
  return true;
}

} // namespace skg::api
