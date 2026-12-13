#include "app/appmodules.h"

#include "core/moduleregistry.h"
#include "modules/analysis/analysismodule.h"
#include "modules/classification/classificationmodule.h"
#include "modules/density/densitymodule.h"
#include "modules/earlywarning/earlywarningmodule.h"
#include "modules/features/featuresmodule.h"
#include "modules/home/homemodule.h"
#include "modules/indicators/indicatorsmodule.h"
#include "modules/map/mappage.h"
#include "modules/settings/settingsmodule.h"
#include "modules/study/studymodule.h"
#include "modules/tdvms/tdvmsmodule.h"

namespace skg {

void registerModules(ModuleRegistry &modules, I18n *i18n, Theme *theme,
                     const QString &manualUrl) {
  // Each module goes to its group page (core/module.h) or has a page of its
  // own. A new module is one more line here.
  // Home: the overview, then the runs of the study.
  modules.emplace<HomeModule>(manualUrl);
  modules.emplace<RunsModule>();
  // The map: a page of its own under Home.
  modules.emplace<MapModule>();
  // 1. Catalog: catalog and area, sub-regions, indicators, density maps.
  modules.emplace<AnalysisModule>();
  modules.emplace<IndicatorsModule>();
  modules.emplace<DensityModule>();
  // 2. Waveforms: cases, data, filter and window, chaos features, figures
  // (from AnalysisModule), comparison.
  modules.emplace<CasesModule>();
  modules.emplace<TdvmsModule>();
  modules.emplace<FeaturesModule>();
  modules.emplace<CompareModule>();
  // 3. Machine learning: dataset and classes, models, tuning, results.
  modules.emplace<ClassificationModule>();
  // Pages of their own, under the divider.
  modules.emplace<EarlyWarningModule>();
  modules.emplace<SettingsModule>(i18n, theme);
}

} // namespace skg
