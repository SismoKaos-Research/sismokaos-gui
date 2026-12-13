// indicators.*: the catalogue-based indicators (the catalog-based-indicators
// port): their settings (remembered between sessions), what other steps
// hand on (the navigation contract "indicators", take()), a run over the
// chosen events as a job, and the table and figures of a finished run, or
// of the active case's finished run of the study's recipe.
//
//   indicators.settingsChanged { settings }  the settings changed
//   indicators.changed         { state }     a run started or ended
//   indicators.shown           { result }    another run folder is shown
//   indicators.said            { message, warning, lines }
//                                            what a describe, an estimate
//                                            or a run ended with
#pragma once

#include <QDate>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QPolygonF>
#include <QStringList>
#include <QVariantMap>

#include <optional>
#include <vector>

#include "api/service.h"
#include "cbi/run.h"
#include "study/runs.h"

namespace skg {

class Job;

namespace api {

class IndicatorsService : public Service {
  Q_OBJECT
public:
  explicit IndicatorsService(Backend &backend);
  void install(Dispatcher &d) override;

  // The page's settings: which events (as the Catalog step's filter) and
  // how the indicators are computed and drawn.
  struct Settings {
    QString catalog;
    cbi::CatalogSelection::Zone zone = cbi::CatalogSelection::Zone::Eafz;
    QString zoneFile, strands; // strands: comma-separated
    double bufferKm = 30, lat = 38, lon = 39, radiusKm = 100;
    double latMin = 36, latMax = 40, lonMin = 36, lonMax = 41;
    // The polygon area (zone "polygon", from the Catalog step): rings with
    // x = longitude, y = latitude, and its name.
    std::vector<QPolygonF> polygons;
    QString areaName;
    bool useStart = false;
    QDate start{2014, 1, 1};
    bool homogenize = false;
    QString conversion;
    bool decluster = false;
    double mc = 1.3, magBin = 0.1;
    int window = 12;
    QChar windowUnit = QLatin1Char('M'); // D, W, M or Y
    int step = 1;
    QChar stepUnit = QLatin1Char('M');
    double sigma = 0.4;
    QString ma = QStringLiteral("7,15,23"); // comma-separated counts
    bool maCombined = false, bollinger = false;
    int bbWindow = 20;
    double bbK = 2.0;
    double labelMag = 6.0;
    int labelDays = 90;
    QString outRoot;
    bool plots = true;
    int dpi = 100;
  };
  Settings settings() const { return settings_; }
  // Remembered between sessions unless `save` is false.
  void setSettings(const Settings &s, bool save = true);
  // A region's own catalogue (the Sub-regions step), read instead of the
  // catalogue setting while set.
  QString regionCatalog() const { return regionCatalog_; }
  QString regionName() const { return regionName_; }
  void clearRegion();
  // What another step hands on (Navigator::show("indicators", args)):
  //   {"area": [latMin, latMax, lonMin, lonMax]}   the Map page's rectangle;
  //   {"catalog", "zone", "zoneFile", "strands", "bufferKm", "lat", "lon",
  //    "radiusKm", "polygons", "areaName", "start", "homogenize",
  //    "decluster"}  the Catalog step's ("polygons": rings of [lon, lat]
  //    points for the zone "polygon"; that zone without rings is "none");
  //   {"regionCatalog": path, "regionName": text}  a region's catalogue.
  void take(const QVariantMap &args);
  // The study's inputs: its own catalogue, and the case's zone (its circle
  // or its fault traces). Answers whether the study holds the catalogue.
  bool followCase(const study::Study *study, const study::Case *c);
  // The study holds the catalogue (the page keeps it read-only).
  bool catalogHeld() const { return catalogHeld_; }

  // The settings as a study recipe's (study/runs.h lists the keys); empty
  // with `error` set when a setting has no recipe form.
  QVariantMap recipeSettings(QString *error) const;
  // The run's options from the settings, or false with `error`.
  bool options(cbi::RunOptions *o, QString *error) const;

  // Jobs. Each answers the job's id, or 0 with `error` set.
  quint64 describe(Error *error);
  quint64 estimateMc(Error *error);
  quint64 fitConversion(const QString &national, const QString &out,
                        Error *error);
  quint64 run(Error *error);
  void stop();
  // A run or a calibration is running.
  bool running() const { return running_ != nullptr; }
  quint64 runningJobId() const;
  // The last message for the page's status line.
  QString message() const { return message_; }
  bool messageIsWarning() const { return warning_; }
  // A run made here has finished.
  bool hasResult() const { return hasResult_; }

  // The run folder shown: its window table and figures.
  struct Figure {
    QString label; // "b_value", "b_value  ·  MA 7"
    QString key;   // the name without the run's prefix
    QString path;
  };
  struct Shown {
    QString dir;
    cbi::IndicatorTable table;
    QList<Figure> figures;
    QString note; // why the table could not be read, or empty
  };
  // Shows an output folder: its *_pencereler.csv and PNGs.
  void open(const QString &dir);
  void clear();
  const Shown &shown() const { return shown_; }
  // The indicator buttons' keys, in order: the start of the figure names
  // each one shows ("" for the rest).
  static QStringList indicatorKeys();
  // The shown figures of indicator `index` (of indicatorKeys()).
  QList<Figure> figuresOf(int index) const;

  // The study's indicators recipes.
  QList<const study::Recipe *> recipes() const;
  // The folder of the case's finished run of the recipe, or empty.
  QString caseRunDir(const QString &recipeId, const QString &caseId) const;
  // Shows the case's finished run of the recipe, unless a run made here or
  // a folder opened by hand is shown.
  void showCaseRun(const QString &recipeId, const QString &caseId);
  struct Status {
    const study::Recipe *recipe = nullptr;
    int done = 0, all = 0; // counted when asked
    std::optional<study::CellState> caseState;
  };
  Status status(const QString &recipeId, const QString &caseId,
                bool count) const;

  QJsonObject state() const;
  QJsonObject settingsJson() const;
  QJsonObject shownJson() const;

signals:
  void settingsChanged();
  void changed();
  void shownChanged();
  void said(const QString &message, bool warning);
  // The lines of the page's log: cleared when a run starts, then the run's.
  void logCleared();
  void logLines(const QStringList &lines);

private:
  void save() const;
  void say(const QString &message, bool warning, const QStringList &lines = {});
  void changedNow();
  void watch(Job *job);

  Settings settings_;
  QString regionCatalog_, regionName_;
  bool catalogHeld_ = false;
  QPointer<Job> running_;
  bool hasResult_ = false;
  cbi::RunResult result_;
  Shown shown_;
  QString caseRunDir_;
  QString message_;
  bool warning_ = false;
};

} // namespace api
} // namespace skg
