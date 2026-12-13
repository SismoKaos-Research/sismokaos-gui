#include "modules/tdvms/tdvmsmodule.h"
#include "modules/tdvms/stationmap.h"

#include "core/ui.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QSplitter>
#include <QStyle>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <QScrollArea>
#include <QShowEvent>

#include "api/backend.h"
#include "api/jobsservice.h"
#include "api/tdvmsservice.h"
#include "core/card.h"
#include "core/pill.h"
#include "jobs/jobmodel.h"
#include "modules/tdvms/casedownloads.h"
#include "modules/tdvms/coveragepane.h"
#include "modules/tdvms/fdsnpane.h"
#include "modules/tdvms/ledgermodel.h"
#include "modules/tdvms/mailboxdialog.h"
#include "modules/tdvms/plandialog.h"
#include "study/activecase.h"
#include "study/store.h"
#include "studyui/contextbar.h"
#include "tdvms/guide.h"
#include "tdvms/report.h"
#include "tdvms/settings.h"
#include <QFrame>
#include <QSignalBlocker>
#include <algorithm>

namespace skg {

using namespace tdvms;

QWidget *TdvmsModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new TdvmsWidget(ctx, parent);
}

TdvmsWidget::TdvmsWidget(AppContext ctx, QWidget *parent)
    : QWidget(parent), ctx_(ctx) {
  // --- top bar: root and campaign ---------------------------------------
  root_ = new QLineEdit(this);
  rootBrowse_ = new QPushButton(this);
  campaign_ = new QComboBox(this);
  campaign_->setMinimumWidth(180);
  campaign_->setObjectName(QStringLiteral("dataCampaign"));
  newCampaign_ = new QPushButton(this);
  plan_ = new QPushButton(this);
  plan_->setObjectName(QStringLiteral("dataPlan"));
  ingest_ = new QPushButton(this);
  refresh_ = new QPushButton(this);
  catalogs_ = new QPushButton(this);
  dates_ = new QPushButton(this);
  dates_->setObjectName(QStringLiteral("dataStationDates"));
  topBar_ = new QWidget(this);
  auto *top = new QHBoxLayout(topBar_);
  top->setContentsMargins(0, 0, 0, 0);
  top->addWidget(root_, 1);
  top->addWidget(rootBrowse_);
  top->addSpacing(12);
  top->addWidget(campaign_);
  top->addWidget(newCampaign_);
  top->addWidget(plan_);
  top->addWidget(ingest_);
  top->addWidget(refresh_);
  top->addWidget(catalogs_);
  top->addWidget(dates_);

  // --- what a case wants (hidden until the Cases page asks) --------------
  wantedBar_ = new QFrame(this);
  wantedBar_->setObjectName(QStringLiteral("wantedBar"));
  wantedText_ = new QLabel(wantedBar_);
  wantedText_->setObjectName(QStringLiteral("wantedText"));
  wantedStation_ = new QComboBox(wantedBar_);
  wantedStation_->setObjectName(QStringLiteral("wantedStation"));
  wantedPlan_ = new QPushButton(wantedBar_);
  wantedPlan_->setObjectName(QStringLiteral("wantedPlan"));
  wantedFdsn_ = new QPushButton(wantedBar_);
  wantedFdsn_->setObjectName(QStringLiteral("wantedFdsn"));
  wantedClose_ = new QPushButton(wantedBar_);
  auto *wantedLayout = new QHBoxLayout(wantedBar_);
  wantedLayout->setContentsMargins(0, 0, 0, 0);
  wantedLayout->addWidget(wantedText_, 1);
  wantedLayout->addWidget(wantedStation_);
  wantedLayout->addWidget(wantedPlan_);
  wantedLayout->addWidget(wantedFdsn_);
  wantedLayout->addWidget(wantedClose_);
  wantedBar_->hide();
  // --- the guided way: what a case needs, in one step ----------------------
  guide_ = new CaseDownloads(ctx_, this);
  advanced_ = new QPushButton(this);
  advanced_->setObjectName(QStringLiteral("dataAdvanced"));
  advanced_->setCheckable(true);
  advanced_->setFlat(true);
  why_ = new QLabel(this);
  why_->setObjectName(QStringLiteral("dataWhy"));
  why_->setWordWrap(true);
  showJobs_ = new QPushButton(this);
  showJobs_->setObjectName(QStringLiteral("showJobs"));

  // --- left: run controls and status -----------------------------------
  address_ = new QLineEdit(this);
  slots_ = new QSpinBox(this);
  slots_->setRange(1, 64);
  interval_ = new QSpinBox(this);
  interval_->setRange(10, 3600);
  interval_->setValue(60);
  interval_->setSuffix(tr(" s"));
  exitWhenDone_ = new QCheckBox(this);
  dryRun_ = new QCheckBox(this);
  once_ = new QCheckBox(this);
  mailbox_ = new QPushButton(this);
  start_ = new QPushButton(this);
  start_->setObjectName(QStringLiteral("dataFetch"));
  stop_ = new QPushButton(this);
  runNote_ = new QLabel(this);
  runNote_->setWordWrap(true);
  auto *runBox = new QGroupBox(this);
  runBox->setObjectName(QStringLiteral("runBox"));
  auto *form = new QFormLayout(runBox);
  form->addRow(tr("Address"), address_);
  form->addRow(tr("Slots"), slots_);
  form->addRow(tr("Interval"), interval_);
  form->addRow(QString(), exitWhenDone_);
  form->addRow(QString(), once_);
  form->addRow(QString(), dryRun_);
  auto *runButtons = new QHBoxLayout;
  runButtons->addWidget(mailbox_);
  runButtons->addStretch(1);
  runButtons->addWidget(start_);
  runButtons->addWidget(stop_);
  form->addRow(runButtons);
  form->addRow(runNote_);
  auto *jobsRow = new QHBoxLayout;
  jobsRow->addWidget(showJobs_);
  jobsRow->addStretch(1);
  form->addRow(jobsRow);
  status_ = new QPlainTextEdit(this);
  status_->setReadOnly(true);
  status_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  auto *left = new QWidget(this);
  left_ = left;
  auto *leftLayout = new QVBoxLayout(left);
  leftLayout->setContentsMargins(0, 0, 0, 0);
  leftLayout->addWidget(runBox);
  leftLayout->addWidget(status_, 1);

  // --- right: chunks, coverage, fdsn -----------------------------------
  ledger_ = new LedgerModel(this);
  filter_ = new QSortFilterProxyModel(this);
  filter_->setSourceModel(ledger_);
  filter_->setFilterKeyColumn(LedgerModel::State);
  stateFilter_ = new QComboBox(this);
  table_ = new QTableView(this);
  table_->setModel(filter_);
  table_->setSortingEnabled(true);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->verticalHeader()->hide();
  table_->horizontalHeader()->setSectionResizeMode(LedgerModel::Note,
                                                   QHeaderView::Stretch);
  table_->setContextMenuPolicy(Qt::CustomContextMenu);
  reset_ = new QPushButton(this);
  auto *chunkBar = new QHBoxLayout;
  chunkBar->addWidget(stateFilter_);
  chunkBar->addStretch(1);
  chunkBar->addWidget(reset_);
  auto *chunks = new QWidget(this);
  auto *chunksLayout = new QVBoxLayout(chunks);
  chunksLayout->setContentsMargins(0, 0, 0, 0);
  chunksLayout->addLayout(chunkBar);
  chunksLayout->addWidget(table_, 1);
  coverage_ = new CoveragePane(&svc(), this);
  fdsn_ = new FdsnPane(&svc(), this);
  tabs_ = new QTabWidget(this);
  tabs_->addTab(chunks, QString());
  tabs_->addTab(coverage_, QString());
  tabs_->addTab(fdsn_, QString());
  stationMap_ = new StationPickMap(ctx_.theme, this);
  stationMap_->setObjectName(QStringLiteral("stationMap"));
  // No list: the map still shows what is chosen by name in its summary.
  updateMapStations();
  tabs_->addTab(stationMap_, QString());

  auto *split = new QSplitter(Qt::Horizontal, this);
  split->addWidget(left);
  split->addWidget(tabs_);
  split->setStretchFactor(0, 1);
  split->setStretchFactor(1, 3);
  ui::persistSplitter(split, ctx_.settings, QStringLiteral("tdvms/split"));
  split_ = split;
  // The whole of the expert view on a card of its own: under the guided
  // panel it opens with "All downloads (advanced)"; without a study it is
  // the page.
  advancedCard_ = new Card(this);
  advancedCard_->setObjectName(QStringLiteral("dataAdvancedCard"));
  advancedCard_->setBodyMargins(14);
  auto *advancedRow = new QHBoxLayout;
  advancedRow->addWidget(advanced_);
  advancedRow->addStretch(1);
  auto *card = advancedCard_->body();
  card->addLayout(advancedRow);
  card->addWidget(wantedBar_);
  card->addWidget(topBar_);
  card->addWidget(why_);
  card->addWidget(split, 1);
  auto *content = new QWidget(this);
  content->setObjectName(QStringLiteral("dataContent"));
  pageLayout_ = new QVBoxLayout(content);
  pageLayout_->setContentsMargins(0, 0, 0, 0);
  pageLayout_->setSpacing(14);
  pageLayout_->addWidget(guide_);
  pageLayout_->addWidget(advancedCard_, 1);
  pageLayout_->addStretch(0);
  // In a short window the page scrolls instead of squeezing the tables.
  auto *scroll = new QScrollArea(this);
  scroll->setObjectName(QStringLiteral("dataScroll"));
  scroll->setWidget(content);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(scroll);
  address_->installEventFilter(this);

  // --- behaviour ----------------------------------------------------------
  connect(rootBrowse_, &QPushButton::clicked, this, &TdvmsWidget::chooseRoot);
  connect(root_, &QLineEdit::editingFinished, this,
          [this] { setRoot(root_->text()); });
  connect(campaign_, &QComboBox::currentIndexChanged, this,
          &TdvmsWidget::selectCampaign);
  connect(newCampaign_, &QPushButton::clicked, this, &TdvmsWidget::newCampaign);
  connect(plan_, &QPushButton::clicked, this, &TdvmsWidget::plan);
  connect(wantedPlan_, &QPushButton::clicked, this, &TdvmsWidget::plan);
  connect(wantedFdsn_, &QPushButton::clicked, this, [this] {
    applyWanted();
    tabs_->setCurrentWidget(fdsn_);
  });
  connect(wantedStation_, &QComboBox::currentIndexChanged, this,
          &TdvmsWidget::applyWanted);
  connect(wantedStation_, &QComboBox::currentIndexChanged, this,
          &TdvmsWidget::updateStationMap);
  connect(wantedClose_, &QPushButton::clicked, this, [this] {
    svc().clearWanted();
    wantedBar_->hide();
    stationMap_->clearCase();
    updateStationMap();
  });
  connect(guide_, &CaseDownloads::dismissed, this, [this] {
    {
      const QSignalBlocker block(wantedStation_);
      wantedStation_->clear();
    }
    // The forms let go of the case too.
    fdsn_->prefill(QString(), QString(), QDate(), QDate());
    stationMap_->clearCase();
    updateStationMap();
    updateMode();
  });
  connect(guide_, &CaseDownloads::modeChanged, this, &TdvmsWidget::updateMode);
  connect(guide_, &CaseDownloads::runningChanged, this, [this] {
    if (guide_->running())
      ticker_->start();
    else if (!running())
      ticker_->stop();
    reloadLedger();
    fdsn_->reload();
    updateControls();
  });
  connect(guide_, &CaseDownloads::mailboxRequested, this,
          &TdvmsWidget::mailbox);
  connect(&svc(), &api::TdvmsService::downloadChanged, this,
          [this](const QString &ledger) {
            showDownload(campaignForLedger(ledger));
          });
  // A run or a pull started or ended; a ledger was written; the station
  // list or its dates were fetched again; a run wants attention.
  connect(&svc(), &api::TdvmsService::runChanged, this, [this] {
    if (running() || guide_->running())
      ticker_->start();
    else
      ticker_->stop();
    reloadLedger();
    updateControls();
  });
  connect(&svc(), &api::TdvmsService::ledgerChanged, this,
          [this](const QString &ledger) {
            if (ledger == current().ledgerPath)
              reloadLedger();
          });
  connect(&svc(), &api::TdvmsService::stationsChanged, this, [this] {
    updateMapStations();
    updateStationMap();
  });
  connect(&svc(), &api::TdvmsService::notice, this,
          &TdvmsWidget::notifyDesktop);
  connect(advanced_, &QPushButton::toggled, this, &TdvmsWidget::updateMode);
  connect(fdsn_, &FdsnPane::defaultsChanged, this, [this] {
    svc().setFdsnDefaults(fdsn_->service(), fdsn_->channels());
  });
  connect(stationMap_, &StationPickMap::toggled, this,
          &TdvmsWidget::toggleStation);
  connect(fdsn_, &FdsnPane::stationChanged, this,
          &TdvmsWidget::updateStationMap);
  connect(showJobs_, &QPushButton::clicked, this, [this] {
    if (!ctx_.nav)
      return;
    QVariantMap args;
    if (const quint64 id = svc().runState().run)
      if (Job *job = ctx_.api->jobs().find(id))
        args.insert(QStringLiteral("job"), ctx_.jobs->rowOf(job));
    ctx_.nav->show(kNavJobsPanel, args);
  });
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if (id != QLatin1String("tdvms"))
                return;
              if (args.contains(QStringLiteral("stations"))) {
                followPending_ = false; // what was asked for wins
                setWanted(args);
              } else if (args.contains(QStringLiteral("station"))) {
                // One station from the Map: no case, no dates.
                followPending_ = false;
                setWanted(stationRequest(args));
                tabs_->setCurrentWidget(stationMap_);
              }
            });
  // With a study open, the guided panel follows the active case of the
  // context bar (as the page is shown, not while it is away).
  if (study::ActiveCase *a = active())
    connect(a, &study::ActiveCase::changed, this, [this] {
      followPending_ = true;
      if (isVisible())
        followActive();
      updateStatus();
    });
  connect(guide_, &CaseDownloads::runningChanged, this,
          &TdvmsWidget::updateStatus);
  if (ctx_.study)
    connect(ctx_.study, &study::StudyStore::changed, this,
            &TdvmsWidget::updateStatus);
  connect(ingest_, &QPushButton::clicked, this, &TdvmsWidget::ingest);
  connect(refresh_, &QPushButton::clicked, this,
          &TdvmsWidget::refreshCampaigns);
  connect(catalogs_, &QPushButton::clicked, this,
          &TdvmsWidget::refreshCatalogs);
  connect(dates_, &QPushButton::clicked, this,
          &TdvmsWidget::refreshStationDates);
  connect(mailbox_, &QPushButton::clicked, this, &TdvmsWidget::mailbox);
  connect(start_, &QPushButton::clicked, this, &TdvmsWidget::startRun);
  connect(stop_, &QPushButton::clicked, this, &TdvmsWidget::stopRun);
  connect(reset_, &QPushButton::clicked, this, &TdvmsWidget::resetSelected);
  connect(table_, &QTableView::customContextMenuRequested, this,
          [this](const QPoint &p) {
            QMenu menu(this);
            menu.addAction(tr("Reset to pending"), this,
                           &TdvmsWidget::resetSelected);
            menu.exec(table_->viewport()->mapToGlobal(p));
          });
  connect(stateFilter_, &QComboBox::currentIndexChanged, this, [this](int i) {
    filter_->setFilterFixedString(
        i <= 0 ? QString() : stateFilter_->itemData(i).toString());
  });
  ticker_ = new QTimer(this);
  ticker_->setInterval(3000);
  connect(ticker_, &QTimer::timeout, this, &TdvmsWidget::reloadLedger);

  retranslate();
  setRoot(svc().root());
  const api::TdvmsMailbox mailbox = svc().mailbox();
  setAddress(mailbox.address);
  svc().setFdsnDefaults(fdsn_->service(), fdsn_->channels());
  updateMode();
  slots_->setValue(mailbox.slotCount);
  updateControls();
}

