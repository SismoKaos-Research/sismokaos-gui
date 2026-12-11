#include "api/compareservice.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QSettings>
#include <QSvgGenerator>
#include <QThreadPool>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>

#include "api/backend.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "study/store.h"

namespace skg::api {

using study::Recipe;
using study::ScoreRow;
using study::Series;
using study::Study;

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

// The texts moved here from the pages keep the pages' translation contexts,
// so that the translations already made still find them.
struct CompareScoresText {
  Q_DECLARE_TR_FUNCTIONS(skg::CompareScores)
};
struct SeriesPlotText {
  Q_DECLARE_TR_FUNCTIONS(skg::SeriesPlot)
};
struct CompareSeriesStepText {
  Q_DECLARE_TR_FUNCTIONS(skg::CompareSeriesStep)
};
struct CompareSeriesText {
  Q_DECLARE_TR_FUNCTIONS(skg::CompareSeries)
};

QColor caseColor(const QList<QColor> &colors, const QColor &muted,
                 const QStringList &order, const QString &caseId) {
  const qsizetype i = order.indexOf(caseId);
  if (i < 0 || i >= colors.size())
    return muted;
  return colors[i];
}

// A round step for an axis of about `ticks` divisions.
double niceStep(double range, int ticks) {
  if (!(range > 0))
    return 1.0;
  const double raw = range / ticks;
  const double mag = std::pow(10.0, std::floor(std::log10(raw)));
  for (double m : {1.0, 2.0, 2.5, 5.0, 10.0})
    if (m * mag >= raw)
      return m * mag;
  return 10.0 * mag;
}

Error writeFailed(const QString &path, const QString &why) {
  return Error{
      s("compare.writeFailed"),
      QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(path), why),
      QJsonObject{{s("path"), path}}};
}

QJsonObject recipeJson(const Recipe *r) {
  return {{s("id"), r->id}, {s("name"), r->name}};
}

QJsonObject scoreRowJson(const ScoreRow &r) {
  return {{s("key"), CompareService::rowKey(r)},
          {s("caseId"), r.caseId},
          {s("caseName"), r.caseName},
          {s("station"), r.station},
          {s("reference"), r.reference},
          {s("magnitude"), jsonNumber(r.magnitude)},
          {s("distanceKm"), jsonNumber(r.distanceKm)},
          {s("state"), name(r.state)},
          {s("bestModel"), r.bestModel},
          {s("baselineModel"), r.baselineModel},
          {s("testF1"), jsonNumber(r.testF1)},
          {s("testAuc"), jsonNumber(r.testAuc)},
          {s("baseF1"), jsonNumber(r.baseF1)},
          {s("baseAuc"), jsonNumber(r.baseAuc)},
          {s("warnings"), jsonStrings(r.warnings)}};
}

QJsonObject seriesJsonOf(const Series &x) {
  QJsonArray days, values;
  for (double d : x.daysBefore)
    days.append(d);
  for (double v : x.values)
    values.append(jsonNumber(v));
  return {{s("key"), CompareService::seriesKey(x)},
          {s("caseId"), x.caseId},
          {s("caseName"), x.caseName},
          {s("station"), x.station},
          {s("label"), CompareService::seriesLabel(x)},
          {s("reference"), x.reference},
          {s("days"), days},
          {s("values"), values}};
}

} // namespace

QJsonObject CompareStatus::toJson() const {
  return {{s("text"), text}, {s("kind"), kind}};
}

// ---------------------------------------------------------------- figure

CompareFigureLook lightFigureLook() {
  // The light scheme's tokens and series colours of core/theme.cpp (which
  // links Widgets and so cannot be reached from here); tst_study_pages
  // checks that the two stay the same.
  CompareFigureLook look;
  look.color = [](const char *token) {
    static const QHash<QString, QColor> light{
        {s("surface"), QColor(0xff, 0xff, 0xff)},
        {s("border"), QColor(0xe2, 0xe8, 0xf0)},
        {s("grid"), QColor(0xe2, 0xe8, 0xf0)},
        {s("muted"), QColor(0x5e, 0x6e, 0x82)},
        {s("text"), QColor(0x33, 0x41, 0x55)}};
    return light.value(QLatin1String(token), QColor(0xff, 0x00, 0xff));
  };
  for (const char *c : {"#2a78d6", "#eb6834", "#1baf7a", "#eda100", "#e87ba4",
                        "#008300", "#6250d6", "#e34948"})
    look.series << QColor(QLatin1String(c));
  look.forFile = true;
  return look;
}

