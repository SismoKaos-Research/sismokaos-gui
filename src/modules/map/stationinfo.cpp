#include "modules/map/stationinfo.h"

#include <QDate>
#include <QDateTime>
#include <QEvent>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QTimeZone>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>
#include <limits>

#include "core/card.h"
#include "core/pill.h"
#include "core/ui.h"
#include "study/runs.h"
#include "study/store.h"
#include "study/study.h"
#include "study/waveindex.h"

namespace skg {

namespace {

constexpr int kPeriodsShown = 4;

QDate utcDate(double epoch) {
  return QDateTime::fromSecsSinceEpoch(qint64(std::floor(epoch)),
                                       QTimeZone::UTC)
      .date();
}

QString dayText(qint64 jd) {
  return QDate::fromJulianDay(jd).toString(Qt::ISODate);
}

} // namespace

StationInfo::StationInfo(AppContext ctx, QWidget *parent)
    : QWidget(parent), ctx_(std::move(ctx)) {
  setObjectName(QStringLiteral("stationInfo"));
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  card_ = new Card(this);
  card_->setIcon(QStringLiteral("station"));
  card_->setStripe(QStringLiteral("accent"));
  card_->setBodyMargins(12);
  outer->addWidget(card_);

  close_ = new QToolButton(card_);
  close_->setObjectName(QStringLiteral("stationClose"));
  close_->setText(QStringLiteral("✕"));
  close_->setAutoRaise(true);
  card_->addAction(close_);

  position_ = new QLabel(card_);
  position_->setObjectName(QStringLiteral("fieldLabel"));
  position_->setWordWrap(true);
  position_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  operating_ = new Pill(card_);
  operating_->setObjectName(QStringLiteral("stationOperating"));
  operating_->setWordWrap(true);
  periods_ = new QLabel(card_);
  periods_->setObjectName(QStringLiteral("stationPeriods"));
  periods_->setWordWrap(true);
  waveforms_ = new QLabel(card_);
  waveforms_->setObjectName(QStringLiteral("stationWaveforms"));
  waveforms_->setWordWrap(true);

  const auto button = [this](const char *name) {
    auto *b = new QPushButton(card_);
    b->setObjectName(QLatin1String(name));
    ui::setCompact(b);
    return b;
  };
  dataButton_ = button("stationData");
  featuresButton_ = button("stationFeatures");
  classificationButton_ = button("stationClassification");
  earlyWarningButton_ = button("stationEarlyWarning");
  auto *buttons = new QGridLayout;
  buttons->setContentsMargins(0, 4, 0, 0);
  buttons->setSpacing(6);
  buttons->addWidget(dataButton_, 0, 0);
  buttons->addWidget(featuresButton_, 0, 1);
  buttons->addWidget(classificationButton_, 1, 0);
  buttons->addWidget(earlyWarningButton_, 1, 1);

  QVBoxLayout *body = card_->body();
  body->setSpacing(6);
  body->addWidget(position_);
  body->addWidget(operating_, 0, Qt::AlignLeft);
  body->addWidget(periods_);
  body->addWidget(waveforms_);
  body->addLayout(buttons);

  connect(close_, &QToolButton::clicked, this, &StationInfo::closeRequested);
  connect(dataButton_, &QPushButton::clicked, this,
          [this] { go(QStringLiteral("tdvms")); });
  connect(featuresButton_, &QPushButton::clicked, this,
          [this] { go(QStringLiteral("features")); });
  connect(classificationButton_, &QPushButton::clicked, this,
          [this] { go(QStringLiteral("classification")); });
  connect(earlyWarningButton_, &QPushButton::clicked, this,
          [this] { go(QStringLiteral("earlywarning")); });
  // What the study has of the station, and which cases tick it, follow it.
  if (ctx_.study)
    connect(ctx_.study, &study::StudyStore::changed, this, [this] {
      if (!code_.isEmpty())
        refresh();
    });

  setMaximumWidth(420);
  retranslate();
  hide();
}

void StationInfo::setStation(const mapdata::MapStation *s, double epoch) {
  if (!s) {
    code_.clear();
    station_ = {};
    hide();
    return;
  }
  station_ = *s;
  code_ = s->code;
  epoch_ = epoch;
  refresh();
  show();
}

QVariantMap StationInfo::navArgs() const {
  if (code_.isEmpty())
    return {};
  return {{QStringLiteral("station"), code_},
          {QStringLiteral("network"), station_.network},
          {QStringLiteral("lat"), station_.lat},
          {QStringLiteral("lon"), station_.lon}};
}

void StationInfo::go(const QString &target) {
  if (ctx_.nav && !code_.isEmpty())
    ctx_.nav->show(target, navArgs());
}

int StationInfo::casesWithStation() const {
  if (!ctx_.study || !ctx_.study->isOpen() || code_.isEmpty())
    return 0;
  int n = 0;
  for (const study::Case &c : ctx_.study->study().cases)
    for (const study::StationRef &st : c.stations)
      if (st.code.compare(code_, Qt::CaseInsensitive) == 0) {
        ++n;
        break;
      }
  return n;
}

void StationInfo::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void StationInfo::retranslate() {
  close_->setToolTip(ui::helpText(tr("Closes this box.")));
  dataButton_->setText(tr("Data"));
  featuresButton_->setText(tr("Filter and window"));
  classificationButton_->setText(tr("Classification"));
  earlyWarningButton_->setText(tr("Early warning"));
  refresh();
}

void StationInfo::refresh() {
  if (code_.isEmpty())
    return;
  const mapdata::MapStation &s = station_;
  card_->setTitle(tr("Station %1").arg(s.code));
  card_->setHint(s.network.isEmpty() ? tr("network not known")
                                     : tr("network %1").arg(s.network));
  position_->setText(
      tr("%1° %2 · %3° %4")
          .arg(std::abs(s.lat), 0, 'f', 3)
          .arg(s.lat < 0 ? tr("S") : tr("N"))
          .arg(std::abs(s.lon), 0, 'f', 3)
          .arg(s.lon < 0 ? tr("W") : tr("E")));

  // Was it operating on the slider's date?
  const QDate day = utcDate(epoch_);
  const QString dayIso = day.toString(Qt::ISODate);
  switch (s.at(day.toJulianDay())) {
  case mapdata::Operating::Yes:
    operating_->set(Pill::Kind::Ok, tr("operating on %1").arg(dayIso));
    break;
  case mapdata::Operating::No:
    operating_->set(Pill::Kind::Missing,
                    tr("not operating on %1").arg(dayIso));
    break;
  case mapdata::Operating::Unknown:
    operating_->set(Pill::Kind::Stale,
                    tr("dates unknown: operating on %1 or not").arg(dayIso));
    break;
  }

  // The periods, compactly; all of them in the tooltip.
  QStringList all;
  for (const auto &[from, to] : s.periods) {
    const bool openStart = from == std::numeric_limits<qint64>::min();
    const bool openEnd = to == std::numeric_limits<qint64>::max();
    if (openStart && openEnd)
      all << tr("always");
    else if (openStart)
      all << tr("until %1").arg(dayText(to));
    else if (openEnd)
      all << tr("since %1").arg(dayText(from));
    else
      all << tr("%1 to %2").arg(dayText(from), dayText(to));
  }
  if (all.isEmpty()) {
    periods_->setText(tr("Operating periods: dates unknown."));
    periods_->setToolTip(ui::helpText(
        tr("The station list gives no operating dates for this station.")));
  } else {
    QStringList shown = all.mid(0, kPeriodsShown);
    QString text = tr("Operating: %1").arg(shown.join(QStringLiteral("; ")));
    if (all.size() > kPeriodsShown)
      text += QLatin1Char(' ') +
              tr("(and %n more)", nullptr, int(all.size()) - kPeriodsShown);
    periods_->setText(text);
    periods_->setToolTip(ui::helpText(
        tr("Every operating period: %1.").arg(all.join(QStringLiteral("; ")))));
  }

  // What the open study has of it: nothing said without a study.
  const bool studyOpen = ctx_.study && ctx_.study->isOpen();
  const int cases = casesWithStation();
  if (!studyOpen) {
    waveforms_->hide();
  } else {
    const study::Study &st = ctx_.study->study();
    const auto index = study::WaveIndex::shared(st.dir);
    QString text;
    if (!index || index->stations().isEmpty()) {
      text = tr("The study's waveform folders are not scanned yet, so it "
                "is not known whether they hold this station.");
    } else {
      const QDateTime any(QDate(1970, 1, 1), QTime(0, 0), QTimeZone::UTC);
      const study::SpanData d =
          study::spanData(*index, s.code, any, any.addDays(1));
      text = d.known ? tr("Waveforms in the study: %1 to %2.")
                           .arg(d.first.toString(Qt::ISODate),
                                d.last.toString(Qt::ISODate))
                     : tr("No waveforms of it in the study's folders.");
    }
    text += QLatin1Char(' ') +
            (cases > 0 ? tr("Ticked in %n case(s).", nullptr, cases)
                       : tr("Ticked in no case."));
    waveforms_->setText(text);
    waveforms_->show();
  }

  // The buttons, and why one cannot be pressed.
  const bool nav = ctx_.nav != nullptr;
  const QString noNav = tr("Not available here: this window cannot open "
                           "other pages.");
  dataButton_->setEnabled(nav);
  dataButton_->setToolTip(ui::helpText(
      nav ? tr("Opens the Data step with %1 as the station to download; "
               "set the days in the form you use.")
                .arg(s.code)
          : noNav));
  featuresButton_->setEnabled(nav);
  featuresButton_->setToolTip(ui::helpText(
      nav ? tr("Opens Filter and window with %1 chosen: as the active "
               "station when a case of the study ticks it, otherwise in the "
               "Station field for working without a study.")
                .arg(s.code)
          : noNav));
  const bool classify = nav && studyOpen && cases > 0;
  classificationButton_->setEnabled(classify);
  classificationButton_->setToolTip(ui::helpText(
      !nav ? noNav
      : !studyOpen
          ? tr("Needs an open study: classification reads the feature "
               "table of a case's station, and without a study it has no "
               "station to choose.")
      : cases == 0
          ? tr("No case of the study ticks %1, so it has no feature table "
               "to classify. Tick it in a case first.")
                .arg(s.code)
          : tr("Opens Dataset and classes with %1 as the active station.")
                .arg(s.code)));
  const bool warn = nav && !s.network.isEmpty();
  earlyWarningButton_->setEnabled(warn);
  earlyWarningButton_->setToolTip(ui::helpText(
      !nav ? noNav
      : s.network.isEmpty()
          ? tr("The network of %1 is not known, and a live stream is named "
               "NET.STA.")
                .arg(s.code)
          : tr("Opens Early warning with %1.%2 added to the live SeedLink "
               "streams (a replay reads files, not a station).")
                .arg(s.network, s.code)));
}

} // namespace skg
