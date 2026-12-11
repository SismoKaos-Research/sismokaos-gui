// features.*: feature extraction: the settings, a preview of a station's
// traces, starting a run, and reading a finished run's tables.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include "api/service.h"

namespace skg::api {

class FeaturesService : public Service {
  Q_OBJECT
public:
  using Service::Service;
  void install(Dispatcher &d) override;
};

} // namespace skg::api
