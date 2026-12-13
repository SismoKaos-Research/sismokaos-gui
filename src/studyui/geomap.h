// The map the pages share: a recessive basemap (country outlines, graticule,
// the shipped fault layer, scale bar) under layers of earthquakes, reference
// dates, stations, zones and coverage discs. It pans with a drag, zooms with
// the wheel, fits its content on a double click, names what is under the
// pointer and reports a click on a marker.
//
// Identity is never carried by colour alone: every kind and every station
// state has its own glyph, and markers that matter are labelled. Labels are
// placed so that they do not cover each other or a marker; where there is no
// room beside the marker the label moves away and a leader line joins them.
#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QPolygonF>
#include <QStringList>
#include <QWidget>

#include <array>
#include <memory>
#include <vector>

#include "cbi/zones.h"

class QLabel;
class QPainter;

namespace skg {

class Theme;

struct GeoMarker {
  enum class Kind {
    Earthquake, // filled circle, sized by magnitude
    Reference,  // hollow diamond: a date with no earthquake
    Station,    // triangle, see State
    Dot,        // a small faint point (a station nobody chose yet)
  };
  enum class State {
    Used,      // filled
    Candidate, // hollow
    HasData,   // hollow with a filled core
    NoData,    // hollow, struck through
    Outside,   // filled in the warning colour, with "!"
  };
  Kind kind = Kind::Earthquake;
  State state = State::Used; // stations only
  QString id;                // reported on a click; empty: not clickable
  QString label;             // empty: not labelled
  QString tip;               // shown under the pointer (the label if empty)
  double lat = 0, lon = 0;
  double magnitude = 0; // earthquakes: the size
  QColor color;         // invalid: the text colour
  bool dim = false;     // context: grey, behind the rest
  bool strong = false;  // drawn last and labelled first
  // Detail: drawn only while the view is at most this wide (0: always), so
  // that an overview is not buried under, say, forty candidate stations.
  double showBelowKm = 0;
  bool hollow = false;  // earthquakes: a ring (e.g. one that is not covered)
};

struct GeoZone {
  double lat = 0, lon = 0, radiusKm = 0;
  QColor color;        // invalid: the text colour
  bool dotted = false; // context zones
  bool filled = true;
};

struct GeoTraces {
  std::vector<cbi::FaultZone::Segment> segments;
  QColor color;
};

// An image laid over a box of the map (a density layer): drawn over the
// basemap, under zones and markers. The image is north up, plate carree over
// the box; the map reprojects it. While one is shown with `fadeOthers`,
// stations are drawn faint and zones lose their fill.
struct GeoRaster {
  QImage image; // null: none
  double latMin = 0, latMax = 0, lonMin = 0, lonMax = 0;
  bool fadeOthers = true;
  bool isNull() const { return image.isNull(); }
};

struct GeoContent {
  GeoRaster raster;
  QList<GeoMarker> markers;
  QList<GeoZone> zones;
  // Discs drawn as one area (their union), e.g. what a set of stations
  // covers.
  QList<GeoZone> coverage;
  QColor coverageColor;
  QList<GeoTraces> traces; // e.g. the traces a fault zone is measured from
};

// One fault piece of the MTA Active Fault Map of Turkey, 2013 (MTA Diri Fay
// Haritası), as Analiz Merkezi's tools/veri_hazirla.py writes it to GeoJSON:
// LineStrings with the properties ad, segment, sinif, aktivite, kayma,
// deprem_tarihi, deprem_mag, duzlem, dogrultu, uzunluk_km. The file is not
// shipped (its licence is unclear): the user chooses it in the Settings.
struct MtaFault {
  // `sinif`: dyk, holosen, kuvaterner, anything else.
  enum class Activity { Rupture, Holocene, Quaternary, Other };
  Activity activity = Activity::Other;
  QString name, segment, activityText, slip, quakeDate, quakeMagnitude, plane,
      strike; // as written in the file (Turkish); empty when not given
  QString description; // `aciklama`
  QString reference;   // the `kaynakca` entry the feature points at
  bool trench = false; // `paleosismoloji`: a trench study was made
  double lengthKm = 0; // 0: not given
  std::vector<QPolygonF> lines; // x = longitude, y = latitude
  QRectF bounds;                // x = lon, y = lat
};

struct MtaFaultSet {
  QString path;
  std::vector<MtaFault> faults;
  // Simplified copies of every fault's lines for the wider views (Douglas-
  // Peucker at kMtaTolerance[l] degrees); level 0 is `lines` itself.
  static constexpr std::array<double, 4> kMtaTolerance{0.0, 0.002, 0.008, 0.03};
  std::array<std::vector<std::vector<QPolygonF>>, 4> levels;
  QRectF bounds;
};

// Reads an MTA fault file. Null, with the reason in `error` (translated),
// when it cannot be read or does not look like that map. The result is
// kept, by path, size and time, so maps and the Settings share one copy.
std::shared_ptr<const MtaFaultSet> loadMtaFaults(const QString &path,
                                                 QString *error = nullptr);

class GeoMap : public QWidget {
  Q_OBJECT
public:
  explicit GeoMap(Theme *theme, QWidget *parent = nullptr);

