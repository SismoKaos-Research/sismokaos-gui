// The application without its window: the settings, the jobs, the open
// study and its active case, and a service per area of the work, all
// reachable as C++ (for the Qt window) and as JSON through one dispatcher
// (for skg-core, the tests, and a later front end of another kind).
//
// The window makes one over the parts it already has (main.cpp) and puts it
// in AppContext::api; skg-core and the tests make one with standalone(),
// which makes the parts too.
#pragma once

#include <QObject>
#include <QSettings>

#include <memory>

namespace skg {
class JobModel;
namespace study {
class StudyStore;
class ActiveCase;
} // namespace study
} // namespace skg

namespace skg::api {

class Dispatcher;
class JobsService;
class StudyService;
class CasesService;
class RunsService;
class CatalogService;
class MapService;
class IndicatorsService;
class TdvmsService;
class FeaturesService;
class ClassificationService;
class CompareService;
class HomeService;
class SettingsService;
class EarlyWarningService;

class Backend : public QObject {
  Q_OBJECT
public:
  // What the backend works on. None may be null except `active` (the
  // store's own ActiveCase is found, or made, then). They must outlive it.
  struct Parts {
    QSettings *settings = nullptr;
    JobModel *jobs = nullptr;
    study::StudyStore *study = nullptr;
    study::ActiveCase *active = nullptr;
  };

  explicit Backend(const Parts &parts, QObject *parent = nullptr);
  ~Backend() override;

  // A backend that owns its parts, over `settings` (which it does not own).
  static std::unique_ptr<Backend> standalone(QSettings *settings);

  Dispatcher &dispatcher() const { return *dispatcher_; }

  QSettings *qsettings() const { return parts_.settings; }
  JobModel *jobModel() const { return parts_.jobs; }
  study::StudyStore *store() const { return parts_.study; }
  study::ActiveCase *active() const { return parts_.active; }

  JobsService &jobs() const { return *jobs_; }
  StudyService &study() const { return *study_; }
  CasesService &cases() const { return *cases_; }
  RunsService &runs() const { return *runs_; }
  CatalogService &catalog() const { return *catalog_; }
  MapService &map() const { return *map_; }
  IndicatorsService &indicators() const { return *indicators_; }
  TdvmsService &tdvms() const { return *tdvms_; }
  FeaturesService &features() const { return *features_; }
  ClassificationService &classification() const { return *classification_; }
  CompareService &compare() const { return *compare_; }
  HomeService &home() const { return *home_; }
  SettingsService &settings() const { return *settings_; }
  EarlyWarningService &earlyWarning() const { return *earlyWarning_; }

private:
  struct Owned;
  std::unique_ptr<Owned> owned_; // standalone(): the parts it made
  Parts parts_;
  Dispatcher *dispatcher_;
  JobsService *jobs_;
  StudyService *study_;
  CasesService *cases_;
  RunsService *runs_;
  CatalogService *catalog_;
  MapService *map_;
  IndicatorsService *indicators_;
  TdvmsService *tdvms_;
  FeaturesService *features_;
  ClassificationService *classification_;
  CompareService *compare_;
  HomeService *home_;
  SettingsService *settings_;
  EarlyWarningService *earlyWarning_;
};

} // namespace skg::api
