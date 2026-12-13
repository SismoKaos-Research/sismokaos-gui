// The active case: the case of the open study, and the station of it, that
// every page works on. The context bar over a module's steps
// (studyui/contextbar.h) and the study bar of each tool page
// (studyui/studyinputs.h) both show it and both change it, so a case chosen
// on one page is the case of all of them.
//
// It follows the study: when the study changes it keeps its case and
// station while they are still there, and otherwise falls back to the first
// case and that case's first station (nothing when the study has no cases,
// or none is open).
//
// One is made by the application, as a child of the StudyStore; of() finds
// it from the store, so a widget that only has the store can follow it too.
// Without one (in tests that make none) the pages keep a selection of their
// own, as before.
#pragma once

#include <QObject>
#include <QString>

#include "study/study.h"

namespace skg::study {

class StudyStore;

class ActiveCase : public QObject {
  Q_OBJECT
public:
  // Becomes a child of `store`.
  explicit ActiveCase(StudyStore *store);

  // The one made for `store`, or null.
  static ActiveCase *of(const StudyStore *store);

  StudyStore *store() const { return store_; }
  // Empty when there is none.
  QString caseId() const { return case_; }
  QString station() const { return station_; }
  // The case and the station in the open study, or null.
  const Case *currentCase() const;
  const StationRef *currentStation() const;

  // Makes `caseId` the active case. `station` empty, or not one of the
  // case's stations: the station stays when the new case has it too,
  // otherwise it becomes the case's first. An id the study does not have is
  // ignored.
  void set(const QString &caseId, const QString &station = {});
  // Another station of the active case; ignored when the case has no such
  // station.
  void setStation(const QString &station);
  // A station chosen elsewhere (the Map): it becomes the active station, in
  // the active case when that case has it, otherwise in the first case of
  // the study that has it (letter case ignored). False, and nothing
  // changed, when no case has it.
  bool selectStation(const QString &station);
  // True while it is catching up with a change of the study (inside
  // StudyStore::changed). A widget that also listens to the store refreshes
  // from there and can let this changed() pass.
  bool following() const { return following_; }

signals:
  // The case or the station changed (also when the study's change took
  // them away).
  void changed();

private:
  void follow(); // the study changed: keep what is still there
  bool assign(const QString &caseId, const QString &station);

  StudyStore *store_;
  QString case_, station_;
  bool following_ = false;
};

} // namespace skg::study