api::TdvmsService &TdvmsWidget::svc() const { return ctx_.api->tdvms(); }

bool TdvmsWidget::running() const { return svc().runState().run != 0; }

// The portal's stations on the map, against the days wanted.
void TdvmsWidget::updateMapStations() {
  const api::TdvmsWanted &w = svc().wanted();
  stationMap_->setStations(svc().stations(
      w.first,
      w.dayAfterLast.isValid() ? w.dayAfterLast.addDays(-1) : QDate()));
}

// --- campaigns ------------------------------------------------------------

void TdvmsWidget::chooseRoot() {
  const QString dir =
      ui::pickFolder(this, ctx_.settings, QStringLiteral("data/root"),
                     tr("Folder with the campaigns"), root_->text());
  if (!dir.isEmpty())
    setRoot(dir);
}

void TdvmsWidget::setRoot(const QString &root, bool remember) {
  root_->setText(root);
  if (remember)
    svc().setRoot(root);
  refreshCampaigns();
}

// The study's own download in the expert view: its folder becomes the root
// shown (not the one remembered) and it is the campaign selected.
void TdvmsWidget::showDownload(const Campaign &download) {
  if (download.ledgerPath.isEmpty())
    return;
  const QString root = studyDownloadsRoot(ctx_.study->study().dir);
  if (QDir::cleanPath(root_->text()) != QDir::cleanPath(root))
    setRoot(root, false);
  else
    refreshCampaigns();
  const int i = campaign_->findData(download.ledgerPath);
  if (i >= 0 && i != campaign_->currentIndex())
    campaign_->setCurrentIndex(i);
  reloadLedger();
  fdsn_->reload();
  updateControls();
}

