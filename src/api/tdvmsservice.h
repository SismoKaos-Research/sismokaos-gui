// tdvms.*: getting waveforms: the request ledger, planning and fetching
// requests (as jobs), FDSN downloads, coverage, and a case's downloads. The
// mailbox password never crosses the API in either direction except to be set.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include "api/service.h"

namespace skg::api {

class TdvmsService : public Service {
  Q_OBJECT
public:
  using Service::Service;
  void install(Dispatcher &d) override;
};

} // namespace skg::api
