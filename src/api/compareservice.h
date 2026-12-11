// compare.*: one recipe across every case: the scores of a classification
// recipe (one row per case and station, the baseline beside the best
// model), a series of an indicators or features recipe with every case on
// one axis of days before its event, and the values each case fitted.
//
//   compare.changed       { choices }         the recipes to choose from or
//                                             the choices moved (also when
//                                             another study is open)
//   compare.loading       {}                  a read of the runs started
//   compare.loaded        {}                  it is back: compare.scores,
//                                             compare.series and
//                                             compare.fitted have news
//   compare.drawnChanged  { drawn, hidden }   which series are drawn
//
// The runs are read off the GUI thread (study/compare.h keeps what it has
// read until a run changes); until the answer is back the previous one is
// given. The choices are kept per study in the settings. The service reads
// nothing before it is first asked to (compare.refresh, or a choice); from
// then on a change of the study reads again.
//
// The series figure is drawn here, into a file (compare.writeFigure) or onto
// the window's plot (paintCompareFigure), so that both look the same.
#pragma once

#include <QColor>
#include <QJsonObject>
#include <QList>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

#include "api/service.h"
#include "study/compare.h"

class QPainter;

namespace skg::api {

// At most this many series are drawn: the figure has eight colours.
inline constexpr int kCompareMostSeries = 8;

// What the score table's hint says, and the page where what is missing is
// done ("runs", "cases", or empty).
struct CompareScoresNote {
  int done = 0;   // rows with a finished run
  int warned = 0; // rows whose scores were made under a warning
  QString hint, goPage, goText;
};

// The context bar's word on the series: "", "running", "missing" or "ok".
struct CompareStatus {
  QString text, kind;
  QJsonObject toJson() const;
};

// The colours a series figure is drawn in.
struct CompareFigureLook {
  std::function<QColor(const char *token)> color; // surface, border, grid, …
  QList<QColor> series;                           // the eight, in order
  bool forFile = false; // a hidden series is left out, not listed struck
};
// Where a drawn figure put things (for the window's pointer and keys).
struct CompareFigureGeometry {
  QRectF plot;
  double lo = 0, hi = 1; // the value axis
  QList<QRectF> legend;  // per series, empty for one not listed
  QList<QColor> colors;  // per series
};
// The light scheme of core/theme.cpp, which a figure in a file always has.
CompareFigureLook lightFigureLook();
// Draws `series` (at most eight; `notDrawn` more are said) of `column` on
// one axis of `spanDays` days before the event, the series whose key is in
// `off` hidden. `order`, the case ids of the study, fixes each case's
// colour.
void paintCompareFigure(QPainter &p, const QRectF &rect,
                        const QList<study::Series> &series,
                        const QString &column, double spanDays,
                        const QStringList &order, int notDrawn,
                        const QSet<QString> &off, const CompareFigureLook &look,
                        CompareFigureGeometry *geometry = nullptr);

class CompareService : public Service {
  Q_OBJECT
public:
  explicit CompareService(Backend &backend);
  void install(Dispatcher &d) override;

  // "case id|station", and "case · station" for people.
  static QString seriesKey(const study::Series &s);
  static QString seriesLabel(const study::Series &s);
  static QString rowKey(const study::ScoreRow &r);

  // Whether a read of the runs is under way.
  bool loading() const { return loading_; }
  // The last read's answer.
  const study::CompareData &data() const { return data_; }
  QString scoreRecipe() const { return scoreRecipe_; }
  QString seriesRecipe() const { return seriesRecipe_; }
  QString column() const { return column_; }
  // The recipes each choice offers, in the study's order.
  QList<const study::Recipe *> scoreRecipes() const;
  QList<const study::Recipe *> seriesRecipes() const;
  // A choice: kept, then the runs are read again. An id the study has no
  // recipe of that kind for is refused (notFound).
  bool setScoreRecipe(const QString &id, Error *error = nullptr);
  bool setSeriesRecipe(const QString &id, Error *error = nullptr);
  void setColumn(const QString &column);
  // The choices against the study's recipes (a study opened anew gets what
  // it had the last time), then load().
  void refresh();
  // Reads the runs again on a worker thread.
  void load();
  QJsonObject choicesJson() const;

  // ---- the scores
  CompareScoresNote scoresNote() const;
  // The row's run folder, when it exists; empty with `error` otherwise.
  QString runFolder(const QString &caseId, const QString &station,
                    Error *error) const;
  // The rows in the order of `keys` (rowKey()); rows not named follow in
  // the study's order. Empty keys: the study's order.
  QList<study::ScoreRow> rowsInOrder(const QStringList &keys) const;
  // The rows as CSV (study::scoresCsv) into `path`.
  bool writeTable(const QString &path, const QList<study::ScoreRow> &rows,
                  Error *error) const;
  // The same with tabs, for a spreadsheet's clipboard.
  static QString scoresTsv(const QList<study::ScoreRow> &rows);

  // ---- the series
  // The span of the axis (the study's longest case) and the case order that
  // fixes the colours.
  double spanDays() const;
  QStringList caseOrder() const;
  // The series drawn: all, or when there are more than eight the ones
  // chosen (the first eight until a choice is made).
  QList<study::Series> drawnSeries() const;
  QStringList drawn() const { return drawn_; }
  // Draws `key` or stops drawing it; refused (compare.tooMany) when eight
  // are drawn already.
  bool setDrawn(const QString &key, bool on, Error *error);
  // Every series drawn at once (at most eight).
  bool setDrawnKeys(const QStringList &keys, Error *error);
  // Hidden through the legend; kept per study.
  QStringList hidden() const { return hidden_; }
  void setHidden(const QStringList &keys);
  CompareStatus seriesStatus() const;
  // The figure of the drawn series as the window shows it, in the light
  // scheme: a PNG, or an SVG when the name ends in .svg.
  bool writeFigure(const QString &path, Error *error) const;

  // <study>/exports, made when missing: where the exports go by default.
  QString exportDir() const;
  // A settings key of the open study ("compare/<study hash>/<name>").
  QString choiceKey(const char *name) const;

signals:
  void choicesChanged(); // compare.changed
  void studyChanged();   // compare.changed: the choices are another study's
  void loadingStarted(); // compare.loading
  void loaded();         // compare.loaded
  void drawnChanged();   // compare.drawnChanged

private:
  void apply(const study::CompareData &d);
  void save();
  void choose(); // drawn_ from the data and the choice
  void announceChoices();
  void announceDrawn();
  QJsonObject scoresJson() const;
  QJsonObject seriesJson() const;
  QJsonObject fittedJson() const;

  bool used_ = false; // asked for once: follows the study from then on
  QString choicesOf_; // the study the choices are of
  QString scoreRecipe_, seriesRecipe_, column_;
  bool loading_ = false;
  int generation_ = 0;
  study::CompareData data_;
  QString chosenFor_;    // the series recipe the choice of drawn series is of
  QSet<QString> chosen_; // with more than eight: the ones chosen
  QStringList drawn_;
  QStringList hidden_;
};

} // namespace skg::api
