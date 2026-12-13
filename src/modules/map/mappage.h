// The Map page: earthquakes and stations together. Its earthquakes are the
// open study's catalog when it names one, else the built-in list; its
// stations the AFAD list with the days each was operating, plus the
// study's extra stations; the shipped fault layer and country outlines
// under them. Each layer can be turned off, and a magnitude filter applies.
//
// Tools: pick earthquakes one by one (a click on a station opens its
// StationInfo box over the map), or make an area: a rectangle, a circle, a
// polygon, or provinces (a click picks or drops one; the area is their
// union). A time bar under
// the map plays the catalog: a histogram of the filtered earthquakes per
// year, play and pause, the date, which stretch of time behind it is shown
// and how fast it moves. Only stations operating at that date are drawn.
//
// Below the map, the selected earthquakes become cases ("Add as cases",
// which the Cases page takes as {"addEvents": [...]}) and the area a
// catalog filter (the Catalog step takes MapArea::navArgs(): {"area":
// [latMin, latMax, lonMin, lonMax]}, {"circle": [lat, lon, radiusKm]} or
// {"polygons": [[[lon, lat], ...], ...], "areaName": ...}).
#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QTimer>
#include <QWidget>

#include <optional>
#include <vector>

#include "core/module.h"
#include "modules/map/mapdata.h"
#include "modules/map/quakemap.h"

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSlider;
class QVBoxLayout;

namespace skg {

class Card;
class GeoLegend;
class StationInfo;

class MapModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("map"); }
  QString title() const override { return tr("Map"); }
  QString description() const override {
    return tr("Earthquakes and stations together: draw an area or pick "
              "earthquakes one by one; follow them in time with the time "
              "bar.");
  }
  Section section() const override { return Section::Study; }
  QString iconId() const override { return QStringLiteral("map"); }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
};

// The per-year bars over the time slider. A click on a bar moves the
// slider to the end of that year.
class YearHistogram : public QWidget {
  Q_OBJECT
public:
  explicit YearHistogram(QWidget *parent = nullptr);
  void setCounts(int firstYear, const std::vector<int> &counts);
  // The slider's year and the first year its window reaches.
  void setPosition(int year, int windowFirstYear);
  QSize sizeHint() const override { return {400, 46}; }
  QSize minimumSizeHint() const override { return {100, 30}; }

signals:
  void yearClicked(int year);

protected:
  void paintEvent(QPaintEvent *) override;
  void mousePressEvent(QMouseEvent *) override;
  bool event(QEvent *) override;

private:
  int yearAt(double x) const;
  int first_ = 0;
  std::vector<int> counts_;
  int year_ = 0, windowFirst_ = 0;
};

class MapPage : public QWidget {
  Q_OBJECT
public:
  MapPage(AppContext ctx, QWidget *parent = nullptr);

  // For tests and for the page itself.
  const mapdata::QuakeSet &quakes() const { return quakes_; }
  const std::vector<mapdata::MapStation> &stations() const {
    return stations_;
  }
  // Where the earthquakes come from, in words.
  QString source() const { return sourceText_; }
  QuakeMap *map() const { return map_; }
  QList<int> selection() const { return selected_; }
  // The area's bounding box (the rectangle itself for a rectangle).
  std::optional<mapdata::GeoBox> area() const;
  // The area as drawn.
  std::optional<MapArea> shape() const { return shape_; }
  void toggleQuake(int index);
  void setArea(const std::optional<mapdata::GeoBox> &box);
  void setShape(const std::optional<MapArea> &area);
  // Picks the province of index `index` in analysis::provinces(), or drops
  // it when picked; the area becomes the union of those picked.
  void toggleProvince(int index);
  QList<int> pickedProvinces() const { return provinces_; }
  // The earthquakes of the area the card counts (inside the shape; those
  // the time bar shows that pass the magnitude filter), largest first.
  std::vector<int> quakesInArea() const;
  // The station box over the map (hidden until a station is clicked).
  StationInfo *stationInfo() const { return stationInfo_; }
  // Opens the box for station `index` of stations(); -1 hides it.
  void showStation(int index);
  // The slider's date, UTC seconds.
  double time() const { return t_; }
  void setTime(double epoch);
  // Reads the earthquakes and the stations again (also done when first
  // shown and when the study's catalog changes). `wait`: in this thread,
  // not as a job.
  void reload(bool wait = false);
  // What "Add as cases" and "Use as catalog filter" do.
  void addAsCases();
  void useAsCatalogFilter();
  bool playing() const { return timer_.isActive(); }
  void setPlaying(bool on);

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;
  bool eventFilter(QObject *o, QEvent *e) override;

private:
  QString studyKey() const;
  void take(std::vector<analysis::Event> events, const QString &source);
  void retranslate();
  void refreshFilter();  // the magnitude filter changed
  void refreshTime();    // the slider's date changed
  void refreshSelection();
  void refreshArea();
  void placeStationInfo();
  void setTool(QuakeMap::Tool tool);
  void step();           // one frame of play
  mapdata::Window window() const;
  double speed() const;

  AppContext ctx_;
  mapdata::QuakeSet quakes_;
  std::vector<mapdata::MapStation> stations_;
  std::vector<int> cumulative_; // filtered earthquakes before index i
  QString sourceText_, loadedKey_;
  bool shownOnce_ = false, loading_ = false;
  double t_ = 0;
  QList<int> selected_; // in the order picked
  std::optional<MapArea> shape_;
  QList<int> provinces_; // picked, in order (indices of provinces())
  QTimer timer_;
  QElapsedTimer clock_;

  Card *mapCard_, *selCard_, *areaCard_;
  QuakeMap *map_;
  GeoLegend *legend_;
  QPushButton *province_, *polygon_, *circle_, *undo_;
  QLabel *areaWhat_;
  StationInfo *stationInfo_;
  QPushButton *pick_, *draw_, *quakeChip_, *stationChip_, *faultChip_,
      *countryChip_, *clear_, *fit_;
  QPushButton *provinceChip_;
  // The fault chip follows the fault layer chosen in the Settings (the
  // user's MTA file, else EFSM20); `load` also hands the file to the map.
  void syncFaultSource(bool load);
  QLabel *minMagLabel_;
  QDoubleSpinBox *minMag_;
  YearHistogram *hist_;
  QPushButton *play_;
  QSlider *slider_;
  QLabel *date_, *shown_, *windowLabel_, *speedLabel_, *first_, *last_;
  QComboBox *window_, *speed_;
  QPushButton *addCases_, *useFilter_;
  QLabel *selEmpty_, *areaEmpty_, *areaNote_, *credits_;
  QWidget *selRows_, *areaBody_;
  QVBoxLayout *selRowsLayout_;
  QLabel *tileCaption_[4], *tileValue_[4];
  QListWidget *areaList_;
};

} // namespace skg
