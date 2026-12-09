// Comparing one recipe across every case, in two parts that share one read
// of the runs (CompareModel):
//
//   - the scores of a classification recipe, the baseline beside each
//     (CompareScores), on top of the machine-learning group's "Results and
//     comparison" step;
//   - a series of an indicators or features recipe with every case on one
//     axis of days before its event, the cases on a map and the values each
//     case fitted for itself (CompareSeries), the waveform group's
//     "Comparison" step (compare.series).
//
// ComparePage puts both on one page, as the Compare page was before the
// steps (the module's createWidget(), and the tests).
//
// The runs are read off the GUI thread (study/compare.h keeps what it has
// read until a run changes), so showing a page never waits on the disk.
#pragma once

#include <QList>
#include <QPointer>
#include <QRectF>
#include <QSet>
#include <QStringList>
#include <QWidget>

#include <optional>

#include "core/module.h"
#include "study/compare.h"

class QComboBox;
class QLabel;
class QPainter;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QToolButton;

namespace skg {

class Theme;
class GeoMap;
class Card;
class StepStrip;
namespace study {
class StudyStore;
}

// Mouse: a click on a heading sorts, a double click on a row opens its run;
// pointing at a row says its values in full (names that are cut short, the
// scores with what they are, the warnings its run was made under).
// Keyboard, when the table has the focus: Left and Right choose the sort
// column, Space turns the order, Up and Down choose a row, Enter opens it.
class ScoreTable : public QWidget {
  Q_OBJECT
public:
  explicit ScoreTable(Theme *theme, QWidget *parent = nullptr);
  void setRows(const QList<study::ScoreRow> &rows);
  // In the order shown.
  const QList<study::ScoreRow> &rows() const { return rows_; }
  int sortColumn() const { return sortColumn_; }
  int currentRow() const { return current_; }
  // What pointing at a row says.
  static QString rowTip(const study::ScoreRow &row);
  QSize minimumSizeHint() const override;
  QSize sizeHint() const override { return minimumSizeHint(); }

signals:
  void rowActivated(const study::ScoreRow &row);

protected:
  bool event(QEvent *e) override; // a row's warnings on hover
  void paintEvent(QPaintEvent *) override;
  void mousePressEvent(QMouseEvent *e) override;
  void mouseDoubleClickEvent(QMouseEvent *e) override;
  void keyPressEvent(QKeyEvent *e) override;
  void focusInEvent(QFocusEvent *e) override;
  void focusOutEvent(QFocusEvent *e) override;

private:
  void sortRows();
  void sortBy(int column);
  int rowAt(const QPointF &pos) const;
  QList<double> columnX() const;

  Theme *theme_;
  QList<study::ScoreRow> rows_;
  QStringList order_; // case ids as given, for the colour of a case
  int sortColumn_ = -1;
  bool descending_ = true;
  int current_ = -1; // the row the keys act on
};

// Pointing at the plot puts a guide on the nearest day that has a value and
// says each drawn series' value there; with the focus on the plot, Left and
// Right move the guide a day (a point) at a time, Escape takes it away. A
// click on a name in the legend hides that series or shows it again.
class SeriesPlot : public QWidget {
  Q_OBJECT
public:
  explicit SeriesPlot(Theme *theme, QWidget *parent = nullptr);
  // What the guide reads: the day (0 is the event, negative before it) and,
  // for each series that is drawn, its name and its value there (NaN where
  // the series has none on that day).
  struct Readout {
    double day = 0;
    QStringList names;
    QList<double> values;
  };
  bool hasGuide() const { return guide_.has_value(); }
  Readout readout() const;
  // Puts the guide on the day with a value nearest to `day`; false when no
  // drawn series has a value.
  bool setGuide(double day);
  void clearGuide();
  // The series hidden through the legend, as "case id|station".
  QStringList hiddenSeries() const;
  void setHiddenSeries(const QStringList &keys);
  // Hides a series, or shows it again; false when there is no such series.
  bool toggleSeries(const QString &key);
  // Where the legend has the series' name (after a paint), for a click.
  QRectF legendRect(int index) const { return legend_.value(index); }
  static QString seriesKey(const study::Series &s);
  // At most eight series are drawn (the eight colours); `notDrawn` is how
  // many more there are. `order`: the case ids of the study, which fix each
  // case's colour.
  void setSeries(const QList<study::Series> &series, const QString &column,
                 double spanDays, const QStringList &order, int notDrawn = 0);
  // Draws the plot into `rect`. `forFile`: in the light scheme whatever the
  // theme, as a figure written to a file is.
  void paintPlot(QPainter &p, const QRectF &rect, bool forFile = false) const;
  bool isEmpty() const { return series_.isEmpty(); }
  int seriesCount() const { return int(series_.size()); }
  QSize minimumSizeHint() const override { return {360, 200}; }

signals:
  void hiddenChanged();

protected:
  void paintEvent(QPaintEvent *) override;
  void mouseMoveEvent(QMouseEvent *e) override;
  void mousePressEvent(QMouseEvent *e) override;
  void leaveEvent(QEvent *e) override;
  void keyPressEvent(QKeyEvent *e) override;

private:
  QList<double> days() const; // every day a drawn series has a value on
  void paintGuide(QPainter &p) const;