void paintCompareFigure(QPainter &p, const QRectF &rect,
                        const QList<Series> &series, const QString &column,
                        double spanDays, const QStringList &order, int notDrawn,
                        const QSet<QString> &off, const CompareFigureLook &look,
                        CompareFigureGeometry *geometry) {
  const QList<Series> drawn = series.mid(0, kCompareMostSeries);
  const int hidden = notDrawn + int(series.size() - drawn.size());
  const double span = std::max(1.0, spanDays);
  const bool forFile = look.forFile;
  const auto col = [&look](const char *t) { return look.color(t); };
  p.setRenderHint(QPainter::Antialiasing);
  if (forFile)
    p.fillRect(rect, Qt::white);
  const QRectF r = rect.adjusted(1, 1, -1, -1);
  QPainterPath card;
  card.addRoundedRect(r, 8, 8);
  p.fillPath(card, col("surface"));
  p.setPen(col("border"));
  p.drawPath(card);
  QFont base = p.font();
  QFont small = base;
  small.setPointSizeF(base.pointSizeF() * 0.88);
  QFont bold = base;
  bold.setWeight(QFont::DemiBold);
  if (drawn.isEmpty()) {
    p.setPen(col("muted"));
    p.setFont(base);
    p.drawText(
        r.adjusted(24, 0, -24, 0), Qt::AlignCenter | Qt::TextWordWrap,
        SeriesPlotText::tr("No series to draw yet.\nRun an indicators or a "
                           "features recipe on the Runs page, then choose it "
                           "above."));
    return;
  }

  // Each series keeps its colour: by case, and by position when a case has
  // several stations.
  QList<QColor> colors;
  const QList<QColor> &palette = look.series;
  bool sameCaseTwice = false;
  for (int i = 0; i < int(drawn.size()); ++i)
    for (int j = 0; j < i; ++j)
      sameCaseTwice = sameCaseTwice || drawn[i].caseId == drawn[j].caseId;
  for (int i = 0; i < int(drawn.size()); ++i)
    colors << (sameCaseTwice
                   ? palette[i % palette.size()]
                   : caseColor(palette, col("muted"), order, drawn[i].caseId));

  // Legend, wrapping to further lines when it is long. On the screen a name
  // is a switch: a hidden series stays listed, struck through, with an open
  // mark (never by colour alone); a file lists only what it draws.
  p.setFont(small);
  QFont struck = small;
  struck.setStrikeOut(true);
  double lx = r.left() + 18, ly = r.top() + 20;
  int shown = 0;
  QList<QRectF> legend;
  for (int i = 0; i < int(drawn.size()); ++i) {
    const bool isOff = off.contains(CompareService::seriesKey(drawn[i]));
    if (!forFile)
      legend << QRectF();
    if (isOff && forFile)
      continue;
    shown += isOff ? 0 : 1;
    const QString text = CompareService::seriesLabel(drawn[i]);
    const double w = 26 + p.fontMetrics().horizontalAdvance(text) + 22;
    if (lx + w > r.right() - 12 && lx > r.left() + 18) {
      lx = r.left() + 18;
      ly += 18;
    }
    if (isOff) {
      p.setPen(QPen(col("muted"), 1));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(QPointF(lx + 10, ly), 4, 4);
      p.setFont(struck);
      p.drawText(QPointF(lx + 26, ly + 4), text);
      p.setFont(small);
    } else {
      p.setPen(QPen(colors[i], 2,
                    drawn[i].reference ? Qt::DashLine : Qt::SolidLine));
      p.drawLine(QPointF(lx, ly), QPointF(lx + 20, ly));
      p.setPen(col("text"));
      p.drawText(QPointF(lx + 26, ly + 4), text);
    }
    if (!forFile)
      legend[i] = QRectF(lx - 2, ly - 9, w - 14, 18);
    lx += w;
  }
  if (geometry) {
    geometry->legend = legend;
    geometry->colors = colors;
  }
  if (hidden > 0) {
    p.setPen(col("muted"));
    p.drawText(QPointF(lx, ly + 4),
               SeriesPlotText::tr("+%1 more not drawn (choose with Series)")
                   .arg(hidden));
  }

  const bool direct = shown <= 4;
  const QRectF plot(r.left() + 62, ly + 26,
                    r.width() - 62 - (direct ? 156 : 26),
                    r.bottom() - 46 - (ly + 26));
  if (plot.width() < 40 || plot.height() < 40)
    return;

  double lo = std::numeric_limits<double>::infinity(), hi = -lo;
  for (const Series &x : drawn) {
    if (off.contains(CompareService::seriesKey(x)))
      continue;
    for (double v : x.values)
      if (!std::isnan(v)) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
      }
  }
  if (!(hi >= lo)) {
    lo = 0;
    hi = 1;
  }
  if (hi == lo) {
    lo -= 0.5;
    hi += 0.5;
  }
  const double ystep = niceStep(hi - lo, 5);
  lo = std::floor(lo / ystep) * ystep;
  hi = std::ceil(hi / ystep) * ystep;
  if (geometry) { // where the guide and the pointer find things
    geometry->plot = plot;
    geometry->lo = lo;
    geometry->hi = hi;
  }
  const auto X = [&](double d) {
    return plot.left() + (d + span) / span * plot.width();
  };
  const auto Y = [&](double v) {
    return plot.bottom() - (v - lo) / (hi - lo) * plot.height();
  };

  // One y axis, recessive grid.
  p.setFont(small);
  const int decimals =
      ystep >= 1 ? 0 : std::min(6, int(std::ceil(-std::log10(ystep))) + 0);
  for (double v = lo; v <= hi + ystep * 0.01; v += ystep) {
    p.setPen(QPen(col("grid"), 1));
    p.drawLine(QPointF(plot.left(), Y(v)), QPointF(plot.right(), Y(v)));
    p.setPen(col("muted"));
    p.drawText(QRectF(r.left(), Y(v) - 9, 54, 18),
               Qt::AlignRight | Qt::AlignVCenter,
               QString::number(v, 'f', decimals));
  }
  // Days on the x axis; a span of a day or two gets fractions, not a row
  // of "-1" and "-0".
  const double xstep = niceStep(span, 6);
  const int xdecimals =
      xstep >= 1 ? 0 : std::min(3, int(std::ceil(-std::log10(xstep))));
  for (int i = 0; i * xstep <= span + 1e-9; ++i) {
    const double d = -i * xstep;
    p.setPen(col("muted"));
    p.drawText(QRectF(X(d) - 30, plot.bottom() + 6, 60, 16), Qt::AlignHCenter,
               i == 0 ? QStringLiteral("0")
                      : QString::number(d, 'f', xdecimals));
  }
  p.drawText(QRectF(plot.left(), plot.bottom() + 24, plot.width(), 16),
             Qt::AlignHCenter, SeriesPlotText::tr("Days before the event"));
  p.save();
  p.translate(r.left() + 14, plot.center().y());
  p.rotate(-90);
  p.drawText(QRectF(-120, -8, 240, 16), Qt::AlignHCenter, column);
  p.restore();

  // The event, at zero.
  p.setPen(QPen(col("text"), 1.4));
  p.drawLine(QPointF(X(0), plot.top() - 4), QPointF(X(0), plot.bottom()));
  p.setFont(bold);
  p.drawText(QRectF(X(0) - 60, plot.top() - 22, 120, 16), Qt::AlignHCenter,
             SeriesPlotText::tr("event"));

  QList<QPair<double, int>> ends;
  QList<QPair<QPointF, QColor>> dots; // lone values, drawn last
  p.save();
  p.setClipRect(plot.adjusted(-2, -2, 2, 2));
  for (int i = 0; i < int(drawn.size()); ++i) {
    const Series &x = drawn[i];
    if (off.contains(CompareService::seriesKey(x)))
      continue;
    QPainterPath path;
    bool pen = false;
    double lastY = std::numeric_limits<double>::quiet_NaN();
    // A value with no neighbour on either side (a series of one window, or
    // one between two gaps) makes no line: it is drawn as a dot, so that it
    // is seen at all.
    QList<QPointF> lone;
    for (size_t k = 0; k < x.values.size(); ++k) {
      if (std::isnan(x.values[k])) {
        pen = false; // a gap, not a line through it
        continue;
      }
      const QPointF q(X(x.daysBefore[k]), Y(x.values[k]));
      if (pen)
        path.lineTo(q);
      else
        path.moveTo(q);
      const bool next = k + 1 < x.values.size() && !std::isnan(x.values[k + 1]);
      if (!pen && !next)
        lone << q;
      pen = true;
      lastY = q.y();
    }
    p.setPen(QPen(colors[i], 2, x.reference ? Qt::DashLine : Qt::SolidLine,
                  Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    for (const QPointF &q : std::as_const(lone))
      dots << qMakePair(q, colors[i]);
    if (!std::isnan(lastY))
      ends << qMakePair(lastY, i);
  }
  p.restore();
  // Outside the clip: a value on the span's first day sits on the edge.
  p.setPen(Qt::NoPen);
  for (const auto &[q, c] : std::as_const(dots)) {
    p.setBrush(c);
    p.drawEllipse(q, 4, 4);
  }
  if (direct) {
    // Names at the line ends, in ink, nudged apart.
    std::sort(ends.begin(), ends.end());
    double prev = -1e9;
    p.setFont(small);
    for (const auto &e : ends) {
      const double y = std::max(e.first, prev + 14);
      prev = y;
      p.setPen(Qt::NoPen);
      p.setBrush(colors[e.second]);
      p.drawEllipse(QPointF(X(0) + 10, y), 4, 4);
      p.setPen(col("text"));
      p.drawText(QPointF(X(0) + 19, y + 4),
                 p.fontMetrics().elidedText(
                     CompareService::seriesLabel(drawn[e.second]),
                     Qt::ElideRight, 132));
    }
  }
}

// ---------------------------------------------------------------- service

CompareService::CompareService(Backend &backend) : Service(backend) {
  connect(backend.store(), &study::StudyStore::changed, this, [this] {
    if (used_)
      refresh();
  });
}

QString CompareService::seriesKey(const Series &x) {
  return x.caseId + QLatin1Char('|') + x.station;
}

QString CompareService::seriesLabel(const Series &x) {
  return x.station.isEmpty() ? x.caseName
                             : x.caseName + QStringLiteral(" · ") + x.station;
}

QString CompareService::rowKey(const ScoreRow &r) {
  return r.caseId + QLatin1Char('|') + r.station;
}

void CompareService::install(Dispatcher &d) {
  d.addType({s("CompareRecipe"), s("{ id: string; name: string }"), {}});
  d.addType(
      {s("CompareChoices"),
       s("{ open: boolean; scoreRecipe: string; seriesRecipe: string; column: "
         "string; loading: boolean; scoreRecipes: CompareRecipe[]; "
         "seriesRecipes: CompareRecipe[]; exportDir: string }"),
       s("What is compared: the classification recipe whose scores are "
         "listed, the indicators or features recipe and column whose series "
         "are drawn, and the recipes each choice offers.")});
  d.addType(
      {s("CompareScoreRow"),
       s("{ key: string; caseId: string; caseName: string; station: string; "
         "reference: boolean; magnitude: number | null; distanceKm: number | "
         "null; state: CellState; bestModel: string; baselineModel: string; "
         "testF1: number | null; testAuc: number | null; baseF1: number | "
         "null; baseAuc: number | null; warnings: string[] }"),
       s("One case and station's test scores: the model best on the "
         "validation days, and the baseline beside it; null where the run "
         "has no number. warnings: what the scores were made under.")});
  d.addType({s("CompareScores"),
             s("{ recipeId: string; hasRecipe: boolean; rows: "
               "CompareScoreRow[]; done: number; warned: number; hint: "
               "string; goPage: string; goText: string }"),
             s("The score table, in the study's order, with what it says "
               "under it and the page where what is missing is done (goPage "
               "empty when nothing is).")});
  d.addType({s("CompareSeries"),
             s("{ key: string; caseId: string; caseName: string; station: "
               "string; label: string; reference: boolean; days: number[]; "
               "values: (number | null)[] }"),
             s("One case's (and station's) series: days before its event "
               "(0 is the event) and the values on them, as two columns.")});
  d.addType(
      {s("CompareSeriesData"),
       s("{ recipeId: string; hasRecipe: boolean; column: string; columns: "
         "string[]; spanDays: number; caseOrder: string[]; series: "
         "CompareSeries[]; drawn: string[]; hidden: string[]; skipped: "
         "string[] }"),
       s("Every series of the chosen column; drawn: the keys of the (at most "
         "eight) drawn, hidden: those hidden through the legend; skipped: "
         "finished runs that could not be read, with why. caseOrder fixes "
         "each case's colour.")});
  d.addType({s("CompareFittedRow"),
             s("{ caseName: string; station: string; values: Record<string, "
               "unknown> }"),
             {}});
  d.addType({s("CompareFitted"),
             s("{ recipeId: string; perStation: boolean; keys: string[]; "
               "rows: CompareFittedRow[] }"),
             s("What each case fitted for itself in the series recipe.")});
  d.addType({s("CompareStatus"),
             s("{ text: string; kind: \"\" | \"running\" | \"missing\" | "
               "\"ok\" }"),
             s("What the series of the chosen recipe come to, in words.")});

  d.addEvent({s("compare.changed"),
              s("The recipes to choose from, or the choices, moved."),
              s("{ choices: CompareChoices }")});
  d.addEvent({s("compare.loading"), s("A read of the runs started."), s("{}")});
  d.addEvent({s("compare.loaded"),
              s("The read of the runs is back: the scores, series and fitted "
                "values have news."),
              s("{}")});
  d.addEvent({s("compare.drawnChanged"),
              s("Which series are drawn, or hidden, changed."),
              s("{ drawn: string[]; hidden: string[] }")});

  d.add({s("compare.choices"), s("What is compared, and what can be."), s("{}"),
         s("CompareChoices")},
        [this](const QJsonObject &) { return Result(choicesJson()); });
  d.add({s("compare.refresh"),
         s("The choices against the study's recipes, then the runs read "
           "again (compare.loading, compare.loaded)."),
         s("{}"), s("CompareChoices")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          refresh();
          return choicesJson();
        });
  d.add({s("compare.read"),
         s("Reads the runs again with the same choices (after a run that "
           "could not be read)."),
         s("{}"), s("null")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          load();
          return {};
        });
  d.add({s("compare.setScoreRecipe"),
         s("The classification recipe whose scores are listed (empty: "
           "none)."),
         s("{ id: string }"), s("CompareChoices")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setScoreRecipe(id, &e))
            return e;
          return choicesJson();
        });
  d.add({s("compare.setSeriesRecipe"),
         s("The indicators or features recipe whose series are drawn; its "
           "column is chosen anew."),
         s("{ id: string }"), s("CompareChoices")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setSeriesRecipe(id, &e))
            return e;
          return choicesJson();
        });
  d.add({s("compare.setColumn"),
         s("The column of the series recipe that is drawn."),
         s("{ column: string }"), s("CompareChoices")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString column = p.string("column");
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          setColumn(column);
          return choicesJson();
        });
  d.add({s("compare.scores"), s("The score table of the last read."), s("{}"),
         s("CompareScores")},
        [this](const QJsonObject &) { return Result(scoresJson()); });
  d.add({s("compare.series"), s("The series of the last read."), s("{}"),
         s("CompareSeriesData")},
        [this](const QJsonObject &) { return Result(seriesJson()); });
  d.add({s("compare.fitted"),
         s("What each case fitted for itself, of the last read."), s("{}"),
         s("CompareFitted")},
        [this](const QJsonObject &) { return Result(fittedJson()); });
  d.add(
      {s("compare.status"),
       s("What the series of the chosen recipe come to, in words."), s("{}"),
       s("CompareStatus")},
      [this](const QJsonObject &) { return Result(seriesStatus().toJson()); });
  d.add({s("compare.setDrawn"),
         s("Which series are drawn when there are more than eight: these "
           "keys, at most eight. Refused with compare.tooMany beyond."),
         s("{ keys: string[] }"), s("{ drawn: string[] }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList keys = p.strings("keys");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setDrawnKeys(keys, &e))
            return e;
          return QJsonObject{{s("drawn"), jsonStrings(drawn_)}};
        });
  d.add({s("compare.setHidden"),
         s("The series hidden through the legend (kept per study)."),
         s("{ keys: string[] }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList keys = p.strings("keys");
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          setHidden(keys);
          return {};
        });
  d.add({s("compare.runFolder"),
         s("The folder of a score row's run (notFound when it has none)."),
         s("{ caseId: string; station?: string }"), s("{ path: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString caseId = p.string("caseId");
          const QString station = p.string("station", QString());
          if (!p.ok())
            return p.error();
          Error e;
          const QString dir = runFolder(caseId, station, &e);
          if (dir.isEmpty())
            return e;
          return QJsonObject{{s("path"), dir}};
        });
  d.add({s("compare.scoresText"),
         s("The score table as tab-separated text for a spreadsheet, the rows "
           "in the order of `order` (row keys; the rest after)."),
         s("{ order?: string[] }"), s("{ text: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList order = p.strings("order", {});
          if (!p.ok())
            return p.error();
          return QJsonObject{{s("text"), scoresTsv(rowsInOrder(order))}};
        });
  d.add({s("compare.writeTable"),
         s("Writes the score table as CSV (';' separated, '.' decimal), the "
           "rows in the order of `order`. Refused with compare.writeFailed."),
         s("{ path: string; order?: string[] }"), s("{ path: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          const QStringList order = p.strings("order", {});
          if (!p.ok())
            return p.error();
          Error e;
          if (!writeTable(path, rowsInOrder(order), &e))
            return e;
          return QJsonObject{{s("path"), path}};
        });
  d.add({s("compare.writeFigure"),
         s("Draws the drawn series into a file, light whatever the theme: an "
           "SVG when the name ends in .svg, else a PNG. Refused with "
           "compare.writeFailed."),
         s("{ path: string }"), s("{ path: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          if (!writeFigure(path, &e))
            return e;
          return QJsonObject{{s("path"), path}};
        });
}

// ---------------------------------------------------------------- choices

QString CompareService::choiceKey(const char *name) const {
  const study::StudyStore *store = backend().store();
  const QString dir = store->isOpen() ? store->study().dir : QString();
  return QStringLiteral("compare/%1/%2")
      .arg(QString::fromLatin1(
               QCryptographicHash::hash(dir.toUtf8(), QCryptographicHash::Sha1)
                   .toHex()
                   .left(16)),
           QLatin1String(name));
}

QString CompareService::exportDir() const {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return {};
  const QString dir =
      QDir(store->study().dir).filePath(QStringLiteral("exports"));
  QDir().mkpath(dir);
  return dir;
}

QList<const Recipe *> CompareService::scoreRecipes() const {
  QList<const Recipe *> out;
  if (backend().store()->isOpen())
    for (const Recipe &r : backend().store()->study().recipes)
      if (r.tool == study::kToolClassification)
        out << &r;
  return out;
}

QList<const Recipe *> CompareService::seriesRecipes() const {
  QList<const Recipe *> out;
  if (backend().store()->isOpen())
    for (const Recipe &r : backend().store()->study().recipes)
      if (r.tool == study::kToolIndicators || r.tool == study::kToolFeatures)
        out << &r;
  return out;
}

QJsonObject CompareService::choicesJson() const {
  QJsonArray scores, series;
  for (const Recipe *r : scoreRecipes())
    scores.append(recipeJson(r));
  for (const Recipe *r : seriesRecipes())
    series.append(recipeJson(r));
  const bool open = backend().store()->isOpen();
  return {{s("open"), open},
          {s("scoreRecipe"), scoreRecipe_},
          {s("seriesRecipe"), seriesRecipe_},
          {s("column"), column_},
          {s("loading"), loading_},
          {s("scoreRecipes"), scores},
          {s("seriesRecipes"), series},
          {s("exportDir"), open ? exportDir() : QString()}};
}

void CompareService::announceChoices() {
  emit choicesChanged();
  emitEvent(s("compare.changed"), {{s("choices"), choicesJson()}});
}

void CompareService::announceDrawn() {
  emit drawnChanged();
  emitEvent(s("compare.drawnChanged"), {{s("drawn"), jsonStrings(drawn_)},
                                        {s("hidden"), jsonStrings(hidden_)}});
}

void CompareService::save() {
  QSettings *settings = backend().qsettings();
  if (!settings || !backend().store()->isOpen())
    return;
  settings->setValue(choiceKey("scores"), scoreRecipe_);
  settings->setValue(choiceKey("series"), seriesRecipe_);
  settings->setValue(choiceKey("column"), column_);
}

bool CompareService::setScoreRecipe(const QString &id, Error *error) {
  const study::StudyStore *store = backend().store();
  if (store->isOpen() && !id.isEmpty()) {
    const Recipe *r = store->study().findRecipe(id);
    if (!r || r->tool != study::kToolClassification) {
      if (error)
        *error = Error{errors::kNotFound,
                       tr("The study has no classification recipe %1.").arg(id),
                       QJsonObject{{s("id"), id}}};
      return false;
    }
  }
  used_ = true;
  scoreRecipe_ = id;
  save();
  announceChoices();
  load();
  return true;
}

bool CompareService::setSeriesRecipe(const QString &id, Error *error) {
  const study::StudyStore *store = backend().store();
  if (store->isOpen() && !id.isEmpty()) {
    const Recipe *r = store->study().findRecipe(id);
    if (!r || (r->tool != study::kToolIndicators &&
               r->tool != study::kToolFeatures)) {
      if (error)
        *error = Error{
            errors::kNotFound,
            tr("The study has no indicators or features recipe %1.").arg(id),
            QJsonObject{{s("id"), id}}};
      return false;
    }
  }
  used_ = true;
  seriesRecipe_ = id;
  column_.clear(); // the other recipe has other columns
  save();
  announceChoices();
  load();
  return true;
}

void CompareService::setColumn(const QString &column) {
  used_ = true;
  column_ = column;
  save();
  announceChoices();
  load();
}

void CompareService::refresh() {
  used_ = true;
  study::StudyStore *store = backend().store();
  if (!store->isOpen()) {
    ++generation_; // a read under way is for a study that is closed now
    loading_ = false;
    data_ = {};
    if (!drawn_.isEmpty()) {
      drawn_.clear();
      announceDrawn();
    }
    announceChoices();
    emit loaded();
    emitEvent(s("compare.loaded"));
    return;
  }
  const Study &st = store->study();
  QSettings *settings = backend().qsettings();
  // What was chosen stays chosen; a study opened anew gets what it had the
  // last time (kept per study in the settings).
  const bool another = choicesOf_ != st.dir;
  const auto stored = [this, another, settings](const char *name) {
    return another && settings ? settings->value(choiceKey(name)).toString()
                               : QString();
  };
  // The wanted recipe when the study still has it, else its first of the
  // tools (or none).
  const auto pick = [&st](const QStringList &tools, const QString &wanted,
                          const QString &current) {
    const QString keep = wanted.isEmpty() ? current : wanted;
    QString first;
    for (const Recipe &r : st.recipes) {
      if (!tools.contains(r.tool))
        continue;
      if (r.id == keep)
        return keep;
      if (first.isEmpty())
        first = r.id;
    }
    return first;
  };
  scoreRecipe_ =
      pick({study::kToolClassification}, stored("scores"), scoreRecipe_);
  seriesRecipe_ = pick({study::kToolIndicators, study::kToolFeatures},
                       stored("series"), seriesRecipe_);
  if (another) {
    choicesOf_ = st.dir;
    const QString column = stored("column");
    if (!column.isEmpty())
      column_ = column; // asked for; the read says what there is
    hidden_ = settings ? settings->value(choiceKey("hidden")).toStringList()
                       : QStringList();
    emit studyChanged();
    announceDrawn();
  }
  announceChoices();
  load();
}

void CompareService::load() {
  used_ = true;
  study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return;
  // Read on a worker thread; only the answer to the latest question is
  // kept. Until it is back the previous answer stands.
  const int generation = ++generation_;
  loading_ = true;
  emit loadingStarted();
  emitEvent(s("compare.loading"));
  study::CompareRequest q;
  q.scoreRecipe = scoreRecipe_;
  q.seriesRecipe = seriesRecipe_;
  q.column = column_;
  const Study snapshot = store->study();
  const QPointer<CompareService> self(this);
  QThreadPool::globalInstance()->start([self, generation, snapshot, q] {
    study::CompareData d;
    try {
      d = study::loadCompare(snapshot, q);
    } catch (const std::exception &e) {
      d.skipped << QString::fromUtf8(e.what());
    }
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [self, generation, d] {
          if (self && self->generation_ == generation)
            self->apply(d);
        },
        Qt::QueuedConnection);
  });
}

void CompareService::apply(const study::CompareData &d) {
  loading_ = false;
  data_ = d;
  column_ = d.column;
  choose();
  emit loaded();
  emitEvent(s("compare.loaded"));
}

// ----------------------------------------------------------------- scores

CompareScoresNote CompareService::scoresNote() const {
  CompareScoresNote n;
  if (!backend().store()->isOpen())
    return n;
  const study::CompareData &d = data_;
  for (const ScoreRow &row : d.scores)
    n.done += row.state == study::CellState::Done ? 1 : 0;
  for (const ScoreRow &r : d.scores)
    n.warned += r.warnings.isEmpty() ? 0 : 1;
  // What the table shows, or what is missing and the page that is done on.
  if (!d.hasScoreRecipe) {
    n.hint = CompareScoresText::tr(
        "No classification recipe yet. Add one on the Runs "
        "page; it needs a features recipe to take its table "
        "from.");
    n.goPage = QStringLiteral("runs");
    n.goText = CompareScoresText::tr("Go to Runs");
  } else if (d.scores.isEmpty()) {
    n.hint = CompareScoresText::tr(
        "The study has no case with a station yet. Stations "
        "are ticked on the Cases page.");
    n.goPage = QStringLiteral("cases");
    n.goText = CompareScoresText::tr("Go to Cases");
  } else if (n.done == 0) {
    n.hint = CompareScoresText::tr(
                 "None of the %1 rows has a finished run yet. Run the "
                 "recipe on the Runs page.")
                 .arg(d.scores.size());
    n.goPage = QStringLiteral("runs");
    n.goText = CompareScoresText::tr("Go to Runs");
  } else {
    n.hint = CompareScoresText::tr(
                 "%1 of %2 rows have a finished run. Click a column "
                 "heading to sort; double-click a row to open its "
                 "folder.")
                 .arg(n.done)
                 .arg(d.scores.size());
    if (n.warned > 0)
      n.hint += QLatin1Char(' ') +
                QCoreApplication::translate(
                    "skg::CompareScores",
                    "⚠ marks %n row(s) whose scores were made under a warning "
                    "(a sparse catalog, little data): point at the row to "
                    "read it.",
                    nullptr, n.warned);
    if (n.done < d.scores.size()) {
      n.goPage = QStringLiteral("runs");
      n.goText = CompareScoresText::tr("Go to Runs");
    }
  }
  return n;
}

QJsonObject CompareService::scoresJson() const {
  QJsonArray rows;
  for (const ScoreRow &r : data_.scores)
    rows.append(scoreRowJson(r));
  const CompareScoresNote n = scoresNote();
  return {{s("recipeId"), scoreRecipe_},
          {s("hasRecipe"), data_.hasScoreRecipe},
          {s("rows"), rows},
          {s("done"), n.done},
          {s("warned"), n.warned},
          {s("hint"), n.hint},
          {s("goPage"), n.goPage},
          {s("goText"), n.goText}};
}

QString CompareService::runFolder(const QString &caseId, const QString &station,
                                  Error *error) const {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen()) {
    if (error)
      *error = noStudy().error();
    return {};
  }
  const Study &st = store->study();
  const Recipe *r = st.findRecipe(scoreRecipe_);
  const study::Case *c = st.findCase(caseId);
  const QString dir = r && c ? study::runDir(st, *c, station, *r) : QString();
  if (dir.isEmpty() || !QDir(dir).exists()) {
    if (error)
      *error =
          Error{errors::kNotFound, tr("The row has no run folder yet."),
                QJsonObject{{s("caseId"), caseId}, {s("station"), station}}};
    return {};
  }
  return dir;
}

QList<ScoreRow> CompareService::rowsInOrder(const QStringList &keys) const {
  QList<ScoreRow> out;
  QSet<QString> taken;
  for (const QString &k : keys)
    for (const ScoreRow &r : data_.scores)
      if (rowKey(r) == k && !taken.contains(k)) {
        out << r;
        taken.insert(k);
      }
  for (const ScoreRow &r : data_.scores)
    if (!taken.contains(rowKey(r)))
      out << r;
  return out;
}

bool CompareService::writeTable(const QString &path,
                                const QList<ScoreRow> &rows,
                                Error *error) const {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly) ||
      f.write(study::scoresCsv(rows).toUtf8()) < 0) {
    if (error)
      *error = writeFailed(path, f.errorString());
    return false;
  }
  return true;
}

QString CompareService::scoresTsv(const QList<ScoreRow> &rows) {
  // The same columns and numbers as the exported file (a decimal point,
  // whatever the language), with tabs for a spreadsheet's clipboard.
  QString text = study::scoresCsv(rows);
  text.replace(QLatin1Char('\t'), QLatin1Char(' '));
  text.replace(QLatin1Char(';'), QLatin1Char('\t'));
  return text;
}

// ----------------------------------------------------------------- series

double CompareService::spanDays() const {
  double span = 1;
  if (backend().store()->isOpen())
    for (const study::Case &c : backend().store()->study().cases)
      span = std::max(span, double(c.spanDays));
  return span;
}

QStringList CompareService::caseOrder() const {
  QStringList order;
  if (backend().store()->isOpen())
    for (const study::Case &c : backend().store()->study().cases)
      order << c.id;
  return order;
}

void CompareService::choose() {
  const QList<Series> &all = data_.series;
  if (chosenFor_ != seriesRecipe_) {
    chosenFor_ = seriesRecipe_;
    chosen_.clear();
  }
  QStringList drawn;
  if (all.size() > kCompareMostSeries) {
    // More than the eight colours: the first eight, until a choice is made.
    QSet<QString> present;
    for (const Series &x : all)
      present.insert(seriesKey(x));
    chosen_.intersect(present);
    if (chosen_.isEmpty())
      for (int i = 0; i < kCompareMostSeries; ++i)
        chosen_.insert(seriesKey(all[i]));
    for (const Series &x : all)
      if (chosen_.contains(seriesKey(x)))
        drawn << seriesKey(x);
  } else {
    for (const Series &x : all)
      drawn << seriesKey(x);
  }
  if (drawn == drawn_)
    return;
  drawn_ = drawn;
  announceDrawn();
}

QList<Series> CompareService::drawnSeries() const {
  QList<Series> out;
  for (const Series &x : data_.series)
    if (drawn_.contains(seriesKey(x)))
      out << x;
  return out;
}

bool CompareService::setDrawn(const QString &key, bool on, Error *error) {
  QSet<QString> next = chosen_;
  if (on)
    next.insert(key);
  else
    next.remove(key);
  return setDrawnKeys(QStringList(next.begin(), next.end()), error);
}

bool CompareService::setDrawnKeys(const QStringList &keys, Error *error) {
  const QSet<QString> want(keys.begin(), keys.end());
  if (want.size() > kCompareMostSeries) {
    if (error)
      *error = Error{s("compare.tooMany"),
                     tr("At most %1 series are drawn.").arg(kCompareMostSeries),
                     QJsonObject{{s("most"), kCompareMostSeries}}};
    return false;
  }
  // The choice counts once there are more series than colours; with none
  // left, the first eight are drawn again.
  chosenFor_ = seriesRecipe_;
  chosen_ = want;
  choose();
  return true;
}

void CompareService::setHidden(const QStringList &keys) {
  QStringList sorted = keys;
  sorted.sort();
  sorted.removeDuplicates();
  if (QSettings *settings = backend().qsettings();
      settings && backend().store()->isOpen())
    settings->setValue(choiceKey("hidden"), sorted);
  if (sorted == hidden_)
    return;
  hidden_ = sorted;
  announceDrawn();
}

QJsonObject CompareService::seriesJson() const {
  QJsonArray series;
  for (const Series &x : data_.series)
    series.append(seriesJsonOf(x));
  return {{s("recipeId"), seriesRecipe_},
          {s("hasRecipe"), data_.hasSeriesRecipe},
          {s("column"), data_.column},
          {s("columns"), jsonStrings(data_.columns)},
          {s("spanDays"), spanDays()},
          {s("caseOrder"), jsonStrings(caseOrder())},
          {s("series"), series},
          {s("drawn"), jsonStrings(drawn_)},
          {s("hidden"), jsonStrings(hidden_)},
          {s("skipped"), jsonStrings(data_.skipped)}};
}

QJsonObject CompareService::fittedJson() const {
  const study::StudyStore *store = backend().store();
  const Recipe *r =
      store->isOpen() ? store->study().findRecipe(seriesRecipe_) : nullptr;
  QStringList keys;
  QJsonArray rows;
  if (r)
    for (const study::FittedRow &row : data_.fitted) {
      for (auto it = row.fitted.begin(); it != row.fitted.end(); ++it)
        if (!keys.contains(it.key()))
          keys << it.key();
      rows.append(QJsonObject{{s("caseName"), row.caseName},
                              {s("station"), row.station},
                              {s("values"), jsonMap(row.fitted)}});
    }
  return {{s("recipeId"), seriesRecipe_},
          {s("perStation"), r && study::perStation(r->tool)},
          {s("keys"), jsonStrings(keys)},
          {s("rows"), rows}};
}

CompareStatus CompareService::seriesStatus() const {
  if (!backend().store()->isOpen())
    return {};
  if (loading_)
    return {CompareSeriesStepText::tr("reading the runs"), s("running")};
  const int n = int(data_.series.size());
  if (!data_.hasSeriesRecipe)
    return {CompareSeriesStepText::tr("no indicators or features recipe"),
            s("missing")};
  if (n == 0)
    return {CompareSeriesStepText::tr("no finished run yet"), s("missing")};
  return {QCoreApplication::translate("skg::CompareSeriesStep", "%n series",
                                      nullptr, n),
          s("ok")};
}

bool CompareService::writeFigure(const QString &path, Error *error) const {
  const auto fail = [&](const QString &why) {
    if (error)
      *error = writeFailed(path, why);
    return false;
  };
  const QList<Series> drawn = drawnSeries();
  if (drawn.isEmpty())
    return fail(CompareSeriesText::tr("there is no series to draw"));
  const QSet<QString> off(hidden_.begin(), hidden_.end());
  const int notDrawn = int(data_.series.size() - drawn.size());
  const QSizeF size(960, 540);
  const auto paint = [&](QPainter &p) {
    p.setFont(QGuiApplication::font());
    paintCompareFigure(p, QRectF(QPointF(0, 0), size), drawn, data_.column,
                       spanDays(), caseOrder(), notDrawn, off,
                       lightFigureLook());
  };
  if (path.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive)) {
    // QSvgGenerator does not say when it cannot write: ask the file first,
    // and look at what is there afterwards.
    QFile probe(path);
    if (!probe.open(QIODevice::WriteOnly))
      return fail(probe.errorString());
    probe.close();
    QSvgGenerator svg;
    svg.setFileName(path);
    svg.setSize(size.toSize());
    svg.setViewBox(QRectF(QPointF(0, 0), size));
    QPainter p;
    if (!p.begin(&svg))
      return fail(CompareSeriesText::tr("the SVG could not be started"));
    paint(p);
    p.end();
    if (QFileInfo(path).size() <= 0)
      return fail(CompareSeriesText::tr("nothing was written"));
    return true;
  }
  QImage img((size * 2).toSize(), QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::white);
  QPainter p(&img);
  p.scale(2, 2);
  paint(p);
  p.end();
  if (!img.save(path))
    return fail(CompareSeriesText::tr("the image could not be written"));
  return true;
}

} // namespace skg::api