QString TdvmsWidget::address() const {
  return address_->hasFocus() ? address_->text().trimmed() : addressValue_;
}

void TdvmsWidget::setAddress(const QString &address) {
  addressValue_ = address.trimmed();
  address_->setText(address_->hasFocus() ? addressValue_
                                         : maskAddress(addressValue_));
}

// The address field shows a mask (this page ends up in screenshots) and
// the address itself only while it is being edited.
bool TdvmsWidget::eventFilter(QObject *o, QEvent *e) {
  if (o == address_) {
    if (e->type() == QEvent::FocusIn)
      address_->setText(addressValue_);
    else if (e->type() == QEvent::FocusOut) {
      addressValue_ = address_->text().trimmed();
      address_->setText(maskAddress(addressValue_));
    }
  }
  return QWidget::eventFilter(o, e);
}

// With a case in hand (or an unfinished download of the study) the page is
// the guided panel and the map; the expert view is one click away.
void TdvmsWidget::updateMode() {
  const bool guided = guide_->guiding();
  const bool expert = !guided || advanced_->isChecked();
  advanced_->setVisible(guided);
  topBar_->setVisible(expert);
  left_->setVisible(expert);
  why_->setVisible(expert && !why_->text().isEmpty());
  for (int i = 0; i < tabs_->count(); ++i)
    tabs_->setTabVisible(i, expert || tabs_->widget(i) == stationMap_);
  if (!expert)
    tabs_->setCurrentWidget(stationMap_);
  // Folded under the guided panel, only the map of the stations stays (a
  // click there adds a station or takes it out).
  split_->setMinimumHeight(expert ? 440 : 300);
  wantedBar_->setVisible(!guided && !svc().wanted().stations.isEmpty());
  advanced_->setText(advanced_->isChecked() ? tr("▾ All downloads (advanced)")
                                            : tr("▸ All downloads (advanced)"));
  updateStatus();
}

