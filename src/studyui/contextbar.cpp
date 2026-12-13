#include "studyui/contextbar.h"

#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>

#include "core/elidedlabel.h"
#include "core/ui.h"
#include "study/activecase.h"
#include "study/store.h"

namespace skg {

namespace {

// A caption over a value, as one column of the bar.
QWidget *column(QWidget *parent, QLabel **caption, QWidget *value,
                QWidget *second = nullptr) {
  auto *box = new QWidget(parent);
  auto *l = new QVBoxLayout(box);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(4);
  *caption = new QLabel(box);
  (*caption)->setObjectName(QStringLiteral("contextCaption"));
  l->addWidget(*caption);
  value->setParent(box);
  l->addWidget(value);
  if (second) {
    second->setParent(box);
    l->addWidget(second);
  }
  return box;
}

} // namespace

ContextBar::ContextBar(study::StudyStore *store, study::ActiveCase *active,
                       QWidget *parent)
    : QFrame(parent), store_(store), active_(active) {
  setObjectName(QStringLiteral("contextBar"));
  row_ = new QHBoxLayout(this);
  row_->setContentsMargins(22, 12, 22, 12);
  row_->setSpacing(28);
  case_ = new QComboBox;
  case_->setObjectName(QStringLiteral("contextCase"));
  case_->setMinimumWidth(200);
  case_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  // The texts give way (ElidedLabel): the bar is over every step of its
  // group, so its width would be the least width of all of them.
  time_ = new ElidedLabel;
  time_->setObjectName(QStringLiteral("contextValue"));
  station_ = new QComboBox;
  station_->setObjectName(QStringLiteral("contextStation"));
  station_->setMinimumWidth(110);
  noStation_ = new ElidedLabel;
  noStation_->setObjectName(QStringLiteral("contextValue"));
  status_ = new QLabel;
  status_->setObjectName(QStringLiteral("contextStatus"));
  row_->addWidget(column(this, &caseCaption_, case_));
  row_->addWidget(column(this, &timeCaption_, time_));
  stationBox_ = column(this, &stationCaption_, station_, noStation_);
  row_->addWidget(stationBox_);
  statusBox_ = column(this, &statusCaption_, status_);
  row_->addWidget(statusBox_);
  row_->addStretch(1);
  statusBox_->hide();

  connect(case_, &QComboBox::currentIndexChanged, this, [this] {
    if (active_)
      active_->set(case_->currentData().toString());
  });
  connect(station_, &QComboBox::currentIndexChanged, this, [this] {
    if (active_)
      active_->setStation(station_->currentData().toString());
  });
  if (active_)
    connect(active_, &study::ActiveCase::changed, this, &ContextBar::refill);
  if (store_)
    connect(store_, &study::StudyStore::changed, this, &ContextBar::refill);
  retranslate();
  refill();
}

void ContextBar::setStatus(const QString &text, Pill::Kind kind) {
  status_->setText(text);
  status_->setProperty("kind", Pill::kindName(kind));
  status_->style()->unpolish(status_);
  status_->style()->polish(status_);
  statusBox_->setVisible(!text.isEmpty());
}

void ContextBar::setStationVisible(bool on) {
  stationWanted_ = on;
  stationBox_->setVisible(on);
}

void ContextBar::addWidget(QWidget *w) {
  w->setParent(this);
  row_->addWidget(w, 0, Qt::AlignVCenter);
}

ContextBar *ContextBar::forWidget(const QWidget *w) {
  // The page (app/grouppage.h) holds its bar as a direct child.
  for (const QWidget *p = w; p; p = p->parentWidget())
    if (p->objectName() == QLatin1String("groupPage"))
      return p->findChild<ContextBar *>(QString(), Qt::FindDirectChildrenOnly);
  return nullptr;
}

void ContextBar::refill() {
  const bool open = store_ && active_ && store_->isOpen();
  setVisible(open);
  if (!open)
    return;
  const study::Study &s = store_->study();
  {
    const QSignalBlocker block(case_);
    case_->clear();
    for (const study::Case &c : s.cases)
      case_->addItem(c.reference ? tr("%1 (reference)").arg(c.name) : c.name,
                     c.id);
    case_->setCurrentIndex(case_->findData(active_->caseId()));
    case_->setEnabled(!s.cases.isEmpty());
    case_->setPlaceholderText(tr("No cases yet"));
  }
  const study::Case *c = active_->currentCase();
  {
    const QSignalBlocker block(station_);
    station_->clear();
    if (c)
      for (const study::StationRef &st : c->stations)
        station_->addItem(st.code, st.code);
    station_->setCurrentIndex(station_->findData(active_->station()));
  }
  const bool stations = c && !c->stations.isEmpty();
  station_->setVisible(stations);
  noStation_->setVisible(!stations);
  noStation_->setText(c ? tr("none ticked") : QStringLiteral("–"));
  time_->setText(
      c ? tr("%1 UTC · %n day(s) before", nullptr, c->spanDays)
              .arg(c->time.toUTC().toString(QStringLiteral("yyyy-MM-dd HH:mm")))
        : QStringLiteral("–"));
}

void ContextBar::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    refill();
  }
  QFrame::changeEvent(e);
}

void ContextBar::retranslate() {
  caseCaption_->setText(ui::caps(tr("Active case")));
  timeCaption_->setText(ui::caps(tr("Time · span")));
  stationCaption_->setText(ui::caps(tr("Station")));
  statusCaption_->setText(ui::caps(tr("Status")));
  ui::setHelp(case_, tr("The case the steps of this page work on. Choosing "
                        "another here chooses it on every page."));
  ui::setHelp(station_, tr("The station of that case the steps work on."));
}

} // namespace skg
