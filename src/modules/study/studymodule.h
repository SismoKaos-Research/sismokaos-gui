// The study workflow's pages: Cases, Runs and Compare. Each is a Module of
// the Study section, a step of a group page (Cases and Compare of the
// waveform module, Runs of Home); all three work on the study that is open
// (AppContext::study).
#pragma once

#include "core/module.h"

namespace skg {

class CasesModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("cases"); }
  QString group() const override { return groups::kWaveform; }
  QString title() const override { return tr("Cases"); }
  QString description() const override {
    return tr("The earthquakes of this study and the places each one is "
              "studied from");
  }
  Section section() const override { return Section::Study; }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
  // One step, first of the waveform group (order 10).
  QList<Step> createSteps(AppContext &ctx, QWidget *parent) override {
    QList<Step> steps = Module::createSteps(ctx, parent);
    for (Step &s : steps)
      s.order = 10;
    return steps;
  }
};

class RunsModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("runs"); }
  QString group() const override { return groups::kHome; }
  QString title() const override { return tr("Runs"); }
  QString description() const override {
    return tr("Which recipe has been run on which case, and what is missing");
  }
  Section section() const override { return Section::Study; }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
};

class CompareModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("compare"); }
  QString group() const override { return groups::kWaveform; }
  QString title() const override { return tr("Compare"); }
  QString description() const override {
    return tr("One recipe across every case: scores first, then any series "
              "aligned on the event");
  }
  Section section() const override { return Section::Study; }
  // Scores and series on one page (modules/study/comparepage.h).
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
  // One step, "compare.series" (the waveform group's "Comparison"); the
  // scores are on the machine-learning group's results step, from the same
  // read of the runs.
  QList<Step> createSteps(AppContext &ctx, QWidget *parent) override;
};

} // namespace skg
