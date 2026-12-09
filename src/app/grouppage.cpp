#include "app/grouppage.h"

#include <QEvent>
#include <QFrame>
#include <QSignalBlocker>
#include <QHBoxLayout>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include "core/ui.h"
#include "studyui/contextbar.h"

namespace skg {

GroupPage::GroupPage(const QString &id, const AppContext &ctx, bool numbered,
                     bool contextBar, QWidget *parent)
    : QWidget(parent), id_(id), numbered_(numbered) {
  setObjectName(QStringLiteral("groupPage"));
  setAttribute(Qt::WA_StyledBackground, true);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  // The tabs, on their strip; the current tab reaches down into the page.
  auto *strip = new QFrame(this);
  strip->setObjectName(QStringLiteral("stepTabStrip"));
  auto *stripLayout = new QHBoxLayout(strip);
  stripLayout->setContentsMargins(24, 14, 24, 0);
  stripLayout->setSpacing(0);
  tabs_ = new QTabBar(strip);
  tabs_->setObjectName(QStringLiteral("stepTabs"));
  tabs_->setDrawBase(false);
  tabs_->setExpanding(false);
  tabs_->setUsesScrollButtons(true);
  tabs_->setElideMode(Qt::ElideNone);
  tabs_->setCursor(Qt::PointingHandCursor);
  stripLayout->addWidget(tabs_, 0, Qt::AlignBottom);
  stripLayout->addStretch(1);
  tabStrip_ = strip;
  tabStrip_->hide();
  layout->addWidget(strip);

  if (contextBar) {
    contextBar_ = new ContextBar(ctx.study, ctx.active, this);
    auto *holder = new QVBoxLayout;
    holder->setContentsMargins(14, 12, 14, 0);
    holder->addWidget(contextBar_);
    layout->addLayout(holder);
  }

  stack_ = new QStackedWidget(this);
  stack_->setObjectName(QStringLiteral("steps"));
  layout->addWidget(stack_, 1);
  connect(tabs_, &QTabBar::currentChanged, this, [this](int i) {
    if (i >= 0 && i < stack_->count())
      stack_->setCurrentIndex(i);
    emit currentChanged(i);
  });
}

void GroupPage::addStep(const Step &step) {
  steps_ << step;
  // The step, with a margin around its widget.
  auto *holder = new QWidget(stack_);
  auto *hl = new QVBoxLayout(holder);
  hl->setContentsMargins(14, 10, 14, 10);
  if (step.widget) {
    step.widget->setParent(holder);
    hl->addWidget(step.widget);
    ui::polishPage(step.widget);
  }
  stack_->addWidget(holder);
  {
    const QSignalBlocker block(tabs_);
    tabs_->addTab(QString());
  }
  tabStrip_->setVisible(count() > 1);
  retranslate();
}

int GroupPage::indexOf(const QString &stepId) const {
  for (int i = 0; i < count(); ++i)
    if (steps_[i].id == stepId)
      return i;
  return -1;
}

int GroupPage::current() const { return tabs_->currentIndex(); }

void GroupPage::setCurrent(int index) {
  if (index < 0 || index >= count())
    return;
  if (tabs_->currentIndex() == index) {
    stack_->setCurrentIndex(index);
    return;
  }
  tabs_->setCurrentIndex(index); // emits currentChanged
}

QString GroupPage::tabText(int index) const {
  const Step &s = steps_[index];
  const QString title = s.title ? s.title() : s.id;
  return numbered_ ? QStringLiteral("%1 · %2").arg(index + 1).arg(title)
                   : title;
}

void GroupPage::retranslate() {
  for (int i = 0; i < count(); ++i) {
    tabs_->setTabText(i, tabText(i));
    const QString d = steps_[i].description ? steps_[i].description()
                                            : QString();
    tabs_->setTabToolTip(i, ui::helpText(d));
  }
}

void GroupPage::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

bool GroupPage::isGroup(const QString &id) {
  return id == groups::kHome || id == groups::kCatalog ||
         id == groups::kWaveform || id == groups::kMl;
}

int GroupPage::number(const QString &group) {
  return group == groups::kCatalog    ? 1
         : group == groups::kWaveform ? 2
         : group == groups::kMl       ? 3
                                      : 0;
}

QString GroupPage::navTitle(const QString &group) {
  if (group == groups::kHome)
    return tr("Home");
  if (group == groups::kCatalog)
    return tr("1. Catalog");
  if (group == groups::kWaveform)
    return tr("2. Waveforms");
  if (group == groups::kMl)
    return tr("3. Machine learning");
  return {};
}

QString GroupPage::pageTitle(const QString &group) {
  if (group == groups::kHome)
    return tr("Home");
  if (group == groups::kCatalog)
    return tr("1. Earthquake catalog");
  if (group == groups::kWaveform)
    return tr("2. Seismic signals");
  if (group == groups::kMl)
    return tr("3. Machine learning");
  return {};
}

QString GroupPage::description(const QString &group) {
  if (group == groups::kHome)
    return tr("Where the open study stands, and what to do next");
  if (group == groups::kCatalog)
    return tr("Events and faults around a station, labelled windows and "
              "figures, and seismicity indicators from the catalog");
  if (group == groups::kWaveform)
    return tr("Choose the cases, get the waveforms of the stations near "
              "them, extract the features and compare across cases");
  if (group == groups::kMl)
    return tr("Classifying the windows by the days left to the event, from "
              "the feature tables");
  return {};
}

QString GroupPage::iconId(const QString &group) {
  if (group == groups::kHome)
    return QStringLiteral("home");
  if (group == groups::kCatalog)
    return QStringLiteral("catalog");
  if (group == groups::kWaveform)
    return QStringLiteral("waveform");
  if (group == groups::kMl)
    return QStringLiteral("ml");
  return {};
}

bool GroupPage::hasContextBar(const QString &group) {
  return group == groups::kCatalog || group == groups::kWaveform ||
         group == groups::kMl;
}

} // namespace skg
