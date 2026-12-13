#include "studyui/geomap.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QKeyEvent>
#include <QLabel>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QToolTip>
#include <QTransform>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <exception>
#include <numbers>
#include <utility>

#include "analysis/mapview.h"
#include "analysis/provinces.h"
#include "analysis/regionmap.h"
#include "core/theme.h"
#include "core/ui.h"

namespace skg {

namespace {

constexpr double kKmPerDegLat = 110.574;
constexpr double kKmPerDegLon = 111.320; // at the equator
constexpr double kMinWidthKm = 8.0;
constexpr double kMaxWidthKm = 9000.0;

double cosDeg(double deg) { return std::cos(deg * std::numbers::pi / 180.0); }

QColor mix(const QColor &a, const QColor &b, double t) {
  return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                          float(a.greenF() + (b.greenF() - a.greenF()) * t),
                          float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

QString degLabel(double v, double step, bool lon) {
  const int dec = step < 0.1 ? 2 : step < 1 ? 1 : 0;
  const QString hemi = lon ? (v < 0 ? QStringLiteral("W") : QStringLiteral("E"))
                           : (v < 0 ? QStringLiteral("S") : QStringLiteral("N"));
  return QStringLiteral("%1°%2").arg(std::abs(v), 0, 'f', dec).arg(hemi);
}

double markerRadius(const GeoMarker &m) {
  switch (m.kind) {
  case GeoMarker::Kind::Earthquake:
    return GeoMap::quakeRadius(m.magnitude);
  case GeoMarker::Kind::Reference:
    return 7.0;
  case GeoMarker::Kind::Station:
    return 6.5;
  case GeoMarker::Kind::Dot:
    return 2.2;
  }
  return 5.0;
}

QPolygonF triangle(const QPointF &q, double r) {
  return QPolygonF({q + QPointF(0, -r * 1.08), q + QPointF(r, r * 0.77),
                    q + QPointF(-r, r * 0.77)});
}

// ---- the MTA fault file ----

QString propText(const QJsonObject &o, const char *key) {
  const QJsonValue v = o.value(QLatin1String(key));
  if (v.isString())
    return v.toString().trimmed();
  if (v.isDouble())
    return QString::number(v.toDouble(), 'g', 10);
  return {};
}

QPolygonF lineFrom(const QJsonArray &coords) {
  QPolygonF line;
  line.reserve(coords.size());
  for (const QJsonValue &v : coords) {
    const QJsonArray c = v.toArray();
    if (c.size() >= 2 && c.at(0).isDouble() && c.at(1).isDouble())
      line << QPointF(c.at(0).toDouble(), c.at(1).toDouble());
  }
  return line;
}

double segmentDistance(const QPointF &p, const QPointF &a, const QPointF &b) {
  const QPointF d = b - a;
  const double len2 = d.x() * d.x() + d.y() * d.y();
  double t = 0;
  if (len2 > 0)
    t = std::clamp(((p.x() - a.x()) * d.x() + (p.y() - a.y()) * d.y()) / len2,
                   0.0, 1.0);
  return QLineF(p, a + d * t).length();
}

// Douglas-Peucker, iterative; the ends are always kept.
QPolygonF simplified(const QPolygonF &in, double tol) {
  const qsizetype n = in.size();
  if (tol <= 0 || n <= 2)
    return in;
  std::vector<char> keep(static_cast<size_t>(n), 0);
  keep.front() = keep.back() = 1;
  std::vector<std::pair<qsizetype, qsizetype>> stack{{0, n - 1}};
  while (!stack.empty()) {
    const auto [a, b] = stack.back();
    stack.pop_back();
    double worst = 0;
    qsizetype at = -1;
    for (qsizetype i = a + 1; i < b; ++i) {
      const double d = segmentDistance(in[i], in[a], in[b]);
      if (d > worst) {
        worst = d;
        at = i;
      }
    }
    if (at >= 0 && worst > tol) {
      keep[static_cast<size_t>(at)] = 1;
      stack.push_back({a, at});
      stack.push_back({at, b});
    }
  }
  QPolygonF out;
  for (qsizetype i = 0; i < n; ++i)
    if (keep[static_cast<size_t>(i)])
      out << in[i];
  return out;
}

MtaFault::Activity activityOf(const QString &cls, const QString &text) {
  const QString c = cls.toLower();
  if (c == QLatin1String("dyk"))
    return MtaFault::Activity::Rupture;
  if (c == QLatin1String("holosen"))
    return MtaFault::Activity::Holocene;
  if (c == QLatin1String("kuvaterner"))
    return MtaFault::Activity::Quaternary;
  if (!c.isEmpty())
    return MtaFault::Activity::Other;
  // No class: from the activity text, as veri_hazirla.py would have put it.
  const QString t = text.toLower();
  if (t.contains(QStringLiteral("kırığı")))
    return MtaFault::Activity::Rupture;
  if (t.startsWith(QStringLiteral("holosen")))
    return MtaFault::Activity::Holocene;
  if (t == QStringLiteral("kuvaterner"))
    return MtaFault::Activity::Quaternary;
  return MtaFault::Activity::Other;
}

// Each class its own line, not only its own colour: surface ruptures thick,
// Holocene faults solid, Quaternary dashed, the rest dotted.
QPen mtaPen(MtaFault::Activity a) {
  QPen pen;
  pen.setCosmetic(true);
  pen.setCapStyle(Qt::RoundCap);
  pen.setJoinStyle(Qt::RoundJoin);
  switch (a) {
  case MtaFault::Activity::Rupture:
    pen.setColor(QColor(0xB2, 0x18, 0x2B));
    pen.setWidthF(2.4);
    break;
  case MtaFault::Activity::Holocene:
    pen.setColor(QColor(0xD6, 0x4F, 0x3A));
    pen.setWidthF(1.5);
    break;
  case MtaFault::Activity::Quaternary:
    pen.setColor(QColor(0xC9, 0x7A, 0x28));
    pen.setWidthF(1.3);
    pen.setCapStyle(Qt::FlatCap);
    pen.setDashPattern({4.0, 2.5});
    break;
  case MtaFault::Activity::Other:
    pen.setColor(QColor(0x9A, 0x7B, 0x5C));
    pen.setWidthF(1.2);
    pen.setDashPattern({0.5, 2.5});
    break;
  }
  return pen;
}

// toPx() as a transform of (lon, lat): the projection is linear in both.
QTransform lonLatTransform(double lat0, double lon0, double pxPerKm, int w,
                           int h) {
  const double sx = kKmPerDegLon * cosDeg(lat0) * pxPerKm;
  const double sy = kKmPerDegLat * pxPerKm;
  return QTransform(sx, 0, 0, -sy, w / 2.0 - lon0 * sx, h / 2.0 + lat0 * sy);
}

bool overlaps(const QRectF &b, const QRectF &view) {
  // Not QRectF::intersects(): a north-south or east-west line has an empty
  // box.
  return b.right() >= view.left() && b.left() <= view.right() &&
         b.bottom() >= view.top() && b.top() <= view.bottom();
}

} // namespace

std::shared_ptr<const MtaFaultSet> loadMtaFaults(const QString &path,
                                                 QString *error) {
  struct Cached {
    QString path;
    qint64 size = -1;
    QDateTime modified;
    std::shared_ptr<const MtaFaultSet> set;
  };
  static Cached cache;
  const auto fail = [error](const QString &why) {
    if (error)
      *error = why;
    return std::shared_ptr<const MtaFaultSet>();
  };
  if (error)
    error->clear();
  if (path.trimmed().isEmpty())
    return fail(GeoMap::tr("No file is chosen."));
  const QFileInfo info(path.trimmed());
  const QString shown = QDir::toNativeSeparators(info.filePath());
  if (!info.exists())
    return fail(GeoMap::tr("%1 does not exist.").arg(shown));
  if (!info.isFile())
    return fail(GeoMap::tr("%1 is not a file.").arg(shown));
  if (cache.set && cache.path == info.absoluteFilePath() &&
      cache.size == info.size() && cache.modified == info.lastModified())
    return cache.set;
  constexpr qint64 kMaxBytes = qint64(400) * 1024 * 1024;
  if (info.size() > kMaxBytes)
    return fail(GeoMap::tr("%1 is too large (%2 MB) to be the MTA fault map.")
                    .arg(shown)
                    .arg(info.size() / (1024 * 1024)));
  QFile f(info.absoluteFilePath());
  if (!f.open(QIODevice::ReadOnly))
    return fail(GeoMap::tr("%1 could not be opened: %2")
                    .arg(shown, f.errorString()));
  QJsonParseError pe;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
  if (pe.error != QJsonParseError::NoError)
    return fail(GeoMap::tr("%1 is not a GeoJSON file: %2 (at byte %3).")
                    .arg(shown, pe.errorString())
                    .arg(pe.offset));
  const QJsonObject root = doc.object();
  const QJsonValue features = root.value(QLatin1String("features"));
  if (root.value(QLatin1String("type")).toString() !=
          QLatin1String("FeatureCollection") ||
      !features.isArray())
    return fail(GeoMap::tr("%1 is not a GeoJSON collection of features.")
                    .arg(shown));
  auto set = std::make_shared<MtaFaultSet>();
  set->path = info.absoluteFilePath();
  // The references, which a feature names by its 1-based number.
  QStringList references;
  for (const QJsonValue &r : root.value(QLatin1String("kaynakca")).toArray())
    references << r.toString();
  for (const QJsonValue &fv : features.toArray()) {
    const QJsonObject feature = fv.toObject();
    const QJsonObject props =
        feature.value(QLatin1String("properties")).toObject();
    const QString cls = propText(props, "sinif");
    const QString activity = propText(props, "aktivite");
    if (cls.isEmpty() && activity.isEmpty())
      continue; // not a feature of the MTA map
    const QJsonObject geom = feature.value(QLatin1String("geometry")).toObject();
    const QString type = geom.value(QLatin1String("type")).toString();
    const QJsonArray coords = geom.value(QLatin1String("coordinates")).toArray();
    MtaFault fault;
    if (type == QLatin1String("LineString")) {
      QPolygonF line = lineFrom(coords);
      if (line.size() >= 2)
        fault.lines.push_back(std::move(line));
    } else if (type == QLatin1String("MultiLineString")) {
      for (const QJsonValue &part : coords) {
        QPolygonF line = lineFrom(part.toArray());
        if (line.size() >= 2)
          fault.lines.push_back(std::move(line));
      }
    }
    if (fault.lines.empty())
      continue;
    fault.activity = activityOf(cls, activity);
    fault.name = propText(props, "ad");
    fault.segment = propText(props, "segment");
    fault.activityText = activity;
    fault.slip = propText(props, "kayma");
    fault.quakeDate = propText(props, "deprem_tarihi");
    fault.quakeMagnitude = propText(props, "deprem_mag");
    fault.plane = propText(props, "duzlem");
    fault.strike = propText(props, "dogrultu");
    fault.description = propText(props, "aciklama");
    {
      const QJsonValue p = props.value(QLatin1String("paleosismoloji"));
      fault.trench = p.isBool() ? p.toBool()
                                : (p.isDouble() ? p.toDouble() != 0
                                                : !propText(props, "paleosismoloji").isEmpty());
      const int k = props.value(QLatin1String("kaynakca")).toInt();
      if (k >= 1 && k <= references.size())
        fault.reference = references[k - 1];
    }
    bool ok = false;
    const double km = propText(props, "uzunluk_km").toDouble(&ok);
    fault.lengthKm = ok && km > 0 ? km : 0;
    // QRectF::operator| drops an empty box (a straight north-south piece).
    double fw = 1e9, fe = -1e9, fs = 1e9, fn = -1e9;
    for (const QPolygonF &l : fault.lines)
      for (const QPointF &q : l) {
        fw = std::min(fw, q.x());
        fe = std::max(fe, q.x());
        fs = std::min(fs, q.y());
        fn = std::max(fn, q.y());
      }
    fault.bounds = QRectF(QPointF(fw, fs), QPointF(fe, fn));
    set->faults.push_back(std::move(fault));
  }
  if (set->faults.empty())
    return fail(GeoMap::tr("%1 has no fault lines with the properties of the "
                           "MTA Active Fault Map (sinif, aktivite): it is "
                           "another map, or not in the format Analiz "
                           "Merkezi's tools write.")
                    .arg(shown));
  double w = 1e9, e = -1e9, s = 1e9, n = -1e9;
  for (const MtaFault &fault : set->faults) {
    w = std::min(w, fault.bounds.left());
    e = std::max(e, fault.bounds.right());
    s = std::min(s, fault.bounds.top());
    n = std::max(n, fault.bounds.bottom());
  }
  set->bounds = QRectF(QPointF(w, s), QPointF(e, n));
  for (size_t l = 1; l < MtaFaultSet::kMtaTolerance.size(); ++l) {
    auto &level = set->levels[l];
    level.reserve(set->faults.size());
    for (const MtaFault &fault : set->faults) {
      std::vector<QPolygonF> lines;
      lines.reserve(fault.lines.size());
      for (const QPolygonF &line : fault.lines)
        lines.push_back(simplified(line, MtaFaultSet::kMtaTolerance[l]));
      level.push_back(std::move(lines));
    }
  }
  cache = {info.absoluteFilePath(), info.size(), info.lastModified(), set};
  return set;
}

double GeoMap::quakeRadius(double magnitude) {
  if (!(magnitude > 0)) // also NaN
    return 6.0;
  return std::clamp(4.0 + (magnitude - 4.0) * 3.2, 4.0, 17.0);
}

void GeoMap::drawGlyph(QPainter &p, const GeoMarker &m, const QPointF &at,
                       double r, const Theme &theme) {
  const QColor halo = theme.color(QStringLiteral("surface2"));
  const QColor muted = theme.color(QStringLiteral("muted"));
  QColor ink = m.color.isValid() ? m.color : theme.color(QStringLiteral("text"));
  if (m.dim) {
    ink = muted;
    ink.setAlphaF(0.75f);
  }
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  switch (m.kind) {
  case GeoMarker::Kind::Earthquake:
    if (m.hollow) {
      p.setPen(QPen(halo, 3.6));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(at, r, r);
      p.setPen(QPen(ink, 1.5));
      p.drawEllipse(at, r, r);
    } else {
      p.setPen(QPen(halo, 2));
      p.setBrush(ink);
      p.drawEllipse(at, r, r);
    }
    break;
  case GeoMarker::Kind::Reference: {
    const QPolygonF d({at + QPointF(0, -r), at + QPointF(r, 0),
                       at + QPointF(0, r), at + QPointF(-r, 0)});
    p.setPen(QPen(halo, 4.5, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
    p.setBrush(halo);
    p.drawPolygon(d);
    p.setPen(QPen(ink, 2.2, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
    p.drawPolygon(d);
    break;
  }
  case GeoMarker::Kind::Station: {
    const QPolygonF t = triangle(at, r);
    p.setPen(QPen(halo, 3.5, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
    p.setBrush(halo);
    p.drawPolygon(t);
    switch (m.state) {
    case GeoMarker::State::Used:
      p.setPen(Qt::NoPen);
      p.setBrush(ink);
      p.drawPolygon(t);
      break;
    case GeoMarker::State::Candidate:
      p.setPen(QPen(ink, 1.4, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
      p.setBrush(halo);
      p.drawPolygon(t);
      break;
    case GeoMarker::State::HasData:
      p.setPen(QPen(ink, 1.4, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
      p.setBrush(halo);
      p.drawPolygon(t);
      p.setPen(Qt::NoPen);
      p.setBrush(ink);
      p.drawPolygon(triangle(at + QPointF(0, r * 0.12), r * 0.45));
      break;
    case GeoMarker::State::NoData:
      p.setPen(QPen(ink, 1.3, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
      p.setBrush(halo);
      p.drawPolygon(t);
      p.setPen(QPen(ink, 1.5, Qt::SolidLine, Qt::RoundCap));
      p.drawLine(at + QPointF(-r * 1.1, r * 0.95),
                 at + QPointF(r * 1.1, -r * 0.95));
      break;
    case GeoMarker::State::Outside: {
      const QColor text = theme.color(QStringLiteral("text"));
      p.setPen(QPen(m.dim ? ink : text, 1.3, Qt::SolidLine, Qt::SquareCap,
                    Qt::MiterJoin));
      p.setBrush(theme.statusColor(QStringLiteral("warning")));
      p.drawPolygon(t);
      p.setPen(QPen(QColor(QStringLiteral("#1B2430")), 1.6, Qt::SolidLine,
                    Qt::RoundCap));
      p.drawLine(at + QPointF(0, -r * 0.35), at + QPointF(0, r * 0.2));
      p.drawPoint(at + QPointF(0, r * 0.52));
      break;
    }
    }
    break;
  }
  case GeoMarker::Kind::Dot: {
    QColor c = m.color.isValid() ? m.color : muted;
    c.setAlphaF(0.6f);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(at, r, r);
    break;
  }
  }
  p.restore();
}

GeoMap::GeoMap(Theme *theme, QWidget *parent) : QWidget(parent), theme_(theme) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setMouseTracking(true);
  setFocusPolicy(Qt::ClickFocus);
  connect(theme_, &Theme::changed, this, [this] {
    invalidate();
    update();
  });
  setView(39.0, 35.5, 1900.0);
  moved_ = false;
}

void GeoMap::invalidate() {
  baseDirty_ = true;
  placedDirty_ = true;
}

void GeoMap::setContent(const GeoContent &content, bool refit) {
  content_ = content;
  if (refit)
    moved_ = false;
  if (!moved_)
    applyFit();
  invalidate();
  update();
}

void GeoMap::setPlaceholder(const QString &text) {
  placeholder_ = text;
  update();
}

void GeoMap::setBaseLayers(bool countries, bool faults) {
  if (countries == showCountries_ && faults == showFaults_)
    return;
  showCountries_ = countries;
  showFaults_ = faults;
  if (!faults)
    hideFaultPopup();
  invalidate();
  update();
}

void GeoMap::setProvincesShown(bool on) {
  if (on == showProvinces_)
    return;
  showProvinces_ = on;
  invalidate();
  update();
}

void GeoMap::setFaultSource(const QString &mtaPath) {
  const QString path = mtaPath.trimmed();
  QString error;
  std::shared_ptr<const MtaFaultSet> set;
  if (!path.isEmpty())
    set = loadMtaFaults(path, &error);
  if (path == mtaPath_ && set == mta_ && error == mtaError_)
    return;
  hideFaultPopup();
  mtaPath_ = path;
  mta_ = std::move(set);
  mtaCacheValid_ = false;
  mtaCache_ = QImage();
  mtaError_ = error;
  invalidate();
  update();
}

QString GeoMap::faultCredit() const {
  if (!showFaults_)
    return {};
  if (mta_)
    return tr("Faults: %1").arg(QStringLiteral("MTA Diri Fay Haritası 2013"));
  if (!faultNote_.isEmpty())
    return tr("The fault layer is missing; hover for details");
  const QString efsm = tr("Fault sources: EFSM20 (hazard model), CC BY 4.0");
  if (!mtaError_.isEmpty())
    return efsm + QStringLiteral(" · ") +
           tr("the MTA fault file could not be read, hover for details");
  return efsm;
}

const MtaFault *GeoMap::faultAt(const QPointF &px) const {
  if (!mtaFaultsShown())
    return nullptr;
  constexpr double kReach = 6.0; // pixels
  const QPointF ll = toLatLon(px);
  const double dLat = kReach / (kKmPerDegLat * pxPerKm_);
  const double dLon =
      kReach / (kKmPerDegLon * std::max(0.05, cosDeg(lat0_)) * pxPerKm_);
  const QRectF near(QPointF(ll.y() - dLon, ll.x() - dLat),
                    QPointF(ll.y() + dLon, ll.x() + dLat));
  const MtaFault *best = nullptr;
  double bestD = kReach;
  for (const MtaFault &f : mta_->faults) {
    if (!overlaps(f.bounds, near))
      continue;
    for (const QPolygonF &line : f.lines)
      for (qsizetype i = 0; i + 1 < line.size(); ++i) {
        const double d =
            segmentDistance(px, toPx(line[i].y(), line[i].x()),
                            toPx(line[i + 1].y(), line[i + 1].x()));
        if (d <= bestD) {
          bestD = d;
          best = &f;
        }
      }
  }
  return best;
}

QString GeoMap::faultInfo(const MtaFault &f) {
  const auto esc = [](const QString &t) { return t.toHtmlEscaped(); };
  QString html = QStringLiteral("<b>%1</b>").arg(
      esc(f.name.isEmpty() ? tr("Unnamed fault") : f.name));
  if (!f.segment.isEmpty())
    html += QStringLiteral("<br>%1").arg(esc(f.segment));
  QString rows;
  const auto row = [&](const QString &label, const QString &value) {
    if (!value.isEmpty())
      rows += QStringLiteral("<tr><td style=\"padding-right:8px\"><i>%1</i>"
                             "</td><td>%2</td></tr>")
                  .arg(esc(label), esc(value));
  };
  row(tr("Activity"), f.activityText.isEmpty() ? QStringLiteral("—")
                                               : f.activityText);
  row(tr("Slip"), f.slip);
  row(tr("Fault plane"), f.plane);
  row(tr("Strike"), f.strike);
  if (f.lengthKm > 0)
    row(tr("Length"),
        tr("%1 km").arg(f.lengthKm, 0, 'f', std::fmod(f.lengthKm, 1.0) ? 1 : 0));
  QString quake = f.quakeDate;
  if (!f.quakeMagnitude.isEmpty())
    quake += (quake.isEmpty() ? QString() : QStringLiteral(" · ")) +
             QStringLiteral("M ") + f.quakeMagnitude;
  row(tr("Surface rupture"), quake);
  if (f.trench)
    row(tr("Palaeoseismology"), tr("A trench study was made"));
  row(tr("Note"), f.description);
  html += QStringLiteral("<table cellspacing=\"0\" style=\"margin-top:4px\">%1"
                         "</table>").arg(rows);
  if (!f.reference.isEmpty())
    html += QStringLiteral("<br><small>%1: %2</small>")
                .arg(esc(tr("Reference")), esc(f.reference));
  html += QStringLiteral("<br><small>%1</small>")
              .arg(esc(QStringLiteral("MTA Diri Fay Haritası (2013)")));
  return html;
}

QString GeoMap::faultTip(const MtaFault &f) {
  const auto esc = [](const QString &t) { return t.toHtmlEscaped(); };
  QString html = QStringLiteral("<b>%1</b>").arg(
      esc(f.name.isEmpty() ? tr("Unnamed fault") : f.name));
  if (f.name.isEmpty())
    html += QStringLiteral(" <span style=\"color:gray\">%1</span>")
                .arg(esc(tr("(no name on the MTA map)")));
  if (!f.segment.isEmpty())
    html += QStringLiteral(" · ") + esc(f.segment);
  QStringList line;
  if (!f.activityText.isEmpty())
    line << f.activityText;
  if (!f.slip.isEmpty())
    line << f.slip;
  if (f.lengthKm > 0)
    line << tr("%1 km").arg(f.lengthKm, 0, 'f', 0);
  if (!line.isEmpty())
    html += QStringLiteral("<br>") + esc(line.join(QStringLiteral(" · ")));
  if (!f.quakeMagnitude.isEmpty())
    html += QStringLiteral("<br>") +
            esc(tr("Last surface rupture: %1 · M %2")
                    .arg(f.quakeDate, f.quakeMagnitude));
  html += QStringLiteral("<br><span style=\"color:gray\">%1</span>")
              .arg(esc(tr("Click for the details.")));
  return html;
}

QString GeoMap::faultPopupText() const {
  return faultPopup_ && faultPopup_->isVisible() ? faultPopup_->text()
                                                  : QString();
}

void GeoMap::hideFaultPopup() {
  if (faultPopup_)
    faultPopup_->hide();
}

void GeoMap::showFaultPopup(const MtaFault &f, const QPointF &at) {
  if (!faultPopup_) {
    faultPopup_ = new QLabel(this);
    faultPopup_->setObjectName(QStringLiteral("faultInfo"));
    faultPopup_->setTextFormat(Qt::RichText);
    faultPopup_->setWordWrap(true);
    faultPopup_->setMargin(8);
    faultPopup_->setFrameShape(QFrame::Box);
    faultPopup_->setAutoFillBackground(true);
    faultPopup_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  }
  QPalette pal = faultPopup_->palette();
  pal.setColor(QPalette::Window, theme_->color(QStringLiteral("surface")));
  pal.setColor(QPalette::WindowText, theme_->color(QStringLiteral("text")));
  pal.setColor(QPalette::Text, theme_->color(QStringLiteral("text")));
  faultPopup_->setPalette(pal);
  faultPopup_->setText(faultInfo(f));
  faultPopup_->setFixedWidth(std::min(300, std::max(160, width() - 16)));
  faultPopup_->adjustSize();
  const QSize sz = faultPopup_->size();
  // Beside the click, on the side with room, inside the map.
  double x = at.x() + 14, y = at.y() + 14;
  if (x + sz.width() > width() - 6)
    x = at.x() - 14 - sz.width();
  if (y + sz.height() > height() - 6)
    y = at.y() - 14 - sz.height();
  x = std::clamp(x, 6.0, std::max(6.0, width() - 6.0 - sz.width()));
  y = std::clamp(y, 6.0, std::max(6.0, height() - 6.0 - sz.height()));
  faultPopup_->move(int(x), int(y));
  faultPopup_->show();
  faultPopup_->raise();
}

// The provinces' outlines (and names): over the land, under the faults.
void GeoMap::paintProvinces(QPainter &p, const QRectF &view, bool names) {
  const auto &all = analysis::provinces();
  if (all.empty())
    return;
  const auto col = [this](const char *t) {
    return theme_->color(QLatin1String(t));
  };
  if (!names) {
    p.save();
    p.setTransform(lonLatTransform(lat0_, lon0_, pxPerKm_, width(), height()),
                   true);
    QColor c = mix(col("border"), col("text"), 0.35);
    c.setAlphaF(0.75f);
    QPen pen(c, 0.8);
    pen.setCosmetic(true);
    pen.setDashPattern({5.0, 2.5});
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    for (const analysis::Province &pr : all) {
      if (!overlaps(pr.bounds, view))
        continue;
      for (const QPolygonF &ring : pr.rings)
        p.drawPolygon(ring);
    }
    p.restore();
    return;
  }
  if (widthKm() > kProvinceNamesBelowKm)
    return;
  // The largest first, so that a crowded view names the large ones.
  static const std::vector<size_t> order = [&all] {
    std::vector<size_t> o(all.size());
    for (size_t i = 0; i < o.size(); ++i)
      o[i] = i;
    std::stable_sort(o.begin(), o.end(), [&all](size_t a, size_t b) {
      return all[a].bounds.width() * all[a].bounds.height() >
             all[b].bounds.width() * all[b].bounds.height();
    });
    return o;
  }();
  QFont f = font();
  f.setPointSizeF(f.pointSizeF() * 0.82);
  f.setLetterSpacing(QFont::PercentageSpacing, 104);
  const QFontMetricsF fm(f);
  const QRectF inside = QRectF(rect()).adjusted(4, 26, -4, -30);
  std::vector<QRectF> taken;
  QColor halo = col("surface2");
  halo.setAlphaF(0.85f);
  const QColor ink = mix(col("muted"), col("text"), 0.35);
  p.save();
  p.setFont(f);
  for (size_t i : order) {
    const analysis::Province &pr = all[i];
    const QPointF at = toPx(pr.labelAt.y(), pr.labelAt.x());
    const double w = fm.horizontalAdvance(pr.name);
    const QRectF box(at.x() - w / 2, at.y() - fm.height() / 2, w, fm.height());
    if (!inside.contains(box))
      continue;
    const QRectF pad = box.adjusted(-4, -2, 4, 2);
    if (std::any_of(taken.begin(), taken.end(),
                    [&pad](const QRectF &o) { return o.intersects(pad); }))
      continue;
    taken.push_back(pad);
    QPainterPath text;
    text.addText(box.left(), box.top() + fm.ascent(), f, pr.name);
    p.setPen(QPen(halo, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(text);
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.drawPath(text);
    provinceNames_ << pr.name;
  }
  p.restore();
}

// The MTA faults, by activity class, from the copy simplified to about a
// pixel at this zoom. Drawn into a picture of the view and a margin around
// it, at this scale; a pan within the margin draws that picture again.
void GeoMap::paintMtaFaults(QPainter &p, const QRectF &view) {
  if (!mta_)
    return;
  const qreal dpr = devicePixelRatioF();
  const double kx = kKmPerDegLon * std::max(0.05, cosDeg(lat0_)) * pxPerKm_;
  const double ky = kKmPerDegLat * pxPerKm_;
  // A pan north or south changes the east-west scale a little (cos lat):
  // the picture is kept while that moves its far edge by under half a pixel.
  const bool reuse =
      mtaCacheValid_ && mtaCachePxPerKm_ == pxPerKm_ && mtaCacheDpr_ == dpr &&
      mtaCacheView_.contains(view) &&
      std::abs(kx / mtaCacheKx_ - 1.0) * mtaCacheView_.width() * kx < 0.5;
  if (!reuse) {
    mtaCacheValid_ = true;
    mtaCachePxPerKm_ = pxPerKm_;
    mtaCacheKx_ = kx;
    mtaCacheDpr_ = dpr;
    const double mx = view.width() * 0.3, my = view.height() * 0.3;
    mtaCacheView_ = view.adjusted(-mx, -my, mx, my);
    const QRectF data = mta_->bounds.adjusted(-0.01, -0.01, 0.01, 0.01);
    const QRectF region(
        QPointF(std::max(mtaCacheView_.left(), data.left()),
                std::max(mtaCacheView_.top(), data.top())),
        QPointF(std::min(mtaCacheView_.right(), data.right()),
                std::min(mtaCacheView_.bottom(), data.bottom())));
    mtaCache_ = QImage();
    if (region.width() > 0 && region.height() > 0) {
      mtaCacheOrigin_ = QPointF(region.left(), region.bottom());
      const QSize dev(std::max(1, int(std::ceil(region.width() * kx * dpr))),
                      std::max(1, int(std::ceil(region.height() * ky * dpr))));
      mtaCache_ = QImage(dev, QImage::Format_ARGB32_Premultiplied);
      mtaCache_.setDevicePixelRatio(dpr);
      mtaCache_.fill(Qt::transparent);
      const double degPerPx = 1.0 / kx;
      size_t level = 0;
      for (size_t l = 1; l < MtaFaultSet::kMtaTolerance.size(); ++l)
        if (MtaFaultSet::kMtaTolerance[l] <= 0.8 * degPerPx)
          level = l;
      const auto &faults = mta_->faults;
      QPainter q(&mtaCache_);
      q.setRenderHint(QPainter::Antialiasing);
      q.setTransform(QTransform(kx, 0, 0, -ky, -region.left() * kx,
                                region.bottom() * ky));
      q.setBrush(Qt::NoBrush);
      // The least certain first, the surface ruptures on top.
      for (MtaFault::Activity a :
           {MtaFault::Activity::Other, MtaFault::Activity::Quaternary,
            MtaFault::Activity::Holocene, MtaFault::Activity::Rupture}) {
        q.setPen(mtaPen(a));
        for (size_t i = 0; i < faults.size(); ++i) {
          const MtaFault &f = faults[i];
          if (f.activity != a || !overlaps(f.bounds, region))
            continue;
          const auto &lines = level == 0 ? f.lines : mta_->levels[level][i];
          for (const QPolygonF &line : lines)
            q.drawPolyline(line);
        }
      }
    }
  }
  if (!mtaCache_.isNull())
    p.drawImage(toPx(mtaCacheOrigin_.y(), mtaCacheOrigin_.x()), mtaCache_);
}

void GeoMap::fit(bool strongOnly) {
  fitStrong_ = strongOnly;
  moved_ = false;
  applyFit();
  invalidate();
  update();
}

void GeoMap::setView(double lat, double lon, double widthKm) {
  lat0_ = std::clamp(lat, -85.0, 85.0);
  lon0_ = lon;
  const double w = std::max(1, width());
  pxPerKm_ = w / std::clamp(widthKm, kMinWidthKm, kMaxWidthKm);
  moved_ = true;
  invalidate();
  update();
}

double GeoMap::widthKm() const { return std::max(1, width()) / pxPerKm_; }

void GeoMap::applyFit() {
  double minLat = 1e9, maxLat = -1e9, minLon = 1e9, maxLon = -1e9;
  const auto grow = [&](double lat, double lon, double km) {
    const double dLat = km / kKmPerDegLat;
    const double dLon = km / (kKmPerDegLon * std::max(0.2, cosDeg(lat)));
    minLat = std::min(minLat, lat - dLat);
    maxLat = std::max(maxLat, lat + dLat);
    minLon = std::min(minLon, lon - dLon);
    maxLon = std::max(maxLon, lon + dLon);
  };
  bool anyStrong = false;
  for (const GeoMarker &m : content_.markers)
    anyStrong = anyStrong || m.strong;
  const bool strong = fitStrong_ && anyStrong;
  for (const GeoMarker &m : content_.markers) {
    if (m.kind == GeoMarker::Kind::Dot)
      continue;
    if (strong && !m.strong)
      continue;
    grow(m.lat, m.lon, 0);
  }
  for (const GeoZone &z : content_.zones)
    if (!strong || !z.dotted)
      grow(z.lat, z.lon, z.radiusKm);
  for (const GeoZone &z : content_.coverage)
    grow(z.lat, z.lon, z.radiusKm);
  if (rasterShown() && !strong) {
    const GeoRaster &g = content_.raster;
    grow(g.latMin, g.lonMin, 0);
    grow(g.latMax, g.lonMax, 0);
  }
  if (minLat > maxLat) {
    // Nothing to show yet: Turkey and its neighbours.
    lat0_ = 39.0;
    lon0_ = 35.5;
    pxPerKm_ = std::max(1, width()) / 1900.0;
    return;
  }
  lat0_ = (minLat + maxLat) / 2;
  lon0_ = (minLon + maxLon) / 2;
  const double wKm =
      std::max(40.0, (maxLon - minLon) * kKmPerDegLon * cosDeg(lat0_));
  const double hKm = std::max(40.0, (maxLat - minLat) * kKmPerDegLat);
  const double w = std::max(1, width()), h = std::max(1, height());
  // Room for the labels beside the outermost markers.
  pxPerKm_ = std::min((w - 110) / wKm, (h - 70) / hKm);
  if (!(pxPerKm_ > 0))
    pxPerKm_ = std::min(w / wKm, h / hKm) * 0.7;
  pxPerKm_ = std::clamp(pxPerKm_, w / kMaxWidthKm, w / kMinWidthKm);
}

QPointF GeoMap::toPx(double lat, double lon) const {
  const double kx = kKmPerDegLon * cosDeg(lat0_);
  return {width() / 2.0 + (lon - lon0_) * kx * pxPerKm_,
          height() / 2.0 - (lat - lat0_) * kKmPerDegLat * pxPerKm_};
}

QPointF GeoMap::toLatLon(const QPointF &px) const {
  const double kx = kKmPerDegLon * cosDeg(lat0_);
  return {lat0_ - (px.y() - height() / 2.0) / (kKmPerDegLat * pxPerKm_),
          lon0_ + (px.x() - width() / 2.0) / (kx * pxPerKm_)};
}

QColor GeoMap::ink(const GeoMarker &m) const {
  if (m.dim)
    return theme_->color(QStringLiteral("muted"));
  return m.color.isValid() ? m.color : theme_->color(QStringLiteral("text"));
}

// Where every marker and label goes. Markers of cases that would hide each
// other are moved apart; labels take the first free place around their
// marker, nearest first.
const std::vector<GeoMap::Placed> &GeoMap::placed() const {
  if (!placedDirty_)
    return placed_;
  placedDirty_ = false;
  const int n = int(content_.markers.size());
  placed_.assign(static_cast<size_t>(n), Placed{});
  const QRectF bounds = QRectF(rect()).adjusted(4, 4, -4, -4);
  const QRectF seen = QRectF(rect()).adjusted(-30, -30, 30, 30);

  std::vector<int> order; // strong, then plain, then dim
  for (int pass = 0; pass < 3; ++pass)
    for (int i = 0; i < n; ++i) {
      const GeoMarker &m = content_.markers[i];
      const int cls = m.strong ? 0 : m.dim ? 2 : 1;
      if (cls == pass)
        order.push_back(i);
    }

  std::vector<int> fixedCases;
  for (int i : order) {
    const GeoMarker &m = content_.markers[i];
    Placed &pl = placed_[static_cast<size_t>(i)];
    pl.truth = pl.at = toPx(m.lat, m.lon);
    pl.r = markerRadius(m);
    pl.hidden = m.showBelowKm > 0 && widthKm() > m.showBelowKm;
    if (pl.hidden)
      continue;
    // Only markers that stand for something named (a case) are moved off
    // each other; the anonymous earthquakes of a catalog stay where they
    // are, however many there are.
    const bool isCase = (m.kind == GeoMarker::Kind::Earthquake ||
                         m.kind == GeoMarker::Kind::Reference) &&
                        (m.strong || !m.label.isEmpty());
    if (!isCase || !seen.contains(pl.truth))
      continue;
    const auto clashes = [&](const QPointF &q) {
      for (int j : fixedCases) {
        const Placed &o = placed_[static_cast<size_t>(j)];
        if (QLineF(q, o.at).length() < (pl.r + o.r) * 0.85)
          return true;
      }
      return false;
    };
    if (clashes(pl.at)) {
      bool done = false;
      for (double ring = 1.0; ring < 3.1 && !done; ring += 1.0)
        for (double deg : {0.0, -45.0, 45.0, -90.0, 90.0, -135.0, 135.0, 180.0}) {
          double reach = 0;
          for (int j : fixedCases)
            reach = std::max(reach, placed_[static_cast<size_t>(j)].r);
          const double d = (pl.r + reach + 5.0) * ring;
          const double a = deg * std::numbers::pi / 180.0;
          const QPointF q = pl.truth + QPointF(std::cos(a) * d, std::sin(a) * d);
          if (!clashes(q)) {
            pl.at = q;
            done = true;
            break;
          }
        }
    }
    fixedCases.push_back(i);
  }

  // Obstacles: every marker that is not a faint dot.
  std::vector<QRectF> markerBoxes(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    const GeoMarker &m = content_.markers[i];
    const Placed &pl = placed_[static_cast<size_t>(i)];
    if (m.kind == GeoMarker::Kind::Dot || pl.hidden || !seen.contains(pl.at))
      continue;
    markerBoxes[static_cast<size_t>(i)] =
        QRectF(pl.at.x() - pl.r - 1, pl.at.y() - pl.r - 1, 2 * pl.r + 2,
               2 * pl.r + 2);
  }
  std::vector<QRectF> labels;
  QFont plain = font();
  QFont bold = font();
  bold.setBold(true);
  static const QPointF dirs[] = {{1, 0}, {-1, 0}, {0, -1}, {0, 1},
                                 {1, -1}, {1, 1}, {-1, -1}, {-1, 1}};
  for (int i : order) {
    const GeoMarker &m = content_.markers[i];
    Placed &pl = placed_[static_cast<size_t>(i)];
    if (m.label.isEmpty() || pl.hidden || !QRectF(rect()).contains(pl.at))
      continue;
    const QFontMetricsF fm(m.strong ? bold : plain);
    const QSizeF size(fm.horizontalAdvance(m.label) + 6, fm.height() + 2);
    const auto rectFor = [&](const QPointF &dir, double gap) {
      const bool diag = dir.x() != 0 && dir.y() != 0;
      const double g = diag ? gap * 0.72 : gap;
      double x = pl.at.x() - size.width() / 2;
      double y = pl.at.y() - size.height() / 2;
      if (dir.x() > 0)
        x = pl.at.x() + g;
      else if (dir.x() < 0)
        x = pl.at.x() - g - size.width();
      if (dir.y() > 0)
        y = pl.at.y() + g;
      else if (dir.y() < 0)
        y = pl.at.y() - g - size.height();
      return QRectF(QPointF(x, y), size);
    };
    const auto free = [&](const QRectF &r) {
      if (!bounds.contains(r))
        return false;
      for (const QRectF &o : labels)
        if (o.intersects(r))
          return false;
      for (int j = 0; j < n; ++j)
        if (j != i && !markerBoxes[static_cast<size_t>(j)].isEmpty() &&
            markerBoxes[static_cast<size_t>(j)].intersects(r))
          return false;
      return true;
    };
    bool done = false;
    int ring = 0;
    for (double extra : {3.0, 16.0, 30.0, 46.0}) {
      for (const QPointF &dir : dirs) {
        const QRectF r = rectFor(dir, pl.r + extra);
        if (free(r)) {
          pl.label = r;
          pl.leader = ring > 0;
          done = true;
          break;
        }
      }
      if (done)
        break;
      ++ring;
    }
    if (!done && m.strong) {
      // No free place: beside the marker, kept inside the map.
      QRectF r = rectFor(dirs[0], pl.r + 3.0);
      r.moveLeft(std::clamp(r.left(), bounds.left(),
                            std::max(bounds.left(), bounds.right() - r.width())));
      r.moveTop(std::clamp(r.top(), bounds.top(),
                           std::max(bounds.top(), bounds.bottom() - r.height())));
      pl.label = r;
      done = true;
    }
    if (done)
      labels.push_back(pl.label);
  }
  return placed_;
}

QList<QRectF> GeoMap::labelRects() const {
  QList<QRectF> out;
  for (const Placed &pl : placed())
    if (!pl.label.isEmpty())
      out << pl.label;
  return out;
}

QPointF GeoMap::markerPx(int index) const {
  const auto &pl = placed();
  if (index < 0 || index >= int(pl.size()))
    return {};
  return pl[static_cast<size_t>(index)].at;
}

int GeoMap::hit(const QPointF &px) const {
  const auto &pl = placed();
  int best = -1;
  double bestScore = 1e18;
  for (int i = 0; i < int(pl.size()); ++i) {
    const GeoMarker &m = content_.markers[i];
    const Placed &q = pl[static_cast<size_t>(i)];
    if (q.hidden)
      continue;
    const double d = QLineF(px, q.at).length();
    const bool dot = m.kind == GeoMarker::Kind::Dot;
    if (d > std::max(q.r, 5.0) + 3.0)
      continue;
    // A real marker wins over a faint dot under the same pointer.
    const double score = d + (dot ? 1000.0 : 0.0) - (m.strong ? 0.5 : 0.0);
    if (score < bestScore) {
      bestScore = score;
      best = i;
    }
  }
  return best;
}

bool GeoMap::rasterShown() const {
  const GeoRaster &g = content_.raster;
  return !g.isNull() && g.latMax > g.latMin && g.lonMax > g.lonMin;
}

// The raster over its box. toPx() is linear in latitude and longitude (plate
// carree around the view's centre), as the image is, so the box is a
// rectangle on screen and the image needs no resampling by latitude, only
// scaling.
void GeoMap::paintRaster(QPainter &p) {
  if (!rasterShown())
    return;
  const GeoRaster &g = content_.raster;
  const QRectF box =
      QRectF(toPx(g.latMax, g.lonMin), toPx(g.latMin, g.lonMax)).normalized();
  const QRectF seen = box & QRectF(rect());
  if (seen.isEmpty())
    return;
  if (g.image.cacheKey() != rasterSrcKey_) {
    rasterSrcKey_ = g.image.cacheKey();
    rasterSrc_ = g.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    rasterScaled_ = QImage();
  }
  const qreal dpr = devicePixelRatioF();
  const QSize dev(std::max(1, qRound(box.width() * dpr)),
                  std::max(1, qRound(box.height() * dpr)));
  const double screen = double(width()) * height() * dpr * dpr;
  if (double(dev.width()) * dev.height() <= 3.0 * std::max(1.0, screen)) {
    // Scaled once per zoom level and size; a pan draws it unscaled.
    if (rasterScaled_.isNull() || rasterScaled_.size() != dev ||
        rasterScaled_.devicePixelRatio() != dpr) {
      rasterScaled_ = rasterSrc_.scaled(dev, Qt::IgnoreAspectRatio,
                                        Qt::SmoothTransformation);
      rasterScaled_.setDevicePixelRatio(dpr);
    }
    p.drawImage(box.topLeft(), rasterScaled_);
    return;
  }
  // Zoomed in far: only the part in view, scaled as it is drawn.
  rasterScaled_ = QImage();
  const double sx = rasterSrc_.width() / box.width();
  const double sy = rasterSrc_.height() / box.height();
  const QRectF src((seen.left() - box.left()) * sx, (seen.top() - box.top()) * sy,
                   seen.width() * sx, seen.height() * sy);
  p.save();
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  p.drawImage(seen, rasterSrc_, src);
  p.restore();
}

QString GeoMap::markerAt(const QPointF &px) const {
  const int i = hit(px);
  return i < 0 ? QString() : content_.markers[i].id;
}

void GeoMap::renderBase() {
  baseDirty_ = false;
  const qreal dpr = devicePixelRatioF();
  base_ = QPixmap(size() * dpr);
  base_.setDevicePixelRatio(dpr);
  const auto col = [this](const char *t) {
    return theme_->color(QLatin1String(t));
  };
  const QColor sea = col("surface2");
  base_.fill(sea);
  QPainter p(&base_);
  p.setRenderHint(QPainter::Antialiasing);
  const QRectF r(rect());
  const QPointF tl = toLatLon(r.topLeft()), br = toLatLon(r.bottomRight());
  const double north = tl.x(), west = tl.y(), south = br.x(), east = br.y();

  // Land.
  if (showCountries_) try {
    const analysis::ShapeLayer &land = analysis::shippedCountries();
    const QColor fill = mix(sea, col("border"), 0.42);
    p.setPen(QPen(col("border"), 1.0));
    p.setBrush(fill);
    for (const analysis::Shape &s : land.shapes) {
      if (s.bbox.right() < west || s.bbox.left() > east ||
          s.bbox.bottom() < south || s.bbox.top() > north)
        continue;
      QPainterPath path;
      path.setFillRule(Qt::OddEvenFill);
      for (const auto &part : s.parts) {
        if (part.size() < 3)
          continue;
        QPolygonF poly;
        poly.reserve(qsizetype(part.size()));
        for (const QPointF &ll : part)
          poly << toPx(ll.y(), ll.x());
        path.addPolygon(poly);
        path.closeSubpath();
      }
      p.drawPath(path);
    }
  } catch (const std::exception &) {
    // No outline: the graticule still places the content.
  }
  provinceNames_.clear();
  const QRectF viewLonLat(QPointF(west, south), QPointF(east, north));
  if (showProvinces_)
    paintProvinces(p, viewLonLat, false);

  // Graticule.
  const double across = east - west;
  double step = 20;
  for (double s : {0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0})
    if (across / s <= 7.5) {
      step = s;
      break;
    }
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.82);
  p.setFont(small);
  const QFontMetricsF fm(small);
  QColor line = col("grid");
  QColor labelCol = col("muted");
  const QColor haloC = [&] {
    QColor c = sea;
    c.setAlphaF(0.8f);
    return c;
  }();
  const auto tag = [&](const QRectF &box, const QString &text) {
    p.setPen(Qt::NoPen);
    p.setBrush(haloC);
    p.drawRoundedRect(box.adjusted(-2, 0, 2, 0), 2, 2);
    p.setPen(labelCol);
    p.drawText(box, Qt::AlignCenter, text);
  };
  for (double lon = std::ceil(west / step) * step; lon <= east; lon += step) {
    const double x = toPx(lat0_, lon).x();
    p.setPen(QPen(line, 1));
    p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
    const QString text = degLabel(lon, step, true);
    const double w = fm.horizontalAdvance(text);
    if (x - w / 2 > r.left() + 4 && x + w / 2 < r.right() - 44)
      tag(QRectF(x - w / 2, r.top() + 5, w, fm.height()), text);
  }
  for (double lat = std::ceil(south / step) * step; lat <= north; lat += step) {
    const double y = toPx(lat, lon0_).y();
    p.setPen(QPen(line, 1));
    p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
    const QString text = degLabel(lat, step, false);
    const double w = fm.horizontalAdvance(text);
    if (y - fm.height() / 2 > r.top() + 22 &&
        y + fm.height() / 2 < r.bottom() - 30)
      tag(QRectF(r.right() - w - 8, y - fm.height() / 2, w, fm.height()), text);
  }

  // The shipped fault layer: a muted backdrop.
  faultNote_.clear();
  if (showFaults_ && mta_)
    paintMtaFaults(p, viewLonLat);
  else if (showFaults_) try {
    const cbi::FaultZone &faults = cbi::shippedFaults();
    // Recessive: a thin, pale line that the markers read over.
    QColor fc = mix(col("muted"), QColor(QStringLiteral("#A07A55")), 0.6);
    fc.setAlphaF(0.5f);
    p.setPen(QPen(fc, 1.0, Qt::SolidLine, Qt::RoundCap));
    for (const cbi::FaultZone::Segment &s : faults.segments) {
      if (std::max(s.lon0, s.lon1) < west || std::min(s.lon0, s.lon1) > east ||
          std::max(s.lat0, s.lat1) < south || std::min(s.lat0, s.lat1) > north)
        continue;
      p.drawLine(toPx(s.lat0, s.lon0), toPx(s.lat1, s.lon1));
    }
  } catch (const std::exception &e) {
    faultNote_ = QString::fromUtf8(e.what());
  }
  if (showProvinces_)
    paintProvinces(p, viewLonLat, true);

  // A density layer: over the basemap, under coverage, zones and markers.
  paintRaster(p);

  // What a set of discs covers, as one area.
  if (!content_.coverage.isEmpty()) {
    const QColor cc = content_.coverageColor.isValid() ? content_.coverageColor
                                                       : col("accent");
    const auto ellipse = [&](QPainter &q, const GeoZone &z) {
      const double ry = z.radiusKm * pxPerKm_;
      const double rx = ry * cosDeg(lat0_) / std::max(0.2, cosDeg(z.lat));
      q.drawEllipse(toPx(z.lat, z.lon), rx, ry);
    };
    QImage area(base_.size(), QImage::Format_ARGB32_Premultiplied);
    area.setDevicePixelRatio(dpr);
    area.fill(Qt::transparent);
    QImage edge = area;
    {
      QPainter q(&area);
      q.setRenderHint(QPainter::Antialiasing);
      q.setPen(Qt::NoPen);
      q.setBrush(cc);
      for (const GeoZone &z : content_.coverage)
        ellipse(q, z);
    }
    {
      QPainter q(&edge);
      q.setRenderHint(QPainter::Antialiasing);
      q.setBrush(Qt::NoBrush);
      q.setPen(QPen(cc, 3.0));
      for (const GeoZone &z : content_.coverage)
        ellipse(q, z);
      // Keep only the outer rim: the outline of the union.
      q.setCompositionMode(QPainter::CompositionMode_DestinationOut);
      q.setPen(Qt::NoPen);
      q.setBrush(Qt::black);
      for (const GeoZone &z : content_.coverage)
        ellipse(q, z);
    }
    if (!fading()) { // over a raster: the outline only
      p.setOpacity(0.13);
      p.drawImage(QPointF(0, 0), area);
    }
    p.setOpacity(0.9);
    p.drawImage(QPointF(0, 0), edge);
    p.setOpacity(1.0);
  }
}

void GeoMap::paintEvent(QPaintEvent *) {
  if (baseDirty_ || base_.size() != size() * devicePixelRatioF())
    renderBase();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const auto col = [this](const char *t) {
    return theme_->color(QLatin1String(t));
  };
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  QPainterPath frame;
  frame.addRoundedRect(r, 8, 8);
  p.setClipPath(frame);
  p.drawPixmap(0, 0, base_);

  // Traces a zone is measured from.
  for (const GeoTraces &t : content_.traces) {
    p.setPen(QPen(t.color.isValid() ? t.color : col("text"), 1.9, Qt::SolidLine,
                  Qt::RoundCap));
    for (const cbi::FaultZone::Segment &s : t.segments) {
      const QPointF a = toPx(s.lat0, s.lon0), b = toPx(s.lat1, s.lon1);
      if (QRectF(rect()).adjusted(-40, -40, 40, 40).intersects(
              QRectF(a, b).normalized().adjusted(-1, -1, 1, 1)))
        p.drawLine(a, b);
    }
  }
  // Zones.
  for (const GeoZone &z : content_.zones) {
    QColor c = z.color.isValid() ? z.color : col("text");
    if (z.dotted)
      c = col("muted");
    const double ry = z.radiusKm * pxPerKm_;
    const double rx = ry * cosDeg(lat0_) / std::max(0.2, cosDeg(z.lat));
    QColor fill = c;
    fill.setAlphaF(z.filled && !z.dotted && !fading() ? 0.09f : 0.0f);
    p.setBrush(fill);
    p.setPen(z.dotted ? QPen(c, 1.0, Qt::DotLine) : QPen(c, 1.5, Qt::DashLine));
    p.drawEllipse(toPx(z.lat, z.lon), rx, ry);
  }

  // Markers: faint dots, context, the rest, then the strong ones.
  const auto &pl = placed();
  const QRectF seen = QRectF(rect()).adjusted(-20, -20, 20, 20);
  const bool faint = fading(); // stations step back behind a raster
  for (int pass = 0; pass < 4; ++pass)
    for (int i = 0; i < int(pl.size()); ++i) {
      const GeoMarker &m = content_.markers[i];
      const int cls = m.kind == GeoMarker::Kind::Dot ? 0
                      : m.dim                         ? 1
                      : m.strong                      ? 3
                                                      : 2;
      const Placed &q = pl[static_cast<size_t>(i)];
      if (cls != pass || q.hidden || !seen.contains(q.at))
        continue;
      if (q.at != q.truth) {
        p.setPen(QPen(ink(m), 1.0));
        p.drawLine(q.truth, q.at);
        p.setBrush(ink(m));
        p.drawEllipse(q.truth, 1.6, 1.6);
      }
      const bool fade = faint && m.kind == GeoMarker::Kind::Station;
      if (fade)
        p.setOpacity(0.35);
      drawGlyph(p, m, q.at, q.r, *theme_);
      if (fade)
        p.setOpacity(1.0);
    }
  // Labels, over a halo so that they read on any background.
  QFont plain = font();
  QFont bold = font();
  bold.setBold(true);
  QColor halo = col("surface2");
  halo.setAlphaF(0.86f);
  for (int i = 0; i < int(pl.size()); ++i) {
    const Placed &q = pl[static_cast<size_t>(i)];
    if (q.label.isEmpty())
      continue;
    const GeoMarker &m = content_.markers[i];
    if (q.leader) {
      // From the marker's rim to the nearest point of the label.
      const QPointF to(std::clamp(q.at.x(), q.label.left(), q.label.right()),
                       std::clamp(q.at.y(), q.label.top(), q.label.bottom()));
      p.setPen(QPen(col("muted"), 1.0));
      p.drawLine(q.at, to);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(halo);
    p.drawRoundedRect(q.label, 3, 3);
    p.setFont(m.strong ? bold : plain);
    p.setPen(m.dim ? col("muted") : col("text"));
    p.drawText(q.label, Qt::AlignCenter, m.label);
  }
  p.save();
  paintLayers(p);
  p.restore();

  // Scale bar.
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.82);
  p.setFont(small);
  const QFontMetricsF fm(small);
  {
    const double km = analysis::niceScaleKm(widthKm());
    const double len = km * pxPerKm_;
    const QPointF b(r.right() - 14, r.bottom() - 12);
    const QString text = tr("%1 km").arg(km, 0, 'f', km < 1 ? 1 : 0);
    const double tw = fm.horizontalAdvance(text);
    QRectF box(b.x() - std::max(len, tw) - 6, b.y() - fm.height() - 8,
               std::max(len, tw) + 12, fm.height() + 14);
    p.setPen(Qt::NoPen);
    p.setBrush(halo);
    p.drawRoundedRect(box, 3, 3);
    p.setPen(QPen(col("text"), 1.4));
    p.drawLine(b, b - QPointF(len, 0));
    p.drawLine(b, b - QPointF(0, 4));
    p.drawLine(b - QPointF(len, 0), b - QPointF(len, 4));
    p.drawText(QRectF(b.x() - len, b.y() - fm.height() - 5, len, fm.height()),
               Qt::AlignCenter | Qt::TextDontClip, text);
  }
  // The attribution the fault layer's licence asks for, or that it is
  // missing.
  {
    const bool bad = !faultNote_.isEmpty() && !mta_;
    const QString text = faultCredit();
    const double room = r.width() - 150;
    if (room > 80 && showFaults_) {
      const QString shown = fm.elidedText(text, Qt::ElideRight, room);
      const QRectF tb(r.left() + 8, r.bottom() - fm.height() - 7,
                      fm.horizontalAdvance(shown) + 6, fm.height() + 2);
      p.setPen(Qt::NoPen);
      p.setBrush(halo);
      p.drawRoundedRect(tb, 3, 3);
      p.setPen(bad ? col("text") : col("muted"));
      p.drawText(tb, Qt::AlignCenter, shown);
    }
  }
  if (content_.markers.isEmpty() && content_.zones.isEmpty() &&
      content_.coverage.isEmpty() && !rasterShown() &&
      !placeholder_.isEmpty()) {
    p.setFont(font());
    const QFontMetricsF f2(font());
    const QRectF box = f2.boundingRect(r.adjusted(24, 24, -24, -24),
                                       Qt::AlignCenter | Qt::TextWordWrap,
                                       placeholder_)
                           .adjusted(-10, -6, 10, 6);
    p.setPen(Qt::NoPen);
    p.setBrush(halo);
    p.drawRoundedRect(box, 6, 6);
    p.setPen(col("muted"));
    p.drawText(box, Qt::AlignCenter | Qt::TextWordWrap, placeholder_);
  }

  p.setClipping(false);
  p.setPen(QPen(col("border"), 1));
  p.setBrush(Qt::NoBrush);
  p.drawPath(frame);
}

void GeoMap::resizeEvent(QResizeEvent *e) {
  QWidget::resizeEvent(e);
  hideFaultPopup();
  if (!moved_)
    applyFit();
  else if (e->oldSize().width() > 0)
    // Keep the same ground in view when the widget changes width.
    pxPerKm_ *= double(std::max(1, width())) / e->oldSize().width();
  invalidate();
}

void GeoMap::mousePressEvent(QMouseEvent *e) {
  hideFaultPopup();
  if (e->button() != Qt::LeftButton)
    return;
  pressed_ = true;
  dragging_ = false;
  pressAt_ = lastAt_ = e->position();
}

void GeoMap::mouseMoveEvent(QMouseEvent *e) {
  if (pressed_) {
    if (!dragging_ && QLineF(e->position(), pressAt_).length() > 4) {
      dragging_ = true;
      setCursor(Qt::ClosedHandCursor);
    }
    if (dragging_) {
      const QPointF d = e->position() - lastAt_;
      lastAt_ = e->position();
      const double kx = kKmPerDegLon * cosDeg(lat0_);
      lon0_ -= d.x() / (kx * pxPerKm_);
      lat0_ = std::clamp(lat0_ + d.y() / (kKmPerDegLat * pxPerKm_), -85.0, 85.0);
      moved_ = true;
      invalidate();
      update();
    }
    return;
  }
  const int i = hit(e->position());
  setCursor((i >= 0 && !content_.markers[i].id.isEmpty()) ||
                    (i < 0 && faultAt(e->position()))
                ? Qt::PointingHandCursor
                : Qt::ArrowCursor);
}

void GeoMap::mouseReleaseEvent(QMouseEvent *e) {
  if (e->button() != Qt::LeftButton || !pressed_)
    return;
  pressed_ = false;
  if (dragging_) {
    dragging_ = false;
    setCursor(Qt::ArrowCursor);
    return;
  }
  const QString id = markerAt(e->position());
  if (!id.isEmpty()) {
    emit markerClicked(id);
    return;
  }
  if (!claimsClick(e->position()))
    if (const MtaFault *f = faultAt(e->position())) {
      showFaultPopup(*f, e->position());
      emit faultClicked(f->name);
    }
}

void GeoMap::mouseDoubleClickEvent(QMouseEvent *e) {
  if (e->button() == Qt::LeftButton && markerAt(e->position()).isEmpty())
    fit(fitStrong_);
}

void GeoMap::wheelEvent(QWheelEvent *e) {
  hideFaultPopup();
  const double steps = e->angleDelta().y() / 120.0;
  if (steps == 0) {
    e->ignore();
    return;
  }
  // The place under the pointer stays under the pointer.
  const QPointF at = e->position();
  const QPointF before = toLatLon(at);
  const double w = std::max(1, width());
  pxPerKm_ = std::clamp(pxPerKm_ * std::pow(1.25, steps), w / kMaxWidthKm,
                        w / kMinWidthKm);
  const QPointF after = toLatLon(at);
  lat0_ = std::clamp(lat0_ + (before.x() - after.x()), -85.0, 85.0);
  lon0_ += before.y() - after.y();
  moved_ = true;
  invalidate();
  update();
  e->accept();
}

void GeoMap::leaveEvent(QEvent *) { setCursor(Qt::ArrowCursor); }

bool GeoMap::event(QEvent *e) {
  if (e->type() == QEvent::KeyPress &&
      static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape && faultPopup_ &&
      faultPopup_->isVisible()) {
    hideFaultPopup();
    return true;
  }
  if (e->type() == QEvent::ToolTip) {
    auto *he = static_cast<QHelpEvent *>(e);
    const int i = hit(QPointF(he->pos()));
    if (i >= 0) {
      const GeoMarker &m = content_.markers[i];
      const QString text = m.tip.isEmpty() ? m.label : m.tip;
      const QPointF at = placed()[static_cast<size_t>(i)].at;
      if (!text.isEmpty()) {
        QToolTip::showText(he->globalPos(), text, this,
                           QRectF(at.x() - 12, at.y() - 12, 24, 24).toRect());
        return true;
      }
    }
    if (i < 0)
      if (const MtaFault *f = faultAt(QPointF(he->pos()))) {
        const QString text = faultTip(*f);
        const QPoint at = he->pos();
        QToolTip::showText(he->globalPos(), text, this,
                           QRect(at.x() - 6, at.y() - 6, 12, 12));
        return true;
      }
    QString help;
    if (mta_ && showFaults_)
      help = tr("Drag to move the map, turn the wheel to zoom, double-click "
                "to show everything. The fault lines are the MTA Active "
                "Fault Map of Turkey (2013), read from the file chosen in "
                "the Settings: thick lines are surface ruptures of "
                "historical earthquakes, solid lines Holocene faults, dashed "
                "lines Quaternary faults, dotted lines possible Quaternary "
                "and other faults. Click a fault for its information.");
    else if (faultNote_.isEmpty())
      help = tr("Drag to move the map, turn the wheel to zoom, double-"
                "click to show everything. The fault lines are "
                "seismogenic fault sources of EFSM20, a hazard model: "
                "simplified traces, not an active fault map.");
    else
      help = tr("The fault layer could not be read: %1").arg(faultNote_);
    if (!mtaError_.isEmpty() && showFaults_)
      help += QLatin1Char(' ') +
              tr("The MTA fault file chosen in the Settings could not be "
                 "read, so the EFSM20 layer is shown: %1")
                  .arg(mtaError_);
    QToolTip::showText(he->globalPos(), ui::helpText(help), this);
    return true;
  }
  return QWidget::event(e);
}

// ---- legend ----

GeoLegend::GeoLegend(Theme *theme, QWidget *parent)
    : QWidget(parent), theme_(theme) {
  QSizePolicy sp(QSizePolicy::Expanding, QSizePolicy::Minimum);
  sp.setHeightForWidth(true);
  setSizePolicy(sp);
  connect(theme_, &Theme::changed, this, qOverload<>(&QWidget::update));
}

void GeoLegend::setEntries(const QList<Entry> &entries) {
  entries_ = entries;
  updateGeometry();
  update();
}

int GeoLegend::lay(int width, QPainter *p) const {
  QFont f = font();
  f.setPointSizeF(f.pointSizeF() * 0.9);
  const QFontMetricsF fm(f);
  const double rowH = std::max(22.0, fm.height() + 6);
  double x = 2, y = 0;
  if (p) {
    p->setFont(f);
    p->setRenderHint(QPainter::Antialiasing);
  }
  for (const Entry &e : entries_) {
    const bool text = e.glyph == Entry::Glyph::Text;
    const double glyphW = text ? 0 : 26;
    const double w = glyphW + fm.horizontalAdvance(e.text) + 16;
    if (x > 2 && x + w > width) {
      x = 2;
      y += rowH;
    }
    if (p) {
      const QPointF c(x + 11, y + rowH / 2);
      const QColor ink = e.color.isValid()
                             ? e.color
                             : theme_->color(QStringLiteral("muted"));
      switch (e.glyph) {
      case Entry::Glyph::Marker:
        GeoMap::drawGlyph(*p, e.marker, c,
                          e.marker.kind == GeoMarker::Kind::Earthquake
                              ? std::min(9.0, GeoMap::quakeRadius(
                                                  e.marker.magnitude))
                              : e.marker.kind == GeoMarker::Kind::Dot ? 2.2
                                                                      : 5.5,
                          *theme_);
        break;
      case Entry::Glyph::Zone:
        p->setBrush(Qt::NoBrush);
        p->setPen(QPen(ink, 1.5, Qt::DashLine));
        p->drawEllipse(c, 7, 7);
        break;
      case Entry::Glyph::Fault:
        p->setPen(QPen(ink, 1.4, Qt::SolidLine, Qt::RoundCap));
        p->drawLine(c + QPointF(-9, 3), c + QPointF(9, -3));
        break;
      case Entry::Glyph::Coverage: {
        QColor fill = ink;
        fill.setAlphaF(0.18f);
        p->setPen(QPen(ink, 1.5));
        p->setBrush(fill);
        p->drawRoundedRect(QRectF(c.x() - 9, c.y() - 6, 18, 12), 6, 6);
        break;
      }
      case Entry::Glyph::Text:
        break;
      }
      p->setPen(theme_->color(text ? QStringLiteral("muted")
                                   : QStringLiteral("text")));
      p->drawText(QRectF(x + glyphW, y, w - glyphW, rowH),
                  Qt::AlignLeft | Qt::AlignVCenter, e.text);
    }
    x += w;
  }
  return int(std::ceil(y + rowH));
}

int GeoLegend::heightForWidth(int w) const {
  return entries_.isEmpty() ? 0 : lay(w, nullptr);
}

QSize GeoLegend::sizeHint() const {
  return {360, heightForWidth(width() > 50 ? width() : 360)};
}

void GeoLegend::paintEvent(QPaintEvent *) {
  QPainter p(this);
  lay(width(), &p);
}

} // namespace skg
