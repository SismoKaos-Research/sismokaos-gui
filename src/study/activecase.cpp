#include "study/activecase.h"

#include "study/store.h"

namespace skg::study {

ActiveCase::ActiveCase(StudyStore *store) : QObject(store), store_(store) {
  setObjectName(QStringLiteral("activeCase"));
  connect(store_, &StudyStore::changed, this, &ActiveCase::follow);
  follow();
}

ActiveCase *ActiveCase::of(const StudyStore *store) {
  return store ? store->findChild<ActiveCase *>(QString(),
                                                Qt::FindDirectChildrenOnly)
               : nullptr;
}

const Case *ActiveCase::currentCase() const {
  if (!store_->isOpen() || case_.isEmpty())
    return nullptr;
  return store_->study().findCase(case_);
}

const StationRef *ActiveCase::currentStation() const {
  const Case *c = currentCase();
  if (!c)
    return nullptr;
  for (const StationRef &st : c->stations)
    if (st.code == station_)
      return &st;
  return nullptr;
}

bool ActiveCase::assign(const QString &caseId, const QString &station) {
  if (caseId == case_ && station == station_)
    return false;
  case_ = caseId;
  station_ = station;
  return true;
}

void ActiveCase::set(const QString &caseId, const QString &station) {
  if (!store_->isOpen())
    return;
  const Case *c = store_->study().findCase(caseId);
  if (!c)
    return;
  const auto has = [c](const QString &code) {
    for (const StationRef &st : c->stations)
      if (st.code == code)
        return true;
    return false;
  };
  QString code;
  if (!station.isEmpty() && has(station))
    code = station;
  else if (has(station_))
    code = station_;
  else if (!c->stations.isEmpty())
    code = c->stations.first().code;
  if (assign(caseId, code))
    emit changed();
}

void ActiveCase::setStation(const QString &station) {
  const Case *c = currentCase();
  if (!c)
    return;
  for (const StationRef &st : c->stations)
    if (st.code == station) {
      if (assign(case_, station))
        emit changed();
      return;
    }
}

bool ActiveCase::selectStation(const QString &station) {
  if (!store_->isOpen() || station.trimmed().isEmpty())
    return false;
  const auto codeIn = [&station](const Case &c) {
    for (const StationRef &st : c.stations)
      if (st.code.compare(station.trimmed(), Qt::CaseInsensitive) == 0)
        return st.code;
    return QString();
  };
  if (const Case *c = currentCase()) {
    const QString code = codeIn(*c);
    if (!code.isEmpty()) {
      setStation(code);
      return true;
    }
  }
  for (const Case &c : store_->study().cases) {
    const QString code = codeIn(c);
    if (!code.isEmpty()) {
      set(c.id, code);
      return true;
    }
  }
  return false;
}

void ActiveCase::follow() {
  following_ = true;
  QString caseId, code;
  if (store_->isOpen()) {
    const Study &s = store_->study();
    const Case *c = s.findCase(case_);
    if (!c && !s.cases.isEmpty())
      c = &s.cases.first();
    if (c) {
      caseId = c->id;
      for (const StationRef &st : c->stations)
        if (st.code == station_)
          code = st.code;
      if (code.isEmpty() && !c->stations.isEmpty())
        code = c->stations.first().code;
    }
  }
  if (assign(caseId, code))
    emit changed();
  following_ = false;
}

} // namespace skg::study
