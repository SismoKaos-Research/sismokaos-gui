// The Analysis module (the SCAP port and the catalog tools), as three steps:
//
//  - "analysis.catalog" (1. Catalog): the earthquake catalog and which of
//    its events are kept (dates, magnitude, depth, a fault zone, a circle or
//    an area drawn on the Map page), with a summary, the events and an
//    export. The old id "analysis" lands here.
//  - "analysis.regions" (1. Catalog): the kept events split into seismic
//    regions (a linear SOM, and a SOM grouped by Mean Shift).
//  - "analysis.figures" (2. Waveforms): a station's feature table with the
//    earthquakes around the station (Around the station), labelled windows
//    (Labels), the metric figures (Figures) and station comparison grids
//    (Grid).
//
// What the steps share (the catalog read once, its filter and what it
// keeps, the fault lines, the table and the station, and what follows from
// them) is the catalog service's (api/catalogservice.h); the steps are its
// pages.
#pragma once

#include <QWidget>

#include "api/catalogservice.h"
#include "core/module.h"

namespace skg {

class AnalysisModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("analysis"); }
  QString group() const override { return groups::kCatalog; }
  QString title() const override { return tr("Analysis"); }
  QString description() const override {
    return tr("The earthquake catalog and the area, sub-regions, and the "
              "figures of a station's feature table");
  }
  // The three steps in tabs of one widget (for a window without groups and
  // for tests).
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
  QList<Step> createSteps(AppContext &ctx, QWidget *parent) override;
};

} // namespace skg