// The open study's active case, when the application keeps one.
study::ActiveCase *TdvmsWidget::active() const {
  return ctx_.active ? ctx_.active : study::ActiveCase::of(ctx_.study);
}

void TdvmsWidget::followActive() {
  followPending_ = false;
  // What the Cases page would send for the active case; not while a
  // download goes on, which keeps its case in view.
  if (svc().followActive())
    showWanted();
}

void TdvmsWidget::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  // The active case changed while the page was away, or nothing is asked
  // for yet (an unfinished download is offered first, though).
  const study::ActiveCase *a = active();
  if (followPending_ ||
      (a && guide_->mode() == CaseDownloads::Mode::Idle && a->currentCase()))
    followActive();
  updateStatus();
}

void TdvmsWidget::updateStatus() {
  ContextBar *bar = isVisible() ? ContextBar::forWidget(this) : nullptr;
  if (!bar)
    return;
  int with = 0, of = 0;
  QString text;
  const QString kind = svc().caseStatus(&with, &of, &text);
  if (kind == QLatin1String("none")) {
    bar->setStatus(QString());
    return;
  }
  bar->setStatus(text, kind == QLatin1String("running") ? Pill::Kind::Running
                       : kind == QLatin1String("ok")    ? Pill::Kind::Ok
                       : kind == QLatin1String("partial")
                           ? Pill::Kind::Stale
                           : Pill::Kind::Missing);
}

void TdvmsWidget::refreshCampaigns() {
  const QString keep = campaign_->currentData().toString();
  campaigns_ = api::TdvmsService::campaigns(root_->text());
  campaign_->blockSignals(true);
  campaign_->clear();
  for (const Campaign &c : campaigns_)
    campaign_->addItem(c.name, c.ledgerPath);
  const int idx = campaign_->findData(keep);
  campaign_->setCurrentIndex(idx >= 0 ? idx : (campaigns_.isEmpty() ? -1 : 0));
  campaign_->blockSignals(false);
  selectCampaign(campaign_->currentIndex());
}

