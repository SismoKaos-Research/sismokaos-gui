// The machine-learning group's steps (the sfc port), four of them over one
// set of settings:
//
//   classification.dataset  the data (a study's feature tables, or a project
//                           folder and labelled windows), the classes, the
//                           feature columns, and the split by day;
//   classification.models   which models are trained, and how the features
//                           are scaled;
//   classification.tuning   how the best parameters are chosen, the steps of
//                           a run, the parameter grids (the whole project.toml
//                           as text, too);
//   classification.results  the scores of every case against the baseline
//                           (Compare's scores, modules/study/comparepage.h),
//                           then the experiments with their figures and
//                           report.
//
// The settings, the data, the run and the experiments are the
// classification service's (api/classificationservice.h). The four steps
// share one MlFields: each step fills its own fields from the service's
// settings and reads them back; MlFields reads every step's fields into one
// copy and hands it to the service, so the settings round-trip to
// project.toml whatever step a field is on.
//
// The old id "classification" lands on the first step.
#pragma once

#include <QWidget>

#include <functional>
#include <memory>
#include <optional>

#include <QPointer>
#include <QVariantMap>

#include "core/module.h"
#include "sfc/settings.h"
#include "studyui/studyinputs.h"

namespace skg {

namespace api {
class ClassificationService;
}

class ClassificationModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("classification"); }
  QString group() const override { return groups::kMl; }
  QString title() const override { return tr("Classification"); }
  QString description() const override {
    return tr("Classifying the windows by their time to the event: split by "
              "day, tuned models, metrics, "
              "experiments and reports");
  }
  // The four steps on one page, as tabs (for a caller that wants the module
  // as one widget).
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
  // The four steps (see the top of this file), sharing one MlFields.
  QList<Step> createSteps(AppContext &ctx, QWidget *parent) override;
};

// What the four steps share beside the service: their fields, read into
// one copy of the settings, the study bar of the dataset step, and the
// message the steps show (the service's, or a field that cannot be read).
class MlFields : public QObject {
  Q_OBJECT
public:
  explicit MlFields(const AppContext &ctx, QObject *parent = nullptr);

  const AppContext &ctx() const { return ctx_; }
  api::ClassificationService &service() const;

  // A step's fields: `fill` puts the settings into them, `read` reads them
  // back into the settings given (false, with a message, when a field is not
  // valid). `owner` going away takes the part out.
  struct Part {
    QPointer<QObject> owner;
    std::function<void(const sfc::Settings &)> fill;
    std::function<bool(sfc::Settings &, QString *)> read;
  };
  void addPart(QObject *owner,
               std::function<void(const sfc::Settings &)> fill,
               std::function<bool(sfc::Settings &, QString *)> read);
  // Every part from the service's settings.
  void fill();
  // Every part into one copy of the settings, which the service checks and
  // keeps; false with `error` and nothing kept.
  bool apply(QString *error = nullptr);
  // A field was changed: apply(), then the dataset again; a message when
  // the fields are not valid.
  void edited();

  // The study bar of the dataset step ("use the study", "Save as study
  // recipe…"); null until that step is made. Its choice is the service's.
  void setStudyBar(StudyInputsBar *bar);
  StudyInputsBar *studyBar() const { return studyBar_; }
  // A station sent from the Map (Navigator "classification" or one of its
  // steps, with "station"): the service makes it the active station when
  // the study's inputs are in use and a case has it. False, with a message
  // saying why, otherwise.
  bool takeStation(const QVariantMap &args);
  // Contract with the Runs page: queues the recipe's missing and stale
  // cells (every row, or with `oneCell` the active case's station), and
  // leaves the user where they are.
  void runRecipe(bool oneCell);

  // The last message and whether it warns.
  QString message() const { return message_; }
  bool messageWarns() const { return warns_; }

signals:
  void filled(); // the fields were filled from the settings
  void messageChanged();

private:
  void say(const QString &message, bool warning);
  void followBar();

  AppContext ctx_;
  QList<Part> parts_;
  QPointer<StudyInputsBar> studyBar_; // the dataset step's; it may go first
  bool applying_ = false; // the settings the service announces are ours
  QString message_;
  bool warns_ = false;
};

} // namespace skg
