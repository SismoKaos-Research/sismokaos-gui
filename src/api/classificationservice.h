// classification.*: classification: the dataset built from feature tables, the
// models and their settings, tuning, the results and the experiments table.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include "api/service.h"

namespace skg::api {

class ClassificationService : public Service {
  Q_OBJECT
public:
  using Service::Service;
  void install(Dispatcher &d) override;
};

} // namespace skg::api
