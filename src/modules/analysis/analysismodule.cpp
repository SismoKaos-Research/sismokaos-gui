#include "modules/analysis/analysismodule.h"

#include <QTabWidget>

#include "modules/analysis/catalogstep.h"
#include "modules/analysis/figuresstep.h"
#include "modules/analysis/regionspane.h"

namespace skg {

namespace {
struct AnalysisSteps {
  CatalogStep *catalog;
  RegionsPane *regions;
  FiguresStep *figures;
};

AnalysisSteps makeSteps(AppContext &ctx, QWidget *parent) {
  return {new CatalogStep(ctx, parent), new RegionsPane(ctx, parent),
          new FiguresStep(ctx, parent)};
}
} // namespace

QWidget *AnalysisModule::createWidget(AppContext &ctx, QWidget *parent) {
  auto *tabs = new QTabWidget(parent);
  tabs->setObjectName(QStringLiteral("analysisSteps"));
  const AnalysisSteps s = makeSteps(ctx, tabs);
  tabs->addTab(s.catalog, tr("Catalog and area"));
  tabs->addTab(s.regions, tr("Sub-regions (SOM)"));
  tabs->addTab(s.figures, tr("Figures"));
  return tabs;
}

QList<Step> AnalysisModule::createSteps(AppContext &ctx, QWidget *parent) {
  const AnalysisSteps s = makeSteps(ctx, parent);
  Step catalog;
  catalog.id = QStringLiteral("analysis.catalog");
  catalog.group = groups::kCatalog;
  catalog.title = [] { return tr("Catalog and area"); };
  catalog.description = [] {
    return tr("The earthquake catalog and which of its events are kept: "
              "dates, magnitude, depth, a fault zone or an area");
  };
  catalog.widget = s.catalog;
  catalog.order = 10;
  Step regions;
  regions.id = QStringLiteral("analysis.regions");
  regions.group = groups::kCatalog;
  regions.title = [] { return tr("Sub-regions (SOM)"); };
  regions.description = [] {
    return tr("The kept events split into seismic regions by a "
              "self-organising map, and by Mean Shift");
  };
  regions.widget = s.regions;
  regions.order = 20;
  Step figures;
  figures.id = QStringLiteral("analysis.figures");
  figures.group = groups::kWaveform;
  figures.title = [] { return tr("Figures"); };
  figures.description = [] {
    return tr("A station's feature table: the earthquakes around the "
              "station, labelled windows, metric figures and station "
              "comparison grids");
  };
  figures.widget = s.figures;
  figures.order = 40;
  return {catalog, regions, figures};
}

} // namespace skg
