// compare.*: comparison across cases: the series of a recipe's results over
// time per case and station, and the scores that compare them.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include "api/service.h"

namespace skg::api {

class CompareService : public Service {
  Q_OBJECT
public:
  using Service::Service;
  void install(Dispatcher &d) override;
};

} // namespace skg::api