  Theme *theme_;
  QList<study::Series> series_;
  QString column_;
  double span_ = 365;
  QStringList order_;
  int hidden_ = 0; // series beyond the eight colours
  QSet<QString> off_;           // hidden through the legend
  std::optional<double> guide_; // the day the guide stands on
  bool byKeys_ = false;         // put there by the keys: it stays on leave
  // Of the last paint on the screen: where things are.
  mutable QRectF plotRect_;
  mutable double lo_ = 0, hi_ = 1;
  mutable QList<QRectF> legend_;
  mutable QList<QColor> colors_;
};

// The choices (which recipes, which column) and the read of the runs that
// the two parts show. One per study store: of() makes it, as a child of the
// store, the first time a part asks, so the series step and the results step
// read the runs once and choose the same recipes. The choices are kept per
// study in the settings.
class CompareModel : public QObject {
  Q_OBJECT
public:
  // The model of `ctx.study` (made on first use); null without a store.
  static CompareModel *of(const AppContext &ctx);
  CompareModel(const AppContext &ctx, study::StudyStore *store);

  // Whether a read of the runs is under way (the parts show the previous
  // result until it is back).
  bool loading() const { return loading_; }
  const study::CompareData &data() const { return data_; }
  QString scoreRecipe() const { return scoreRecipe_; }
  QString seriesRecipe() const { return seriesRecipe_; }
  QString column() const { return column_; }
  // A choice of the user: kept, then the runs are read again.
  void setScoreRecipe(const QString &id);
  void setSeriesRecipe(const QString &id); // its columns are others
  void setColumn(const QString &column);
  // The series hidden through the legend, kept per study.
  QStringList storedHidden() const;
  void saveHidden(const QStringList &keys);
  // A settings key of the open study ("compare/<study hash>/<name>").
  QString choiceKey(const char *name) const;
  // <study>/exports, made when missing: where the exports go by default.
  QString exportDir() const;
  // The choices against the study's recipes (a study opened anew gets what
  // it had the last time), then load().
  void refresh();
  // Reads the runs on a worker thread; loaded() when the answer is back.
  void load();

signals:
  // The recipes to choose from, or the choices, may have changed.
  void choicesChanged();
  // The choices are those of another study now (the hidden series too).
  void studyChanged();
  void loadingStarted();
  void loaded();

private:
  void apply(const study::CompareData &d);
  void save();

  AppContext ctx_;
  study::StudyStore *store_;
  QString choicesOf_; // the study the choices are of
  QString scoreRecipe_, seriesRecipe_, column_;
  bool loading_ = false;
  int generation_ = 0;
  study::CompareData data_;
};

// The scores of a classification recipe, one row per case and station, the
// baseline beside the best model: a card with the recipe to show, the table
// and what is missing.
class CompareScores : public QWidget {
  Q_OBJECT
public:
  CompareScores(AppContext &ctx, CompareModel *model,
                QWidget *parent = nullptr);
  bool loading() const;
  bool writeTable(const QString &path, QString *error = nullptr) const;
  // The score table as shown, tab-separated, for pasting into a sheet.
  QString scoresTsv() const;
  const QList<study::ScoreRow> &rows() const;
  // The card the table is on (a step adds its own buttons to it).
  Card *card() const { return card_; }
  CompareModel *model() const { return model_; }

signals:
  void exported(const QString &path);

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void retranslate();
  void fillChoices();
  void showData();
  void exportTable();
  void copyTable();
  void note(const QString &text, bool rich = false);

