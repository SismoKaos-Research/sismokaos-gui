// study.* and active.*: which study is open (opening, creating, closing,
// reading it again, the recent ones) and which of its cases and stations
// every page works on.
//
//   study.changed   { state }               opened, closed or edited
//   active.changed  { caseId, station }     another case or station
//
// study.get gives the whole study (cases, recipes, inputs); the areas that
// edit it (cases.*, runs.* for recipes) do so through the store, and every
// edit ends in study.changed.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "api/service.h"

namespace skg::api {

class StudyService : public Service {
  Q_OBJECT
public:
  explicit StudyService(Backend &backend);
  void install(Dispatcher &d) override;

  // StudyState: open or not, where, its name, whether it holds the lock,
  // whether study.toml changed on disk, its missing inputs.
  QJsonObject state() const;

  // Each false with `error` set when it cannot be done. A refusal for the
  // lock is study.locked, with the holder in details.holder.
  bool open(const QString &dir, bool breakLock, Error *error);
  bool create(const QString &dir, const QString &name, Error *error);
  void close();
  bool reload(Error *error);
  // Folders of the studies opened lately, newest first, with their names.
  QJsonArray recent() const;

  QJsonObject active() const; // { caseId, station }
  // As ActiveCase::set(); an unknown case is an error.
  bool setActive(const QString &caseId, const QString &station, Error *error);

private:
  Error lockOrFailure(const QString &fallbackCode,
                      const QString &message) const;
};

} // namespace skg::api