Campaign TdvmsWidget::current() const {
  const int i = campaign_->currentIndex();
  return i >= 0 && i < campaigns_.size() ? campaigns_[i] : Campaign{};
}

void TdvmsWidget::selectCampaign(int index) {
  const Campaign c =
      index >= 0 && index < campaigns_.size() ? campaigns_[index] : Campaign{};
  ledger_->setLedgerPath(c.ledgerPath);
  coverage_->setCampaign(c.ledgerPath, c.raw);
  fdsn_->setCampaign(c);
  reloadLedger();
  updateControls();
}

void TdvmsWidget::reloadLedger() {
  const Campaign c = current();
  if (c.ledgerPath.isEmpty()) {
    status_->clear();
    return;
  }
  ledger_->reload();
  const QStringList lines =
      svc().status(c.ledgerPath, address(), slots_->value());
  if (lines.isEmpty()) {
    status_->setPlainText(
        tr("%1 has no chunks yet. Plan a station.").arg(c.ledgerPath));
    return;
  }
  status_->setPlainText(lines.join(QLatin1Char(10)));
}

void TdvmsWidget::newCampaign() {
  bool ok = false;
  const QString name =
      QInputDialog::getText(this, tr("New campaign"),
                            tr("Name (lowercase letters, digits, - and _):"),
                            QLineEdit::Normal, QString(), &ok)
          .trimmed();
  if (!ok || name.isEmpty())
    return;
  const QString target = ui::pickFolder(
      this, ctx_.settings, QStringLiteral("data/campaignTarget"),
      tr("Where to keep the downloads (cancel for the campaign folder)"),
      root_->text());
  Campaign c;
  api::Error e;
  if (!svc().newCampaign(root_->text(), name, target, &c, &e)) {
    QMessageBox::warning(this, tr("New campaign"), e.message);
    return;
  }
  refreshCampaigns();
  campaign_->setCurrentIndex(campaign_->findData(c.ledgerPath));
}

void TdvmsWidget::setWanted(const QVariantMap &args) {
  // With a study open the guided panel takes the case; without one the bar
  // offers the two forms, as before.
  svc().setWanted(QJsonObject::fromVariantMap(args));
  showWanted();
}

void TdvmsWidget::showWanted(int current) {
  const api::TdvmsWanted &w = svc().wanted();
  {
    const QSignalBlocker block(wantedStation_);
    wantedStation_->clear();
    wantedStation_->addItems(w.stations);
    if (current > 0 && current < wantedStation_->count())
      wantedStation_->setCurrentIndex(current);
  }
  wantedBar_->setVisible(!w.stations.isEmpty() && !guide_->guiding());
  retranslate();
  applyWanted();
  updateMapStations();
  // Where a station not in the portal's list stands (from the Map).
  if (w.hasStationPlace && !w.stations.isEmpty())
    stationMap_->setPlace(w.stations.first(), w.stationLat, w.stationLon);
  else
    stationMap_->clearPlace();
  // Where the case is, when the sender said so.
  if (w.hasPlace)
    stationMap_->setCase(w.caseName, w.lat, w.lon, w.zoneKm);
  else
    stationMap_->clearCase();
  updateStationMap();
}

QVariantMap TdvmsWidget::stationRequest(const QVariantMap &args) {
  return api::TdvmsService::stationRequest(QJsonObject::fromVariantMap(args))
      .toVariantMap();
}

// What the map shows as chosen: the stations wanted, and the one typed in
// the FDSN form.
void TdvmsWidget::updateStationMap() {
  const QStringList wanted = svc().wanted().stations;
  QStringList chosen = wanted;
  const QString typed = fdsn_->station();
  if (!typed.isEmpty() && !chosen.contains(typed, Qt::CaseInsensitive))
    chosen << typed;
  if (!planStation_.isEmpty() &&
      !chosen.contains(planStation_, Qt::CaseInsensitive))
    chosen << planStation_;
  stationMap_->setSelected(
      chosen, wanted.isEmpty() ? typed : wantedStation_->currentText());
}

void TdvmsWidget::toggleStation(const QString &code) {
  const QStringList before = svc().wanted().stations;
  const bool listed = before.contains(code, Qt::CaseInsensitive);
  // A station only typed into the FDSN form is taken out of the form, not
  // added to what is wanted.
  const bool typedOnly =
      !listed && fdsn_->station().compare(code, Qt::CaseInsensitive) == 0;
  bool added = false;
  if (!typedOnly)
    added = svc().toggleWanted(code); // the guided list follows
  const QStringList wanted = svc().wanted().stations;
  {
    const QSignalBlocker block(wantedStation_);
    wantedStation_->clear();
    wantedStation_->addItems(wanted);
    if (added)
      wantedStation_->setCurrentIndex(int(wanted.size()) - 1);
  }
  wantedBar_->setVisible(!wanted.isEmpty() && !guide_->guiding());
  retranslate();
  // The forms follow: on the station just chosen, or off the one taken out.
  if (wanted.isEmpty() || typedOnly)
    fdsn_->prefill(wanted.isEmpty() ? QString() : wantedStation_->currentText(),
                   QString(), QDate(), QDate());
  else
    applyWanted();
  updateStationMap();
}

void TdvmsWidget::applyWanted() {
  const api::TdvmsWanted &w = svc().wanted();
  if (w.stations.isEmpty())
    return;
  fdsn_->prefill(wantedStation_->currentText(), w.network, w.first,
                 w.dayAfterLast);
}