  AppContext ctx_;
  QPointer<CompareModel> model_;
  Card *card_;
  QLabel *recipeLabel_, *headline_, *busy_, *note_;
  QComboBox *recipe_;
  QPushButton *exportTable_, *copyTable_;
  ScoreTable *scores_;
  QLabel *scoresHint_;
  QPushButton *scoresGo_; // to the page where what is missing is done
};

// A series of an indicators or features recipe with every case on one axis
// of days before its event, the cases on a map ("Where", which folds away)
// and the values each case fitted for itself.
class CompareSeries : public QWidget {
  Q_OBJECT
public:
  CompareSeries(AppContext &ctx, CompareModel *model,
                QWidget *parent = nullptr);
  bool loading() const;
  // The figure is a PNG, or an SVG when the name ends in .svg; always in the
  // light scheme. False with `error` set when the file is not written.
  bool writeFigure(const QString &path, QString *error = nullptr) const;
  // The step strip on top (ComparePage, which is no step, hides it).
  StepStrip *strip() const { return strip_; }
  CompareModel *model() const { return model_; }

signals:
  void exported(const QString &path);

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void retranslate();
  void fillChoices();
  void showData();
  void showSeries(); // the chosen series of the data into the plot
  void updateWhere(); // the cases on the map of the "Where" panel
  void exportFigure();
  void noteExport(const QString &path);
  static QString seriesKey(const study::Series &s);

  AppContext ctx_;
  QPointer<CompareModel> model_;
  // Which series are drawn when there are more than eight, per recipe.
  QString chosenFor_;
  QSet<QString> chosen_;

  StepStrip *strip_;
  QLabel *seriesLabel_, *columnLabel_, *aligned_, *busy_;
  QComboBox *seriesRecipe_, *column_;
  QPushButton *exportFigure_, *again_;
  QToolButton *pick_; // which series, when there are more than eight
  Card *plotCard_, *whereCard_, *fittedCard_;
  SeriesPlot *plot_;
  QLabel *seriesNote_; // series that could not be read; the last export
  QLabel *fittedNote_;
  QTableWidget *fitted_;
  // "Where": the cases on a map, in their series colours; it folds away.
  QToolButton *whereToggle_;
  QLabel *whereHint_;
  GeoMap *whereMap_;
};

// The waveform group's "Comparison" step (compare.series): the series part,
// or what to do while no study is open. The old id "compare" lands here; a
// request for the scores (args "scores" true, or "scoreRecipe" with a
// recipe's id) goes on to the machine-learning group's results step, with
// that recipe chosen.
class CompareSeriesStep : public QWidget {
  Q_OBJECT
public:
  explicit CompareSeriesStep(AppContext &ctx, QWidget *parent = nullptr);
  CompareSeries *series() const { return series_; }
  // Whether these args of a request for "compare" ask for the scores.
  static bool asksForScores(const QVariantMap &args);

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void retranslate();
  void follow(); // the study opened or closed
  // The context bar's status: how many series the chosen recipe has.
  void showStatus();

  AppContext ctx_;
  QStackedWidget *stack_;
  QLabel *noStudy_;
  CompareSeries *series_;
};

// Both parts on one page over one model: the Compare page as it was before
// the steps.
class ComparePage : public QWidget {
  Q_OBJECT
public:
  ComparePage(AppContext &ctx, QWidget *parent = nullptr);

  // Whether a read of the runs is under way (the page shows the previous
  // result until it is back).
  bool loading() const;
  // The exports, as the buttons do them after asking for a file. The figure
  // is a PNG, or an SVG when the name ends in .svg; always in the light
  // scheme. Each returns false and sets `error` when the file is not
  // written.
  bool writeTable(const QString &path, QString *error = nullptr) const;
  bool writeFigure(const QString &path, QString *error = nullptr) const;
  // The score table as shown, tab-separated, for pasting into a sheet.
  QString scoresTsv() const;
  // The file the last export wrote.
  QString lastExport() const { return lastExport_; }
  // <study>/exports, made when missing: where the exports go by default.
  QString exportDir() const;
  CompareScores *scores() const { return scores_; }
  CompareSeries *series() const { return series_; }

protected:
  void changeEvent(QEvent *e) override;

private:
  void retranslate();
  void follow(); // the study opened or closed

  AppContext ctx_;
  QStackedWidget *stack_;
  QLabel *noStudy_;
  CompareScores *scores_;
  CompareSeries *series_;
  QString lastExport_;
};

} // namespace skg
