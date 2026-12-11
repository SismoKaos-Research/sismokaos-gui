#include "modules/tdvms/casedownloads.h"

#include <QComboBox>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

#include "api/backend.h"
#include "core/card.h"
#include "core/stepstrip.h"
#include "core/ui.h"
#include "study/store.h"

namespace skg {

using namespace tdvms;

namespace {
enum Column { Station, Have, From, ToGet, State, ColumnCount };
} // namespace

CaseDownloads::CaseDownloads(AppContext ctx, QWidget *parent)
    : QFrame(parent), ctx_(ctx) {
  // A step strip (what is wanted, the way back and on) over a card with
  // the stations, what they need, and the buttons that get it.
  setObjectName(QStringLiteral("caseDownloads"));
  strip_ = new StepStrip(this);
  card_ = new Card(this);
  card_->setObjectName(QStringLiteral("guideCard"));
  card_->setIcon(QStringLiteral("tdvms"));
  card_->setBodyMargins(0);

  body_ = new QWidget(card_);
  table_ = new QTableWidget(body_);
  table_->setObjectName(QStringLiteral("guideStations"));
  table_->setColumnCount(ColumnCount);
  table_->verticalHeader()->hide();
  table_->setShowGrid(false);
  table_->setSelectionMode(QAbstractItemView::NoSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft |
                                                  Qt::AlignVCenter);
  table_->setFocusPolicy(Qt::NoFocus);
  table_->setFrameShape(QFrame::NoFrame);
  summary_ = new QLabel(body_);
  summary_->setObjectName(QStringLiteral("guideSummary"));
  summary_->setWordWrap(true);
  mailNote_ = new QLabel(body_);
  mailNote_->setObjectName(QStringLiteral("guideMailbox"));
  mailNote_->setWordWrap(true);
  mailButton_ = new QPushButton(body_);
  mailButton_->setObjectName(QStringLiteral("guideMailboxSetup"));
  why_ = new QLabel(body_);
  why_->setObjectName(QStringLiteral("guideWhy"));
  why_->setWordWrap(true);
  done_ = new QLabel(body_);
  done_->setObjectName(QStringLiteral("guideDone"));
  done_->setWordWrap(true);
  go_ = new QPushButton(body_);
  go_->setObjectName(QStringLiteral("guideGo"));
  stop_ = new QPushButton(body_);
  stop_->setObjectName(QStringLiteral("guideStop"));
  retry_ = new QPushButton(body_);
  retry_->setObjectName(QStringLiteral("guideRetry"));

  cases_ = new QPushButton(this);
  cases_->setObjectName(QStringLiteral("guideCases"));
  ui::setLook(cases_, ui::Look::Outline);
  recipes_ = new QPushButton(this);
  recipes_->setObjectName(QStringLiteral("guideRecipes"));
  ui::setLook(recipes_, ui::Look::Dark);
  dismiss_ = new QPushButton(this);
  dismiss_->setObjectName(QStringLiteral("guideDismiss"));
  strip_->addWidget(dismiss_);
  strip_->addWidget(cases_);
  strip_->addWidget(recipes_);

  // Under the table: what it costs and what is needed (left), the buttons
  // (right).
  ui::setLook(retry_, ui::Look::Outline);
  ui::setLook(stop_, ui::Look::Outline);
  auto *mailRow = new QHBoxLayout;
  mailRow->addWidget(mailNote_, 1);
  mailRow->addWidget(mailButton_);
  auto *notes = new QVBoxLayout;
  notes->setSpacing(6);
  notes->addWidget(summary_);
  notes->addLayout(mailRow);
  notes->addWidget(done_);
  notes->addWidget(why_);
  auto *buttons = new QHBoxLayout;
  buttons->setSpacing(8);
  buttons->addWidget(retry_);
  buttons->addWidget(stop_);
  buttons->addWidget(go_);
  auto *under = new QHBoxLayout;
  under->setContentsMargins(20, 14, 20, 16);
  under->setSpacing(20);
  under->addLayout(notes, 1);
  under->addLayout(buttons);
  auto *bodyLayout = new QVBoxLayout(body_);
  bodyLayout->setContentsMargins(0, 0, 0, 0);
  bodyLayout->setSpacing(0);
  bodyLayout->addWidget(table_);
  bodyLayout->addLayout(under);
  card_->body()->addWidget(body_);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(14);
  layout->addWidget(strip_);
  layout->addWidget(card_);

  connect(go_, &QPushButton::clicked, this, [this] {
    api::Error e;
    service().downloadGuide(nullptr, &e);
  });
  connect(stop_, &QPushButton::clicked, this,
          [this] { service().stopGuide(); });
  connect(retry_, &QPushButton::clicked, this,
          [this] { service().retryGuide(); });
  connect(mailButton_, &QPushButton::clicked, this,
          &CaseDownloads::mailboxRequested);
  connect(dismiss_, &QPushButton::clicked, this, &CaseDownloads::dismiss);
  connect(cases_, &QPushButton::clicked, this, [this] {
    if (!ctx_.nav)
      return;
    QVariantMap args;
    if (ctx_.study && ctx_.study->isOpen())
      for (const study::Case &c : ctx_.study->study().cases)
        if (c.name == caseName())
          args.insert(QStringLiteral("case"), c.id);
    ctx_.nav->show(QStringLiteral("cases"), args);
  });
  connect(recipes_, &QPushButton::clicked, this, [this] {
    if (ctx_.nav)
      ctx_.nav->show(QStringLiteral("runs"));
  });
  api::TdvmsService *svc = &service();
  connect(svc, &api::TdvmsService::guideChanged, this, [this] {
    fillTable();
    updateTexts();
  });
  connect(svc, &api::TdvmsService::guideModeChanged, this,
          &CaseDownloads::modeChanged);
  connect(svc, &api::TdvmsService::guideRunningChanged, this,
          &CaseDownloads::runningChanged);
  connect(svc, &api::TdvmsService::guideDismissed, this,
          &CaseDownloads::dismissed);
  // Brought up to date with the study, its index and the requests.
  service().refreshGuide();
}

api::TdvmsService &CaseDownloads::service() const { return ctx_.api->tdvms(); }

void CaseDownloads::setHooks(const Hooks &hooks) { service().setHooks(hooks); }

void CaseDownloads::setPortalStations(const QList<CatalogStation> &stations) {
  service().setPortalStations(stations);
}

void CaseDownloads::setFdsnDefaults(const QString &s, const QString &channels) {
  service().setFdsnDefaults(s, channels);
}

void CaseDownloads::setCase(const QString &name, const QStringList &stations,
                            const QDateTime &from, const QDateTime &to,
                            const QString &network) {
  service().setCase(name, stations, from, to, network);
}

void CaseDownloads::setSpans(const QMap<QString, Spans> &perStation) {
  service().setSpans(perStation);
}

void CaseDownloads::setStations(const QStringList &stations) {
  service().setStations(stations);
}

void CaseDownloads::dismiss() { service().dismiss(); }

CaseDownloads::Planned CaseDownloads::plan() { return service().planGuide(); }

void CaseDownloads::start() { service().startGuide(); }

void CaseDownloads::refresh() { service().refreshGuide(); }

QStringList CaseDownloads::stations() const {
  return service().guide().stations;
}

CaseDownloads::Mode CaseDownloads::mode() const {
  return service().guide().mode;
}

bool CaseDownloads::running() const { return service().guideRunning(); }

bool CaseDownloads::portalRunning() const {
  return service().guidePortalRunning();
}

QString CaseDownloads::blockedReason() const {
  return service().guide().blocked;
}

Campaign CaseDownloads::download() const { return service().download(); }

QString CaseDownloads::caseName() const { return service().guide().caseName; }

// --- showing it
// -----------------------------------------------------------------

void CaseDownloads::fillTable() {
  const api::TdvmsGuide &g = service().guide();
  const QSignalBlocker block(table_);
  table_->setRowCount(int(g.rows.size()));
  for (int i = 0; i < int(g.rows.size()); ++i) {
    const api::TdvmsGuideRow &r = g.rows[i];
    auto *name = new QTableWidgetItem(
        r.network.isEmpty() ? r.code : r.network + QLatin1Char('.') + r.code);
    name->setData(Qt::UserRole, r.code);
    if (!r.nameTip.isEmpty())
      name->setToolTip(ui::helpText(r.nameTip));
    table_->setItem(i, Station, name);

    auto *haveItem = new QTableWidgetItem(r.haveText);
    if (!r.haveTip.isEmpty())
      haveItem->setToolTip(ui::helpText(r.haveTip));
    table_->setItem(i, Have, haveItem);

    auto *from = qobject_cast<QComboBox *>(table_->cellWidget(i, From));
    if (!from) {
      from = new QComboBox(table_);
      from->addItem(QString(), int(Source::Portal));
      from->addItem(QString(), int(Source::Fdsn));
      from->addItem(QString(), int(Source::None));
      table_->setCellWidget(i, From, from);
      connect(from, &QComboBox::activated, this, [this, from](int index) {
        sourceChosen(from->property("code").toString(), index);
      });
    }
    {
      const QSignalBlocker quiet(from);
      from->setProperty("code", r.code);
      from->setObjectName(QStringLiteral("guideFrom_") + r.code);
      from->setItemText(0, tr("AFAD portal"));
      from->setItemText(1, tr("FDSN service"));
      from->setItemText(2, tr("Do not download"));
      from->setCurrentIndex(from->findData(int(r.source)));
      from->setEnabled(!g.running);
      ui::setHelp(from, g.sourceHelp);
    }

    auto *toGetItem = new QTableWidgetItem(r.toGet);
    if (!r.toGetTip.isEmpty())
      toGetItem->setToolTip(ui::helpText(r.toGetTip));
    table_->setItem(i, ToGet, toGetItem);

    auto *state = new QTableWidgetItem(r.state);
    if (!r.stateTip.isEmpty())
      state->setToolTip(ui::helpText(r.stateTip));
    table_->setItem(i, State, state);
  }
  // As tall as its rows, up to a handful; more scroll.
  int height = table_->horizontalHeader()->sizeHint().height() + 6;
  for (int i = 0; i < table_->rowCount(); ++i)
    height += table_->rowHeight(i);
  table_->setFixedHeight(std::clamp(height, 70, 230));
  table_->resizeColumnToContents(Station);
  table_->resizeColumnToContents(Have);
  table_->resizeColumnToContents(ToGet);
  table_->setColumnWidth(From, 170);
  // A heading is never cut off (bold, and longer in some languages).
  for (int c : {int(Station), int(Have), int(ToGet)}) {
    const QString heading =
        table_->model()->headerData(c, Qt::Horizontal).toString();
    QFont bold = table_->horizontalHeader()->font();
    bold.setBold(true);
    const int need = QFontMetrics(bold).horizontalAdvance(heading) + 28;
    if (table_->columnWidth(c) < need)
      table_->setColumnWidth(c, need);
  }
}

void CaseDownloads::sourceChosen(const QString &code, int index) {
  auto *from = qobject_cast<QComboBox *>(sender());
  if (!from)
    for (int i = 0; i < table_->rowCount(); ++i)
      if (auto *box = qobject_cast<QComboBox *>(table_->cellWidget(i, From));
          box && box->property("code").toString() == code)
        from = box;
  if (!from || index < 0)
    return;
  service().setSource(code, Source(from->itemData(index).toInt()));
}

void CaseDownloads::updateTexts() {
  const api::TdvmsGuide &g = service().guide();
  const bool guide = guiding();
  setVisible(g.mode != Mode::Off);
  card_->setVisible(guide);
  body_->setVisible(guide);
  go_->setVisible(guide);
  stop_->setVisible(guide);
  dismiss_->setVisible(g.mode == Mode::Case);
  recipes_->setVisible(guide);
  if (!guide)
    retry_->setVisible(false);
  cases_->setEnabled(ctx_.nav != nullptr);
  recipes_->setEnabled(ctx_.nav != nullptr);

  if (g.mode == Mode::Idle) {
    strip_->setTitle(g.title);
    strip_->setHint(g.hint);
    cases_->setText(tr("Go to Cases"));
    return;
  }
  if (!guide)
    return;
  card_->setTitle(g.cardTitle);
  strip_->setTitle(g.title);
  strip_->setHint(g.hint);
  card_->setHint(g.cardHint);
  table_->setHorizontalHeaderLabels({tr("Station"), tr("In the study"),
                                     tr("Get it from"), tr("Still to get"),
                                     tr("Download")});

  summary_->setText(g.summary);
  summary_->setVisible(!g.summary.isEmpty());
  summary_->setToolTip(ui::helpText(g.summaryTip));

  // The mailbox: only AFAD needs it.
  const bool needsMail = !g.mailNote.isEmpty();
  mailNote_->setVisible(needsMail);
  mailButton_->setVisible(needsMail);
  if (needsMail) {
    mailNote_->setText(g.mailNote);
    mailButton_->setText(g.mailButton);
    ui::setPrimary(mailButton_, !g.mailboxReady && g.newDays + g.openDays == 0);
  }

  go_->setText(g.goText);
  go_->setEnabled(g.blocked.isEmpty() && !g.running);
  ui::setPrimary(go_, go_->isEnabled());
  stop_->setText(tr("Stop"));
  stop_->setEnabled(g.running);
  retry_->setText(tr("Retry failed"));
  retry_->setVisible(g.failed > 0);
  retry_->setEnabled(!g.running && g.holdsStudy);
  why_->setText(g.why);
  done_->setText(g.finished);
  done_->setVisible(!g.finished.isEmpty() && !g.running);
  // How the download ended says it already; no second line under it.
  why_->setVisible(!why_->text().isEmpty() && !done_->isVisibleTo(this));
  cases_->setText(tr("← Back to Cases"));
  recipes_->setText(tr("Next: recipes →"));
  dismiss_->setText(tr("Dismiss"));

  go_->setToolTip(ui::helpText(
      tr("Writes the requests for every station in the table, files what "
         "arrives under the study's downloads folder, adds that folder to "
         "the study's waveform folders and starts the transfers as jobs.")));
  stop_->setToolTip(ui::helpText(
      tr("Stops the transfers. What was not fetched stays asked for and is "
         "taken up when you press the button again.")));
  retry_->setToolTip(ui::helpText(
      tr("Puts the failed requests of these stations back in line and "
         "starts the download again.")));
  mailButton_->setToolTip(ui::helpText(
      tr("The login of the mailbox AFAD's e-mails arrive in (IMAP server, "
         "user, password). It is kept on this computer only.")));
  cases_->setToolTip(ui::helpText(
      tr("Opens the Cases page on this case, where the Waveforms column "
         "shows what the study has once the new files are read.")));
  recipes_->setToolTip(ui::helpText(
      tr("Opens the Runs page, the next step: choosing what to compute on "
         "the cases.")));
  dismiss_->setToolTip(ui::helpText(
      tr("Closes this panel. Requests already made stay; an unfinished "
         "download is offered again.")));
}

void CaseDownloads::retranslate() { updateTexts(); }

void CaseDownloads::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    // The service's words are in the language of the moment: ask again.
    if (ctx_.api)
      service().refreshGuide();
    fillTable();
    retranslate();
  }
  QFrame::changeEvent(e);
}

} // namespace skg