bool TdvmsWidget::registerDownloadFolder(const QString &dir) {
  return svc().registerFolder(dir);
}

void TdvmsWidget::plan() {
  const Campaign c = current();
  if (c.ledgerPath.isEmpty())
    return;
  PlanDialog dlg(c.ledgerPath, this);
  // The station being planned shows on the map while the dialog is open.
  connect(&dlg, &PlanDialog::stationPicked, this, [this](const QString &code) {
    planStation_ = code;
    updateStationMap();
  });
  const api::TdvmsWanted &w = svc().wanted();
  if (!w.stations.isEmpty())
    dlg.prefill(wantedStation_->currentText(), w.first, w.dayAfterLast);
  const int answer = dlg.exec();
  planStation_.clear();
  updateStationMap();
  if (answer != QDialog::Accepted)
    return;
  if (dlg.request().station.isEmpty())
    return;
  api::Error e;
  svc().plan(c.ledgerPath, dlg.planRequest(), &e);
}

void TdvmsWidget::ingest() {
  const Campaign c = current();
  if (c.ledgerPath.isEmpty())
    return;
  const QString file =
      ui::pickFile(this, ctx_.settings, QStringLiteral("data/ingest"),
                   tr("Archive to file against its window"),
                   tr("Archives (*.zip *.part);;All files (*)"), c.raw);
  if (file.isEmpty())
    return;
  api::Error e;
  QString message = svc().ingest(c.ledgerPath, file, false, &e);
  // An archive of that name is there already: overwrite it?
  if (e.code == QLatin1String("tdvms.ingest.exists")) {
    if (QMessageBox::question(this, tr("Ingest"), e.message) !=
        QMessageBox::Yes) {
      reloadLedger();
      return;
    }
    e = {};
    message = svc().ingest(c.ledgerPath, file, true, &e);
  }
  if (e.code.isEmpty())
    QMessageBox::information(this, tr("Ingest"), message);
  else
    QMessageBox::warning(this, tr("Ingest"), e.message);
  reloadLedger();
}

void TdvmsWidget::resetSelected() {
  const Campaign c = current();
  const auto rows = table_->selectionModel()->selectedRows();
  if (c.ledgerPath.isEmpty() || rows.isEmpty())
    return;
  QStringList ids;
  for (const QModelIndex &idx : rows)
    ids << ledger_->idAt(filter_->mapToSource(idx).row());
  if (QMessageBox::question(
          this, tr("Reset to pending"),
          tr("Put %n chunk(s) back to pending?\n%1", nullptr, ids.size())
              .arg(ids.join('\n'))) != QMessageBox::Yes)
    return;
  api::Error e;
  svc().resetChunks(c.ledgerPath, ids, &e);
  reloadLedger();
}

// --- running ----------------------------------------------------------------

void TdvmsWidget::startRun() {
  const Campaign c = current();
  if (c.ledgerPath.isEmpty() || running())
    return;
  api::TdvmsRunRequest r;
  r.address = address();
  r.slotCount = slots_->value();
  r.intervalSeconds = interval_->value();
  r.once = once_->isChecked();
  r.exitWhenDone = exitWhenDone_->isChecked();
  r.dryRun = dryRun_->isChecked();
  api::Error e;
  quint64 id = svc().run(c.ledgerPath, r, false, &e);
  // No mailbox: nothing would be downloaded. Submit anyway?
  if (!id && e.code == QLatin1String("tdvms.noMailbox")) {
    if (QMessageBox::question(this, tr("Run"), e.message) != QMessageBox::Yes)
      return;
    e = {};
    id = svc().run(c.ledgerPath, r, true, &e);
  }
  if (!id) {
    QMessageBox::warning(this, tr("Run"), e.message);
    return;
  }
  ticker_->start();
  updateControls();
}

void TdvmsWidget::stopRun() { svc().stopRun(); }

void TdvmsWidget::mailbox() {
  MailboxDialog dlg(&svc(), this);
  if (dlg.exec() == QDialog::Accepted) {
    const api::TdvmsMailbox m = svc().mailbox();
    if (address().isEmpty())
      setAddress(m.address);
    slots_->setValue(m.slotCount);
    reloadLedger();
  }
}

void TdvmsWidget::refreshCatalogs() {
  api::Error e;
  svc().refreshCatalogs(&e);
}

void TdvmsWidget::refreshStationDates() {
  const api::TdvmsService::DatesInfo info =
      api::TdvmsService::stationDatesInfo();
  QMessageBox box(this);
  box.setIcon(QMessageBox::Question);
  box.setWindowTitle(tr("Station dates"));
  box.setText(tr("Opening and closing dates are known for %1 of %2 "
                 "stations.")
                  .arg(info.known)
                  .arg(info.total));
  box.setInformativeText(
      tr("They are read from AFAD's station page (deprem.afad.gov.tr/"
         "stations), one station per request, a second and a half apart. "
         "Asking for the %1 without dates takes about %2 min; many of them "
         "are not on that page and stay without. Asking for all again takes "
         "about %3 min. The job can be stopped in the Jobs panel; what it "
         "learned up to then is kept.")
          .arg(info.total - info.known)
          .arg(info.missingMinutes)
          .arg(info.allMinutes));
  QPushButton *missing =
      box.addButton(tr("Those without dates"), QMessageBox::AcceptRole);
  QPushButton *all = box.addButton(tr("All again"), QMessageBox::ActionRole);
  box.addButton(QMessageBox::Cancel);
  box.setDefaultButton(missing);
  box.exec();
  if (box.clickedButton() != missing && box.clickedButton() != all)
    return;
  // When it ends the map and the guide follow (stationsChanged).
  api::Error e;
  svc().refreshStationDates(box.clickedButton() == all, &e);
}

