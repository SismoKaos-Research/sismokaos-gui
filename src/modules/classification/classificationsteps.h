// The four steps of the machine-learning group (classificationmodule.h says
// what each is for). Each is a page of cards under a step strip; each puts
// its own fields into the controller's one set of settings.
#pragma once

#include <QFrame>
#include <QWidget>

#include "modules/classification/classificationmodule.h"

class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QVBoxLayout;

namespace skg {

class Card;
class CompareScores;
class ExperimentsPane;
class StatTile;
class StepStrip;

// What the four steps have in common: the strip on top with the study's run
// buttons and the way on, the context bar's status, and the first look.
class MlStep : public QWidget {
  Q_OBJECT
public:
  MlStep(ClassificationController *c, QWidget *parent);
  StepStrip *strip() const { return strip_; }
  ClassificationController *controller() const { return c_; }
  void share(std::shared_ptr<ClassificationController> c) {
    shared_ = std::move(c);
  }

protected:
  void showEvent(QShowEvent *e) override;
  void changeEvent(QEvent *e) override;
  virtual void retranslate() {}
  // "Run missing and stale (N)" of the study's classification recipe, or
  // with `oneCell` "Run this cell" (the active case's station): through the
  // Runs page (Navigator "runs", runRecipe), shown while a study with such
  // a recipe is open.
  QPushButton *addStudyRun(bool oneCell);
  // "Next: … →" to another step of the group.
  QPushButton *addNext(const QString &stepId);
  // The context bar's status and the run buttons, again.
  void updateCells();
  void retranslateCommon();

  ClassificationController *c_;
  // The four steps own the controller together: it goes with the last.
  std::shared_ptr<ClassificationController> shared_;
  StepStrip *strip_;
  QVBoxLayout *body_; // under the strip

private:
  struct RunButton {
    QPushButton *button;
    bool oneCell;
  };
  QList<RunButton> runs_;
  QPushButton *next_ = nullptr;
  QString nextId_;
};

// A model to train, as a card that is ticked by a click anywhere on it.
class ModelCard : public QFrame {
  Q_OBJECT
public:
  ModelCard(const QString &model, QWidget *parent = nullptr);
  QString model() const { return model_; }
  bool isOn() const;
  void setOn(bool on);
  void setTexts(const QString &name, const QString &description);
  QCheckBox *box() const { return box_; }

signals:
  void toggled(bool on);

protected:
  void mousePressEvent(QMouseEvent *e) override;

private:
  void restyle();
  QString model_;
  QCheckBox *box_;
  QLabel *id_, *text_;
};

// The days of each set as one bar: training, validation, test.
class SplitBar : public QWidget {
  Q_OBJECT
public:
  explicit SplitBar(QWidget *parent = nullptr);
  void setDays(int train, int validation, int test);
  QSize sizeHint() const override { return {360, 30}; }
  QSize minimumSizeHint() const override { return {160, 30}; }

protected:
  void paintEvent(QPaintEvent *) override;

private:
  int train_ = 0, val_ = 0, test_ = 0;
};

// classification.dataset
class DatasetStep : public MlStep {
  Q_OBJECT
public:
  DatasetStep(ClassificationController *c, QWidget *parent = nullptr);

protected:
  void retranslate() override;

private:
  void fillFields(const sfc::Settings &s);
  bool readFields(sfc::Settings &s, QString *error);
  void showProject();
  void showStudy(); // the source card with or without the study
  void showSummary();
  void showSplit();
  void fillBands();
  void fillFeatures();

  // The source.
  Card *sourceCard_;
  StudyInputsBar *studyBar_;
  QWidget *handBox_, *studyBox_;
  QLineEdit *project_, *source_, *station_, *eventName_;
  QPushButton *projectBrowse_, *sourceBrowse_;
  QDateTimeEdit *eqTime_;
  QComboBox *band_;
  QLabel *studySource_, *dataInfo_, *message_;
  // The classes.
  Card *classCard_;
  QTableWidget *classTable_;
  QPushButton *addRow_, *removeRow_;
  QLineEdit *labelMerge_, *classMonths_;
  Card *featureCard_;
  QListWidget *features_;
  // The summary and the split.
  Card *summaryCard_, *splitCard_;
  StatTile *windows_, *featureCount_, *days_, *stations_;
  QDoubleSpinBox *trainSize_, *valSize_;
  QLabel *testShare_, *splitText_, *splitNote_, *balance_;
  SplitBar *splitBar_;
  QList<QPair<QLabel *, const char *>> rows_;
  bool filling_ = false;
};

// classification.models
class ModelsStep : public MlStep {
  Q_OBJECT
public:
  ModelsStep(ClassificationController *c, QWidget *parent = nullptr);

protected:
  void retranslate() override;

private:
  void fillFields(const sfc::Settings &s);
  bool readFields(sfc::Settings &s, QString *error);
  void count();

  Card *modelsCard_, *prepCard_;
  QList<ModelCard *> cards_;
  QList<QLabel *> groupTitles_, groupNotes_;
  QComboBox *scaler_;
  QCheckBox *clip_, *balanced_, *saveModels_;
  QDoubleSpinBox *clipValue_;
  QLabel *scalerLabel_, *baselineNote_;
  bool filling_ = false;
};

// classification.tuning
class TuningStep : public MlStep {
  Q_OBJECT
public:
  TuningStep(ClassificationController *c, QWidget *parent = nullptr);

protected:
  void retranslate() override;

private:
  void fillFields(const sfc::Settings &s);
  bool readFields(sfc::Settings &s, QString *error);
  void showGrids();
  void showSteps();
  void editToml();

  Card *tuningCard_, *gridCard_;
  QLineEdit *runName_;
  QComboBox *selectBy_;
  QCheckBox *cv_, *annBalance_, *quick_;
  QSpinBox *cvFolds_, *seed_, *annEpochs_, *annPatience_;
  QLabel *foldsNote_, *gridNote_;
  QListWidget *steps_;
  QTableWidget *grids_;
  QPushButton *toml_;
  QList<QPair<QLabel *, const char *>> rows_;
  bool filling_ = false;
};

// classification.results
class ResultsStep : public MlStep {
  Q_OBJECT
public:
  ResultsStep(ClassificationController *c, QWidget *parent = nullptr);
  CompareScores *scores() const { return scores_; }
  ExperimentsPane *experiments() const { return experiments_; }

protected:
  void retranslate() override;
  void showEvent(QShowEvent *e) override;

private:
  void showMode(); // with the study, or the hand-made project
  void showExperiments();
  void updateControls();

  CompareScores *scores_ = nullptr;
  ExperimentsPane *experiments_;
  Card *logCard_;
  QPlainTextEdit *log_;
  QLabel *message_;
  QPushButton *save_, *run_, *stop_;
};

} // namespace skg
