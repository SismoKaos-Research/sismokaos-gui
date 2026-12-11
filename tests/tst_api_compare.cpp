// The compare service through the dispatcher: the choices, a read of the
// runs, the scores, the series and what each case fitted, which series are
// drawn, and the exports (the figure is drawn by the service into a file).
// Every answer and event is checked against its declared shape (apitest.h).
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QTimeZone>
#include <QtTest>

#include "api/backend.h"
#include "api/compareservice.h"
#include "api/runsservice.h"
#include "apitest.h"
#include "jobs/jobmodel.h"
#include "study/runs.h"
#include "study/store.h"

using namespace skg;

namespace {

QString s(const char *t) { return QString::fromUtf8(t); }

} // namespace

class TstApiCompare : public QObject {
  Q_OBJECT

private:
  // Three reference dates on the synthetic catalog (the first with two
  // stations, the others with one), an indicators recipe without figures
  // and a classification recipe.
  static QString makeStudy(ApiFixture &fx) {
    const QString dir = fx.tmp.filePath(QStringLiteral("study"));
    const api::Result r = fx.call(
        QStringLiteral("study.create"),
        {{QStringLiteral("dir"), dir}, {QStringLiteral("name"), s("Cmp")}});
    if (!r.ok() ||
        !QFile::copy(QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"),
                     QDir(dir).filePath("catalog.csv")))
      return {};
    QString error;
    fx.backend->store()->update(
        [](study::Study &st) {
          st.catalog = QStringLiteral("catalog.csv");
          const char *names[] = {"One", "Two", "Three"};
          for (int i = 0; i < 3; ++i) {
            study::Case c =
                study::referenceCase(QString::fromLatin1(names[i]),
                                     QDateTime(QDate(2019 + i % 2, 3 + i, 1),
                                               QTime(0, 0), QTimeZone::UTC),
                                     38.1228, 38.5626);
            c.id = st.freeCaseId(c.name);
            c.spanDays = 270;
            c.stations << study::StationRef{s("SYN1"), 38.3, 38.7, 20, 30, {}};
            if (i == 0)
              c.stations << study::StationRef{s("SYN2"), 38.0, 38.4,
                                              25,        200,  {}};
            st.cases << c;
          }
          study::Recipe ind = study::defaultRecipe(study::kToolIndicators);
          ind.name = s("Indicators");
          ind.id = st.freeRecipeId(ind.name);
          ind.settings.insert(s("window_months"), 6);
          ind.settings.insert(s("figures"), false);
          st.recipes << ind;
          study::Recipe cls = study::defaultRecipe(study::kToolClassification);
          cls.name = s("Classes");
          cls.id = st.freeRecipeId(cls.name);
          st.recipes << cls;
        },
        &error);
    return error.isEmpty() ? dir : QString();
  }

  // Waits for the next compare.loaded after the `from`-th event.
  static bool loaded(ApiFixture &fx, qsizetype from) {
    return fx.waitEvent(s("compare.loaded"), 30000, {}, from).has_value();
  }

  static bool idle(ApiFixture &fx, int timeoutMs = 180000) {
    QDeadlineTimer deadline(timeoutMs);
    while (!deadline.hasExpired()) {
      const api::Result r = fx.call(s("runs.status"));
      if (r.ok() && r.value()["running"].toInt() == 0 &&
          r.value()["queued"].toInt() == 0 &&
          fx.backend->jobModel()->runningCount() == 0)
        return true;
      QTest::qWait(50);
    }
    return false;
  }

private slots:
  // Without a study: nothing to compare, and the calls that need one say so.
  void withoutStudy() {
    ApiFixture fx;
    {
      API_CALL(r, fx, "compare.choices", {});
      QCOMPARE(r.value()["open"].toBool(), false);
      QVERIFY(r.value()["scoreRecipes"].toArray().isEmpty());
    }
    API_FAILS(fx, "study.notOpen", "compare.refresh", {});
    API_FAILS(fx, "study.notOpen", "compare.read", {});
    API_FAILS(fx, "study.notOpen", "compare.setColumn", {{"column", "x"}});
    API_FAILS(fx, "study.notOpen", "compare.setHidden",
              {{"keys", QJsonArray()}});
    API_FAILS(fx, "study.notOpen", "compare.runFolder", {{"caseId", "x"}});
    API_FAILS(fx, "params.invalid", "compare.runFolder", {});
    {
      API_CALL(r, fx, "compare.scores", {});
      QVERIFY(r.value()["rows"].toArray().isEmpty());
      QCOMPARE(r.value()["goPage"].toString(), QString());
    }
    {
      API_CALL(r, fx, "compare.series", {});
      QVERIFY(r.value()["series"].toArray().isEmpty());
    }
    {
      API_CALL(r, fx, "compare.fitted", {});
      QVERIFY(r.value()["rows"].toArray().isEmpty());
    }
    {
      API_CALL(r, fx, "compare.status", {});
      QCOMPARE(r.value()["kind"].toString(), QString());
    }
    API_FAILS(fx, "compare.writeFailed", "compare.writeFigure",
              {{"path", fx.tmp.filePath("none.png")}});
    API_CLEAN(fx);
  }