void TdvmsWidget::notifyDesktop(const QString &title, const QString &body,
                                bool urgent) {
  if (!tray_ && QSystemTrayIcon::isSystemTrayAvailable()) {
    tray_ = new QSystemTrayIcon(style()->standardIcon(QStyle::SP_DriveNetIcon),
                                this);
    tray_->show();
  }
  if (tray_)
    tray_->showMessage(title, body,
                       urgent ? QSystemTrayIcon::Warning
                              : QSystemTrayIcon::Information,
                       10000);
}

void TdvmsWidget::updateControls() {
  const bool have = !current().ledgerPath.isEmpty();
  for (QWidget *w : std::initializer_list<QWidget *>{plan_, ingest_, reset_})
    w->setEnabled(have);
  const api::TdvmsRunState state = svc().runState();
  const bool isRunning = state.run != 0;
  const bool guidedRun = state.guidePortal;
  start_->setEnabled(have && !isRunning && !guidedRun);
  stop_->setEnabled(isRunning);
  for (QWidget *w : std::initializer_list<QWidget *>{
           address_, slots_, interval_, exitWhenDone_, once_, dryRun_})
    w->setEnabled(!isRunning);
  const api::TdvmsMailbox m = svc().mailbox();
  QString note =
      isRunning ? tr("Running. Progress and output are in the Jobs panel.")
                : (m.complete ? tr("Mailbox: %1").arg(maskAddress(m.user))
                              : tr("No mailbox credentials set (Mailbox…)."));
  if (!state.registered.isEmpty())
    note +=
        QLatin1Char(10) + tr("%1 is now one of the study's waveform folders.")
                              .arg(state.registered);
  runNote_->setText(note);
  showJobs_->setEnabled(ctx_.nav != nullptr);
  wantedPlan_->setEnabled(have);
  // Why buttons are off, said on the page and not left to be guessed.
  QStringList why;
  if (!have)
    why << tr("Plan station, Ingest archive, Reset and Fetch need a "
              "campaign: choose one in the list above, or make one with "
              "New campaign…. For a case of the open study, the panel at "
              "the top does all of this in one step.");
  else if (isRunning)
    why << tr("A run is in progress: Fetch and the run settings are off "
              "until it ends or you press Stop.");
  else if (guidedRun)
    why << tr("The study's download is asking AFAD with this mailbox "
              "address: Fetch is off until it ends.");
  if (!isRunning && have)
    why << tr("Stop is off because nothing is running.");
  why_->setText(why.join(QLatin1Char(' ')));
  why_->setVisible(!why_->text().isEmpty() && topBar_->isVisibleTo(this));
  if (!svc().wanted().stations.isEmpty() && !have && !guide_->guiding())
    wantedPlan_->setToolTip(ui::helpText(
        tr("Plan from AFAD needs a campaign: open or create one below.")));
}

