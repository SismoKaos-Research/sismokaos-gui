// catalog.*: the study's earthquake catalogue: loading it, the filter the
// Catalog step applies, the events it leaves, regions, and the figures drawn
// from it (written as files; a client shows the file).
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include "api/service.h"

namespace skg::api {

class CatalogService : public Service {
  Q_OBJECT
public:
  using Service::Service;
  void install(Dispatcher &d) override;
};

} // namespace skg::api