  // `refit` shows all of the new content; otherwise the view is kept once
  // the user has moved it.
  void setContent(const GeoContent &content, bool refit = false);
  const GeoContent &content() const { return content_; }
  // Shows everything that is not a faint dot (or, with `strongOnly`, the
  // strong markers and the zones that are not dotted).
  void fit(bool strongOnly = false);
  // The view: its centre and the kilometres its width spans.
  void setView(double lat, double lon, double widthKm);
  double widthKm() const;
  // Shown where the map has nothing to draw yet.
  void setPlaceholder(const QString &text);
  // The basemap's own layers: country outlines and the shipped fault layer
  // (both on by default). The fault credit is shown only with the faults.
  void setBaseLayers(bool countries, bool faults);
  bool countriesShown() const { return showCountries_; }
  bool faultsShown() const { return showFaults_; }
  // The provinces of Turkey (off by default): outlines, and their names
  // once the view is at most kProvinceNamesBelowKm wide.
  static constexpr double kProvinceNamesBelowKm = 1000.0;
  void setProvincesShown(bool on);
  bool provincesShown() const { return showProvinces_; }
  // The province names drawn the last time the basemap was drawn (tests).
  QStringList provinceNamesDrawn() const { return provinceNames_; }
  // Where the fault layer comes from: empty for the shipped EFSM20 layer, or
  // the path of an MTA Active Fault Map file (see MtaFault), drawn by
  // activity class, named under the pointer and described on a click. A
  // file that cannot be read leaves the EFSM20 layer, and the reason in
  // faultSourceError().
  void setFaultSource(const QString &mtaPath);
  QString faultSource() const { return mtaPath_; }
  bool mtaFaultsShown() const { return showFaults_ && mta_ != nullptr; }
  QString faultSourceError() const { return mtaError_; }
  // The attribution drawn for the fault layer shown (empty: none shown).
  QString faultCredit() const;
  // The MTA fault nearest to `px` within a few pixels, or null.
  const MtaFault *faultAt(const QPointF &px) const;
  // Its information as rich text (name, segment, activity, slip, last
  // earthquake, plane, strike, length).
  static QString faultInfo(const MtaFault &f);
  // The tooltip under the pointer: name, segment, activity, slip, length,
  // the last surface rupture (as Analiz Merkezi shows it).
  static QString faultTip(const MtaFault &f);
  // The information box a click on a fault opens (tests): its text, or
  // empty when closed.
  QString faultPopupText() const;
  void hideFaultPopup();

  QPointF toPx(double lat, double lon) const;
  QPointF toLatLon(const QPointF &px) const; // (lat, lon)
  // The id of the clickable marker under `px`, or empty.
  QString markerAt(const QPointF &px) const;
  // Where the labels were placed for the current size and view (tests).
  QList<QRectF> labelRects() const;
  // Where a marker is drawn (it may be moved off a marker it would hide).
  QPointF markerPx(int index) const;
  // Radius in pixels of an earthquake of this magnitude.
  static double quakeRadius(double magnitude);
  // The glyph of a marker, for legends.
  static void drawGlyph(QPainter &p, const GeoMarker &m, const QPointF &at,
                        double r, const Theme &theme);