void TdvmsWidget::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void TdvmsWidget::retranslate() {
  ui::setEmptyHint(table_,
                   tr("No campaign open.\nChoose a data folder, then New "
                      "campaign… to plan the stations and dates to download."));
  root_->setPlaceholderText(tr("folder holding the campaigns"));
  rootBrowse_->setText(QStringLiteral("…"));
  newCampaign_->setText(tr("New campaign…"));
  plan_->setText(tr("Plan station…"));
  ingest_->setText(tr("Ingest archive…"));
  showJobs_->setText(tr("Show in the Jobs panel"));
  showJobs_->setToolTip(ui::helpText(
      tr("Opens the Jobs panel at the bottom of the window, where every "
         "download shows its progress and its full log.")));
  const api::TdvmsWanted &w = svc().wanted();
  if (!w.stations.isEmpty()) {
    const QString period =
        w.first.isValid() && w.dayAfterLast.isValid()
            ? tr("%1 to %2")
                  .arg(w.first.toString(Qt::ISODate),
                       w.dayAfterLast.addDays(-1).toString(Qt::ISODate))
            : QString();
    wantedText_->setText(
        period.isEmpty()
            ? tr("Stations chosen on the map: %n. Set the period in the "
                 "form you use.",
                 nullptr, int(w.stations.size()))
        : w.caseName.isEmpty()
            ? tr("Waveforms wanted: %n station(s), %1", nullptr,
                 int(w.stations.size()))
                  .arg(period)
            : tr("Waveforms wanted for %1: %n station(s), %2", nullptr,
                 int(w.stations.size()))
                  .arg(w.caseName, period));
  }
  if (!w.stations.isEmpty() && current().ledgerPath.isEmpty())
    wantedText_->setText(
        wantedText_->text() + QLatin1Char(' ') +
        tr("Plan from AFAD needs a campaign: open or create one below."));
  advanced_->setToolTip(ui::helpText(
      tr("Shows every download with its requests, the run settings, the "
         "coverage view and the FDSN form: the expert view of this page.")));
  wantedPlan_->setText(tr("Plan from AFAD…"));
  wantedFdsn_->setText(tr("Fill the FDSN form"));
  wantedClose_->setText(tr("Dismiss"));
  ui::setHelp(wantedStation_,
              tr("The station of the case to download next. The plan dialog "
                 "and the FDSN form start on it and on the case's span."));
  wantedPlan_->setToolTip(ui::helpText(
      tr("Opens the plan dialog on this station and the case's span, to "
         "request the archives from AFAD's portal.")));
  wantedFdsn_->setToolTip(ui::helpText(
      tr("Puts this station and the case's span into the FDSN tab, to pull "
         "the days from an FDSN service.")));
  advanced_->setText(advanced_->isChecked() ? tr("▾ All downloads (advanced)")
                                            : tr("▸ All downloads (advanced)"));
  refresh_->setText(tr("Refresh"));
  catalogs_->setText(tr("Refresh catalogs"));
  dates_->setText(tr("Station dates…"));
  findChild<QGroupBox *>(QStringLiteral("runBox"))->setTitle(tr("Run"));
  exitWhenDone_->setText(tr("stop when every chunk has an outcome"));
  once_->setText(tr("one cycle only"));
  dryRun_->setText(tr("dry run (no mail flagged, no submissions)"));
  mailbox_->setText(tr("Mailbox…"));
  start_->setText(tr("Fetch"));
  ui::setPrimary(start_);
  status_->setPlaceholderText(tr("The run log appears here."));
  stop_->setText(tr("Stop"));
  reset_->setText(tr("Reset to pending"));
  tabs_->setTabText(0, tr("Chunks"));
  tabs_->setTabText(1, tr("Coverage"));
  tabs_->setTabText(2, tr("FDSN"));
  tabs_->setTabText(3, tr("Map"));
  tabs_->setTabToolTip(
      3, ui::helpText(tr("Where the stations are: every station of the "
                         "portal, and the ones chosen for download. Click a "
                         "station to choose it or take it out.")));
  const int keep = stateFilter_->currentIndex();
  stateFilter_->blockSignals(true);
  stateFilter_->clear();
  stateFilter_->addItem(tr("all states"), QString());
  for (const QString &s : kStateOrder)
    stateFilter_->addItem(s, s);
  stateFilter_->setCurrentIndex(std::max(0, keep));
  stateFilter_->blockSignals(false);

  ui::setHelp({root_, rootBrowse_},
              tr("The folder that holds your download campaigns. Each "
                 "campaign is a sub-folder under campaigns/ with its ledger "
                 "(the list of requests) and the downloaded archives."));
  ui::setHelp(campaign_, tr("The campaign shown and run: one set of "
                            "stations and time windows to download."));
  newCampaign_->setToolTip(ui::helpText(
      tr("Starts a campaign: a name and, if the archives should go to "
         "another disk, the download folder.")));
  plan_->setToolTip(ui::helpText(
      tr("Adds chunks to the campaign: a station and the time windows to "
         "request for it.")));
  ingest_->setToolTip(ui::helpText(
      tr("Files an archive you obtained by other means against the chunk "
         "whose window it matches.")));
  refresh_->setToolTip(
      ui::helpText(tr("Reads the campaign's ledger from disk again.")));
  catalogs_->setToolTip(ui::helpText(
      tr("Downloads the current station list from the portal and the M5+ "
         "events from USGS, used by the plan dialog and the coverage "
         "view.")));
  dates_->setToolTip(ui::helpText(
      tr("Asks AFAD's station page when each station was opened and closed. "
         "The dates come with the application; this fetches them again, or "
         "for stations that have none. It takes one request per station, a "
         "second and a half apart, so a full refresh runs for about half an "
         "hour. The dates rule out stations that did not exist in a case's "
         "span; they do not say a station has data.")));
  mailbox_->setToolTip(ui::helpText(
      tr("The IMAP login of the mailbox the portal writes to, the default "
         "number of slots and where to send notifications.")));
  ui::setHelp(address_,
              tr("The e-mail address requests are made with, usually the "
                 "mailbox user. The portal mails the download links to "
                 "plus-addresses of it (you+a1@…), one per slot."));
  ui::setHelp(slots_,
              tr("How many requests may be open at the portal at once. "
                 "Each slot is a plus-address of its own, so every reply "
                 "can be matched to its request. More slots download "
                 "faster, up to what the portal accepts per address."));
  ui::setHelp(interval_,
              tr("Seconds between two cycles. A cycle reads the inbox, "
                 "downloads the links that arrived, frees stale slots and "
                 "submits new requests. Default 60 s."));
  ui::setHelp(exitWhenDone_,
              tr("The run ends by itself when no chunk is pending or "
                 "submitted any more. Unticked, it keeps cycling until "
                 "you press Stop."));
  ui::setHelp(once_, tr("Does a single cycle (read the inbox, download, "
                        "free slots, submit) and stops."));
  ui::setHelp(dryRun_,
              tr("Reads the mailbox and works out what it would do, but "
                 "marks no mail as handled and submits no request. For "
                 "checking the setup."));
  start_->setToolTip(ui::helpText(
      tr("Starts the run as a job. It appears in the Jobs panel and the "
         "log below shows each cycle.")));
  stop_->setToolTip(ui::helpText(tr("Ends the run after the current cycle.")));
  ui::setHelp(stateFilter_,
              tr("Shows only the chunks in one state: pending (not yet "
                 "requested), submitted (waiting for the mail), fetched, "
                 "nodata, failed, retired or claimed."));
  reset_->setToolTip(ui::helpText(
      tr("Puts the selected chunks back to pending so they are requested "
         "again, for example after a failure.")));
  updateControls();
}

} // namespace skg