  void comparison() {
    ApiFixture fx;
    fx.backend->runs().freeSpace = [](const QString &) { return qint64(-1); };
    const QString dir = makeStudy(fx);
    QVERIFY(!dir.isEmpty());
    const study::Study &st = fx.backend->store()->study();
    const QString ind = st.recipes[0].id, cls = st.recipes[1].id;

    // The first read: the study's first recipe of each kind is chosen.
    qsizetype from = fx.events.size();
    {
      API_CALL(r, fx, "compare.refresh", {});
      QCOMPARE(r.value()["scoreRecipe"].toString(), cls);
      QCOMPARE(r.value()["seriesRecipe"].toString(), ind);
      QCOMPARE(r.value()["scoreRecipes"].toArray().size(), 1);
      QCOMPARE(r.value()["seriesRecipes"].toArray().size(), 1);
      QCOMPARE(r.value()["exportDir"].toString(),
               QDir(dir).filePath("exports"));
    }
    QVERIFY(fx.waitEvent(s("compare.loading"), 1000, {}, from));
    QVERIFY(loaded(fx, from));
    QVERIFY(fx.waitEvent(s("compare.changed"), 1000, {}, from));
    {
      // A row per case and station, none finished: the way on is Runs.
      API_CALL(r, fx, "compare.scores", {});
      QCOMPARE(r.value()["rows"].toArray().size(), 4);
      QCOMPARE(r.value()["done"].toInt(), 0);
      QCOMPARE(r.value()["goPage"].toString(), s("runs"));
      QVERIFY2(r.value()["hint"].toString().contains(s("None of the 4")),
               qPrintable(r.value()["hint"].toString()));
      QCOMPARE(
          at(r.value()["rows"].toArray()[0].toObject(), "state").toString(),
          s("blocked"));
    }
    {
      API_CALL(r, fx, "compare.status", {});
      QCOMPARE(r.value()["kind"].toString(), s("missing"));
    }
    API_FAILS(fx, "notFound", "compare.setScoreRecipe", {{"id", ind}});
    API_FAILS(fx, "notFound", "compare.setSeriesRecipe", {{"id", cls}});
    API_FAILS(fx, "params.invalid", "compare.setSeriesRecipe", {});
    // A row without a run has no folder; one with a folder has.
    const QString one = st.cases[0].id;
    API_FAILS(fx, "notFound", "compare.runFolder",
              {{"caseId", one}, {"station", "SYN1"}});
    const QString runDir =
        study::runDir(st, st.cases[0], s("SYN1"), *st.findRecipe(cls));
    QVERIFY(QDir().mkpath(runDir));
    {
      API_CALL(r, fx, "compare.runFolder",
               {{"caseId", one}, {"station", "SYN1"}});
      QCOMPARE(r.value()["path"].toString(), runDir);
    }

    // The indicators on every case: three series.
    {
      API_CALL(r, fx, "runs.queueRecipe",
               {{"recipeId", ind}, {"confirmed", true}});
      QCOMPARE(r.value()["queued"].toInt(), 3);
    }
    QVERIFY(idle(fx));
    from = fx.events.size();
    {
      API_CALL(r, fx, "compare.refresh", {});
    }
    QVERIFY(loaded(fx, from));
    QStringList keys;
    {
      API_CALL(r, fx, "compare.series", {});
      const QJsonObject v = r.value().toObject();
      QCOMPARE(v["recipeId"].toString(), ind);
      QVERIFY(v["hasRecipe"].toBool());
      QVERIFY(!v["column"].toString().isEmpty());
      QVERIFY(v["columns"].toArray().size() > 1);
      QCOMPARE(v["series"].toArray().size(), 3);
      QCOMPARE(v["drawn"].toArray().size(), 3);
      QCOMPARE(v["spanDays"].toDouble(), 270.0);
      QCOMPARE(v["caseOrder"].toArray().size(), 3);
      // The numbers as two columns of the same length.
      const QJsonObject first = v["series"].toArray()[0].toObject();
      QCOMPARE(first["days"].toArray().size(),
               first["values"].toArray().size());
      QVERIFY(!first["days"].toArray().isEmpty());
      for (const QJsonValue &x : v["series"].toArray())
        keys << x.toObject()["key"].toString();
    }
    {
      API_CALL(r, fx, "compare.status", {});
      QCOMPARE(r.value()["kind"].toString(), s("ok"));
    }
    {
      API_CALL(r, fx, "compare.fitted", {});
      QCOMPARE(r.value()["recipeId"].toString(), ind);
      QCOMPARE(r.value()["perStation"].toBool(), false);
      QCOMPARE(r.value()["rows"].toArray().size(), 3);
    }
    // Another column is read again; the choice is kept.
    {
      API_CALL(c, fx, "compare.choices", {});
      QString other;
      API_CALL(sr, fx, "compare.series", {});
      for (const QJsonValue &x : sr.value()["columns"].toArray())
        if (x.toString() != c.value()["column"].toString())
          other = x.toString();
      from = fx.events.size();
      API_CALL(r, fx, "compare.setColumn", {{"column", other}});
      QCOMPARE(r.value()["column"].toString(), other);
      QVERIFY(loaded(fx, from));
      API_CALL(again, fx, "compare.series", {});
      QCOMPARE(again.value()["column"].toString(), other);
    }
    {
      from = fx.events.size();
      API_CALL(r, fx, "compare.read", {});
      QVERIFY(loaded(fx, from));
    }

    // Hidden through the legend, kept per study; at most eight drawn.
    from = fx.events.size();
    {
      API_CALL(r, fx, "compare.setHidden", {{"keys", QJsonArray{keys[0]}}});
    }
    {
      const auto e = fx.waitEvent(s("compare.drawnChanged"), 1000, {}, from);
      QVERIFY(e);
      QCOMPARE((*e)["hidden"].toArray().size(), 1);
    }
    QCOMPARE(fx.settings->value(fx.backend->compare().choiceKey("hidden"))
                 .toStringList(),
             QStringList{keys[0]});
    QJsonArray nine;
    for (int i = 0; i < 9; ++i)
      nine.append(QString::number(i));
    API_FAILS(fx, "compare.tooMany", "compare.setDrawn", {{"keys", nine}});
    {
      // Three series fit the eight colours: every one stays drawn.
      API_CALL(r, fx, "compare.setDrawn", {{"keys", QJsonArray{keys[1]}}});
      QCOMPARE(r.value()["drawn"].toArray().size(), 3);
    }

    // The exports.
    const QString exports = QDir(dir).filePath("exports");
    {
      const QString png = QDir(exports).filePath("series.png");
      API_CALL(r, fx, "compare.writeFigure", {{"path", png}});
      QCOMPARE(r.value()["path"].toString(), png);
      const QImage img(png);
      QCOMPARE(img.size(), QSize(1920, 1080));
      QCOMPARE(img.pixelColor(2, 2), QColor(Qt::white));
    }
    {
      const QString svg = QDir(exports).filePath("series.svg");
      API_CALL(r, fx, "compare.writeFigure", {{"path", svg}});
      QVERIFY(QFileInfo(svg).size() > 2000);
    }
    API_FAILS(fx, "compare.writeFailed", "compare.writeFigure",
              {{"path", fx.tmp.filePath("no/such/folder/x.svg")}});
    API_FAILS(fx, "compare.writeFailed", "compare.writeFigure",
              {{"path", fx.tmp.filePath("no/such/folder/x.png")}});
    {
      // The rows in the order asked for, the rest after.
      const QString csv = QDir(exports).filePath("scores.csv");
      const QString last = s("%1|SYN1").arg(st.cases[2].id);
      API_CALL(r, fx, "compare.writeTable",
               {{"path", csv}, {"order", QJsonArray{last}}});
      QFile f(csv);
      QVERIFY(f.open(QIODevice::ReadOnly));
      const QList<QByteArray> lines = f.readAll().split('\n');
      QCOMPARE(lines.size(), 6); // heading, 4 rows, end
      QVERIFY(lines[1].startsWith(st.cases[2].name.toUtf8()));
    }
    API_FAILS(fx, "compare.writeFailed", "compare.writeTable",
              {{"path", fx.tmp.filePath("no/such/folder/x.csv")}});
    {
      API_CALL(r, fx, "compare.scoresText", {});
      const QString tsv = r.value()["text"].toString();
      QVERIFY2(tsv.startsWith(s("case\tstation\t")), qPrintable(tsv));
      QVERIFY(!tsv.contains(QLatin1Char(';')));
    }
    // A choice of the series recipe asks for its column anew.
    {
      API_CALL(r, fx, "compare.setSeriesRecipe", {{"id", ind}});
      QCOMPARE(r.value()["seriesRecipe"].toString(), ind);
    }
    {
      API_CALL(r, fx, "compare.setScoreRecipe", {{"id", cls}});
      QCOMPARE(r.value()["scoreRecipe"].toString(), cls);
    }
    QVERIFY(fx.waitEvent(s("compare.loaded"), 30000, {}, fx.events.size() - 1));
    // Closing the study empties the comparison.
    from = fx.events.size();
    {
      API_CALL(r, fx, "study.close", {});
    }
    QVERIFY(loaded(fx, from));
    {
      API_CALL(r, fx, "compare.scores", {});
      QVERIFY(r.value()["rows"].toArray().isEmpty());
    }
    API_CLEAN(fx);
  }
};

QTEST_MAIN(TstApiCompare)
#include "tst_api_compare.moc"