  QSize minimumSizeHint() const override { return {260, 200}; }
  QSize sizeHint() const override { return {520, 380}; }

signals:
  void markerClicked(const QString &id);
  // A click on an MTA fault opened its information box.
  void faultClicked(const QString &name);

protected:
  void paintEvent(QPaintEvent *) override;
  void resizeEvent(QResizeEvent *) override;
  void mousePressEvent(QMouseEvent *) override;
  void mouseMoveEvent(QMouseEvent *) override;
  void mouseReleaseEvent(QMouseEvent *) override;
  void mouseDoubleClickEvent(QMouseEvent *) override;
  void wheelEvent(QWheelEvent *) override;
  void leaveEvent(QEvent *) override;
  bool event(QEvent *) override;
  // Drawn over the markers and their labels, under the scale bar and the
  // frame, clipped to the map: for a subclass that draws many points of its
  // own (the Map page's earthquakes) instead of markers.
  virtual void paintLayers(QPainter &) {}
  // A drag that moves the map is under way (a subclass that takes clicks
  // asks this before the release ends it).
  bool isPanning() const { return dragging_; }
  // A subclass that takes a click at `px` itself (its own points) returns
  // true, so that the click does not also open a fault's information.
  virtual bool claimsClick(const QPointF &) const { return false; }

private:
  struct Placed {
    QPointF at;     // where the glyph is drawn
    QPointF truth;  // where the place is
    double r = 0;   // glyph radius
    QRectF label;   // empty: no label drawn
    bool leader = false;
    bool hidden = false; // detail that the view is too wide for
  };
  void applyFit();
  void invalidate();
  const std::vector<Placed> &placed() const;
  void renderBase();
  int hit(const QPointF &px) const;
  QColor ink(const GeoMarker &m) const;
  // A raster is set over a box of some size (it fades the others).
  bool rasterShown() const;
  bool fading() const { return rasterShown() && content_.raster.fadeOthers; }
  void paintRaster(QPainter &p);
  void paintProvinces(QPainter &p, const QRectF &view, bool names);
  void paintMtaFaults(QPainter &p, const QRectF &view);
  void showFaultPopup(const MtaFault &f, const QPointF &at);

  Theme *theme_;
  GeoContent content_;
  QString placeholder_;
  // View: centre and scale.
  double lat0_ = 38.5, lon0_ = 35.5;
  double pxPerKm_ = 0.3;
  bool moved_ = false; // the user panned or zoomed
  bool showCountries_ = true, showFaults_ = true;
  bool fitStrong_ = false;
  QPixmap base_;
  bool baseDirty_ = true;
  // The raster, premultiplied, and scaled to its box in device pixels: the
  // projection is linear in latitude and longitude, so a pan only moves it
  // and a zoom rescales it once.
  QImage rasterSrc_;
  qint64 rasterSrcKey_ = 0;
  QImage rasterScaled_;
  mutable std::vector<Placed> placed_;
  mutable bool placedDirty_ = true;
  QPointF pressAt_;
  QPointF lastAt_;
  bool pressed_ = false, dragging_ = false;
  QString faultNote_;
  bool showProvinces_ = false;
  QStringList provinceNames_;
  QString mtaPath_, mtaError_;
  std::shared_ptr<const MtaFaultSet> mta_;
  // The MTA faults drawn once for this scale over the view and a margin
  // around it (they are many): a pan inside the margin only moves the
  // picture. `mtaCacheView_` is the lon/lat box it serves, `mtaCacheOrigin_`
  // its north-west corner (lon, lat).
  QImage mtaCache_;
  bool mtaCacheValid_ = false;
  QRectF mtaCacheView_;
  QPointF mtaCacheOrigin_;
  double mtaCachePxPerKm_ = 0, mtaCacheKx_ = 0;
  qreal mtaCacheDpr_ = 0;
  QLabel *faultPopup_ = nullptr;
};

// The key under a map: glyphs with their names, wrapped to the width.
class GeoLegend : public QWidget {
  Q_OBJECT
public:
  struct Entry {
    enum class Glyph { Marker, Zone, Fault, Coverage, Text };
    Glyph glyph = Glyph::Marker;
    GeoMarker marker; // for Glyph::Marker
    QColor color;
    QString text;
  };
  explicit GeoLegend(Theme *theme, QWidget *parent = nullptr);
  void setEntries(const QList<Entry> &entries);
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int w) const override;
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override { return {120, 20}; }

protected:
  void paintEvent(QPaintEvent *) override;

private:
  int lay(int width, QPainter *p) const;
  Theme *theme_;
  QList<Entry> entries_;
};

} // namespace skg
