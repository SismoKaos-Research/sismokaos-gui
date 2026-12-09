#include "modules/study/studymodule.h"

#include "modules/study/casespage.h"
#include "modules/study/comparepage.h"
#include "modules/study/runspage.h"

namespace skg {

QWidget *CasesModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new CasesPage(ctx, parent);
}

QWidget *RunsModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new RunsPage(ctx, parent);
}

QWidget *CompareModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new ComparePage(ctx, parent);
}

QList<Step> CompareModule::createSteps(AppContext &ctx, QWidget *parent) {
  Step s;
  s.id = QStringLiteral("compare.series");
  s.group = groups::kWaveform;
  s.order = 50;
  s.title = [] { return tr("Comparison"); };
  s.description = [] {
    return tr("One recipe across every case: series aligned on the days "
              "before each event, where the cases are, what each fitted");
  };
  s.widget = new CompareSeriesStep(ctx, parent);
  return {s};
}

} // namespace skg
