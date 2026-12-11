#include "api/service.h"

#include <QCoreApplication>

#include "api/backend.h"
#include "api/dispatcher.h"

namespace skg::api {

Service::Service(Backend &backend) : QObject(&backend), backend_(backend) {}

void Service::emitEvent(const QString &name, const QJsonObject &payload) {
  backend_.dispatcher().emitEvent(name, payload);
}

Result Service::noStudy() {
  return Result::fail(
      errors::kNoStudy,
      QCoreApplication::translate("skg::api::Service", "No study is open."));
}

} // namespace skg::api
