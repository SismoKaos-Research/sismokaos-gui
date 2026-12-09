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
// The steps share one AnalysisShared: the catalog read once, the fault
// lines, the table and the station, and what follows from them.
#pragma once

#include <QDate>
#include <QObject>
#include <QWidget>

#include <memory>
#include <optional>
#include <vector>

#include "analysis/events.h"
#include "analysis/faults.h"
#include "cbi/table.h"
#include "core/module.h"
#include "fx/npy.h"

namespace skg {

// Which catalog the steps read.
enum class CatalogSource { Study, BuiltIn, File };

// Which events of the catalog the Catalog step keeps: the Indicators'
// selection (a fault zone, a circle or a rectangle, homogenised
// magnitudes, declustering) and limits of its own.
struct CatalogFilter {
  cbi::CatalogSelection selection; // its `start` is not used: see `from`
  std::optional<QDate> from, to;   // UTC days, both included
  double minMag = 0;               // 0: every magnitude
  double maxDepthKm = 0;           // 0: every depth
  CatalogFilter() { selection.zone = cbi::CatalogSelection::Zone::None; }
  // Something is dropped.
  bool active() const;
  // "36.80–39.10° N · 36.20–40.10° E · from 2014-01-01 · M ≥ 2.0".
  QString text() const;
};
// The events `filter` keeps, oldest first; `log` gets a line per step.
// Throws std::runtime_error (a zone file that cannot be read).
std::vector<analysis::Event>
applyCatalogFilter(const std::vector<analysis::Event> &events,
                   const CatalogFilter &filter, QStringList *log = nullptr);

struct AnalysisState {
  QString tablePath;
  fx::NpyTable table;
  double winSec = 200;
  QString station; // code, from the run metadata or typed
  std::optional<analysis::Station> position;
  // The catalog the steps read: its source, its file (empty for the
  // built-in list), and a name for it in sentences.
  CatalogSource catalogSource = CatalogSource::File;
  QString catalogPath;
  // The catalog file as chosen, also when it holds only coordinates (no
  // Date or Magnitude) and so gives no events; the Regions step reads it.
  QString catalogFile;
  QString catalogName;
  double catalogOffsetHours = 0;
  std::vector<analysis::Event> events;
  // What the Catalog step keeps of them (the filter last applied).
  CatalogFilter filter;
  std::vector<analysis::Event> selected;
  bool selectionReady = false;
  QString faultsPath;
  analysis::FaultIndex faults;
  std::vector<analysis::EventAtStation>
      eventsAtStation; // within the table's period, by SCAP's bands
  std::optional<analysis::EventAtStation> mainEvent;
  QString lang = QStringLiteral("tr");
  // The table's time span, UTC seconds; zero when no table.
  double spanStart = 0, spanEnd = 0;
  bool hasTable() const { return table.rows > 0; }
};

// What the three steps share, and the reading of the catalog and the fault
// lines (as jobs: the files are large).
class AnalysisShared : public QObject {
  Q_OBJECT
public:
  AnalysisShared(const AppContext &ctx, QObject *parent = nullptr);

  AppContext ctx;
  std::shared_ptr<AnalysisState> state;

  // Reads this catalog (in the background unless `wait`), then applies the
  // filter again and emits catalogChanged(). An unchanged choice is not
  // read again unless `force`.
  void setCatalog(CatalogSource source, const QString &file,
                  double offsetHours, bool wait = false, bool force = false);
  // The catalog chosen in the settings, read once when a step first needs
  // it.
  void ensureCatalog();
  // A step has asked for the catalog (or it has been read).
  bool catalogWanted() const { return catalogWanted_; }
  bool catalogLoading() const { return catalogLoading_; }
  // Applies `filter` to the catalog's events (in the background for a large
  // catalog unless `wait`), then emits selectionChanged().
  void applyFilter(const CatalogFilter &filter, bool wait = false);
  bool filtering() const { return filtering_; }
  // The fault shapefile shared by the steps (empty: none).
  void setFaults(const QString &path, bool wait = false);
  // The events around the station in the table's period, again.
  void recompute();
  // A sentence on what was read, or why not.
  QString message() const { return message_; }
  bool messageIsWarning() const { return warning_; }

signals:
  // ensureCatalog(): the Catalog step answers with setCatalog().
  void catalogRequested();
  void catalogChanged();
  void selectionChanged();
  void faultsChanged();
  // eventsAtStation and the main event changed.
  void changed();
  void messageChanged();

private:
  void say(const QString &message, bool warning = false);

  bool catalogLoading_ = false, filtering_ = false, catalogWanted_ = false;
  QString catalogKey_;
  int filterSerial_ = 0;
  QString message_;
  bool warning_ = false;
};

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
