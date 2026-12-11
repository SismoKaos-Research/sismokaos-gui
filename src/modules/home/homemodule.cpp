#include "modules/home/homemodule.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#include "api/backend.h"
#include "api/homeservice.h"
#include "api/studyservice.h"
#include "core/card.h"
#include "core/pill.h"
#include "core/stattile.h"
#include "core/theme.h"
#include "core/ui.h"
#include "study/runs.h"

namespace skg {

// ---- the module ----

HomeModule::HomeModule(QString manualUrl, QObject *parent)
    : Module(parent), manualUrl_(std::move(manualUrl)) {}

QWidget *HomeModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new HomePage(ctx, manualUrl_, parent);
}

// ---- the page ----

namespace {

QFrame *line(QWidget *parent) {
  auto *l = new QFrame(parent);
  l->setObjectName(QStringLiteral("homeStepLine"));
  return l;
}

// Navigator arguments from the JSON the service answers: lists of strings
// become string lists and objects maps, as the pages that read them expect.
QVariant argOf(const QJsonValue &v) {
  if (v.isArray()) {
    const QJsonArray a = v.toArray();
    if (std::all_of(a.begin(), a.end(),
                    [](const QJsonValue &x) { return x.isString(); })) {
      QStringList out;
      for (const QJsonValue &x : a)
        out << x.toString();
      return out;
    }
    QVariantList out;
    for (const QJsonValue &x : a)
      out << argOf(x);
    return out;
  }
  if (v.isObject()) {
    QVariantMap out;
    const QJsonObject o = v.toObject();
    for (auto it = o.begin(); it != o.end(); ++it)
      out.insert(it.key(), argOf(it.value()));
    return out;
  }
  return v.toVariant();
}

} // namespace

api::HomeService &HomePage::home() const { return ctx_.api->home(); }

HomePage::HomePage(AppContext ctx, const QString &manualUrl, QWidget *parent)
    : QWidget(parent), ctx_(ctx), manualUrl_(manualUrl) {
  setObjectName(QStringLiteral("homePage"));
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  // The next step, across the top.
  auto *banner = new QFrame(this);
  banner->setObjectName(QStringLiteral("nextBanner"));
  auto *bl = new QHBoxLayout(banner);
  bl->setContentsMargins(20, 10, 16, 10);
  bl->setSpacing(12);
  bannerIcon_ = new QLabel(banner);
  bannerIcon_->setFixedSize(18, 18);
  bannerText_ = new QLabel(banner);
  bannerText_->setObjectName(QStringLiteral("nextText"));
  bannerText_->setWordWrap(true);
  bannerText_->setTextFormat(Qt::RichText);
  bannerButton_ = new QPushButton(banner);
  bannerButton_->setObjectName(QStringLiteral("nextButton"));
  ui::setLook(bannerButton_, ui::Look::Dark);
  bl->addWidget(bannerIcon_, 0, Qt::AlignVCenter);
  bl->addWidget(bannerText_, 1);
  bl->addWidget(bannerButton_, 0, Qt::AlignVCenter);
  connect(bannerButton_, &QPushButton::clicked, this, &HomePage::goNext);
  banner_ = banner;
  outer->addWidget(banner);

  auto *scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto *content = new QWidget(scroll);
  auto *cl = new QVBoxLayout(content);
  cl->setContentsMargins(10, 18, 10, 18);
  cl->setSpacing(20);
  scroll->setWidget(content);
  outer->addWidget(scroll, 1);

  // The study's band.
  auto *hero = new QFrame(content);
  hero->setObjectName(QStringLiteral("homeHero"));
  auto *hl = new QHBoxLayout(hero);
  hl->setContentsMargins(30, 24, 30, 24);
  hl->setSpacing(20);
  auto *ht = new QVBoxLayout;
  ht->setSpacing(6);
  heroCaption_ = new QLabel(hero);
  heroCaption_->setObjectName(QStringLiteral("heroCaption"));
  heroTitle_ = new QLabel(hero);
  heroTitle_->setObjectName(QStringLiteral("heroTitle"));
  heroTitle_->setWordWrap(true);
  heroText_ = new QLabel(hero);
  heroText_->setObjectName(QStringLiteral("heroText"));
  heroText_->setWordWrap(true);
  ht->addWidget(heroCaption_);
  ht->addWidget(heroTitle_);
  ht->addWidget(heroText_);
  hl->addLayout(ht, 1);
  heroFirst_ = new QPushButton(hero);
  heroFirst_->setObjectName(QStringLiteral("heroFirst"));
  ui::setLook(heroFirst_, ui::Look::HeroOutline);
  heroSecond_ = new QPushButton(hero);
  heroSecond_->setObjectName(QStringLiteral("heroSecond"));
  ui::setLook(heroSecond_, ui::Look::Hero);
  hl->addWidget(heroFirst_, 0, Qt::AlignBottom);
  hl->addWidget(heroSecond_, 0, Qt::AlignBottom);
  connect(heroFirst_, &QPushButton::clicked, this, [this] {
    if (!ctx_.nav)
      return;
    ctx_.nav->show(summary_.open ? QStringLiteral("cases") : kNavOpenStudy);
  });
  connect(heroSecond_, &QPushButton::clicked, this, [this] {
    if (summary_.open)
      QDesktopServices::openUrl(QUrl::fromLocalFile(summary_.dir));
    else if (ctx_.nav)
      ctx_.nav->show(kNavNewStudy);
  });
  hero_ = hero;
  cl->addWidget(hero);

  // A new user's first steps (they were under the window's header before
  // there was a Home).
  auto *first = new QFrame(content);
  first->setObjectName(QStringLiteral("firstRunCard"));
  auto *fl = new QHBoxLayout(first);
  fl->setContentsMargins(22, 16, 16, 16);
  firstRunText_ = new QLabel(first);
  firstRunText_->setObjectName(QStringLiteral("firstRunText"));
  firstRunText_->setWordWrap(true);
  firstRunText_->setTextFormat(Qt::RichText);
  firstRunText_->setOpenExternalLinks(true);
  firstRunClose_ = new QPushButton(first);
  firstRunClose_->setObjectName(QStringLiteral("firstRunClose"));
  fl->addWidget(firstRunText_, 1);
  fl->addWidget(firstRunClose_, 0, Qt::AlignTop);
  connect(firstRunClose_, &QPushButton::clicked, this, [this] {
    home().dismissFirstSteps();
    render();
  });
  firstRun_ = first;
  cl->addWidget(first);

  // The tiles.
  auto *tiles = new QWidget(content);
  auto *tl = new QHBoxLayout(tiles);
  tl->setContentsMargins(0, 0, 0, 0);
  tl->setSpacing(20);
  casesTile_ = new StatTile(QStringLiteral("cases"), Pill::Kind::Running, tiles);
  rowsTile_ = new StatTile(QStringLiteral("station"), Pill::Kind::Stale, tiles);
  cellsTile_ = new StatTile(QStringLiteral("done"), Pill::Kind::Ok, tiles);
  for (StatTile *t : {casesTile_, rowsTile_, cellsTile_})
    tl->addWidget(t, 1);
  tiles_ = tiles;
  cl->addWidget(tiles);

  // A card per module, with its steps.
  auto *grid = new QGridLayout;
  grid->setSpacing(20);
  const struct {
    QString group, icon, stripe;
  } defs[] = {{groups::kCatalog, QStringLiteral("catalog"),
               QStringLiteral("accent")},
              {groups::kWaveform, QStringLiteral("waveform"),
               QStringLiteral("orange")},
              {groups::kMl, QStringLiteral("ml"), QStringLiteral("success")}};
  int column = 0;
  for (const auto &d : defs) {
    ModuleCard mc;
    mc.group = d.group;
    mc.card = new Card(content);
    mc.card->setObjectName(QStringLiteral("moduleCard"));
    mc.card->setProperty("group", d.group);
    mc.card->setIcon(d.icon);
    mc.card->setStripe(d.stripe);
    mc.card->setPlainHeader(true);
    mc.card->body()->setContentsMargins(20, 0, 20, 20);
    mc.text = new QLabel(mc.card);
    mc.text->setObjectName(QStringLiteral("cardText"));
    mc.text->setWordWrap(true);
    mc.card->body()->addWidget(mc.text);
    mc.steps = new QVBoxLayout;
    mc.steps->setSpacing(0);
    mc.card->body()->addLayout(mc.steps);
    mc.card->body()->addStretch(1);
    mc.go = new QPushButton(mc.card);
    mc.go->setObjectName(QStringLiteral("goToModule"));
    ui::setLook(mc.go, ui::Look::Dark);
    mc.card->body()->addWidget(mc.go);
    const QString group = d.group;
    connect(mc.go, &QPushButton::clicked, this, [this, group] {
      if (ctx_.nav)
        ctx_.nav->show(group);
    });
    grid->addWidget(mc.card, 0, column);
    grid->setColumnStretch(column, 1);
    ++column;
    cards_ << mc;
  }
  cl->addLayout(grid);
  cl->addStretch(1);

  // Asked for again when something it counts may have changed, and only
  // while on screen; otherwise when Home is next shown.
  connect(&home(), &api::HomeService::changed, this, &HomePage::markDirty);
  if (Theme *t = Theme::current())
    connect(t, &Theme::changed, this, &HomePage::render);
  retranslate();
  refresh();
}

void HomePage::markDirty() {
  dirty_ = true;
  if (isVisible())
    QTimer::singleShot(0, this, [this] {
      if (dirty_ && isVisible())
        refresh();
    });
}

void HomePage::showEvent(QShowEvent *e) {
  QWidget::showEvent(e);
  if (dirty_)
    QTimer::singleShot(0, this, [this] {
      if (dirty_)
        refresh();
    });
  else
    render(); // the module cards list the steps the window has by now
}

void HomePage::refresh() {
  summary_ = home().summary();
  dirty_ = false;
  render();
}

QString HomePage::nextText() const {
  return api::HomeService::nextText(summary_);
}

void HomePage::goNext() {
  if (!ctx_.nav)
    return;
  switch (next()) {
  case api::HomeNext::OpenStudy:
    ctx_.nav->show(kNavNewStudy);
    return;
  case api::HomeNext::AddCases:
    ctx_.nav->show(QStringLiteral("cases"));
    return;
  case api::HomeNext::GetData: {
    // What the Data page needs for the stations that have nothing in the
    // span, on that case made the active one.
    const QJsonObject args = home().dataRequest(summary_);
    if (args.isEmpty()) {
      ctx_.nav->show(QStringLiteral("tdvms"));
      return;
    }
    ctx_.api->study().setActive(summary_.caseMissingData, QString(), nullptr);
    ctx_.nav->show(QStringLiteral("tdvms"), argOf(args).toMap());
    return;
  }
  case api::HomeNext::Run:
    ctx_.nav->show(QStringLiteral("runs"));
    return;
  case api::HomeNext::Compare:
    ctx_.nav->show(QStringLiteral("compare"));
    return;
  }
}

void HomePage::render() {
  const api::HomeSummary &s = summary_;
  const api::HomeNext next = api::HomeService::nextStep(s);
  // The next step.
  bannerText_->setText(QStringLiteral("<b>%1</b> %2")
                           .arg(tr("Next step:").toHtmlEscaped(),
                                nextText().toHtmlEscaped()));
  switch (next) {
  case api::HomeNext::OpenStudy:
    bannerButton_->setText(
        QCoreApplication::translate("skg::MainWindow", "New study…"));
    break;
  case api::HomeNext::AddCases:
    bannerButton_->setText(tr("Add cases →"));
    break;
  case api::HomeNext::GetData:
    bannerButton_->setText(tr("Get the missing waveforms →"));
    break;
  case api::HomeNext::Run:
    bannerButton_->setText(tr("Go to Runs →"));
    break;
  case api::HomeNext::Compare:
    bannerButton_->setText(tr("Compare →"));
    break;
  }
  if (const Theme *t = Theme::current())
    bannerIcon_->setPixmap(
        t->icon(QStringLiteral("info"), t->color(QStringLiteral("bannerText")))
            .pixmap(18, 18));

  // The band.
  if (s.open) {
    heroCaption_->setText(ui::caps(tr("Study")));
    heroTitle_->setText(s.name);
    heroText_->setText(
        tr("The same analyses on several earthquakes: %n case(s)", nullptr,
           s.cases) +
        QStringLiteral(" · ") + tr("%n recipe(s)", nullptr, s.recipes) +
        QStringLiteral(" · ") + s.dir);
    heroFirst_->setText(tr("Add cases"));
    heroSecond_->setText(tr("Open the study folder"));
  } else {
    heroCaption_->setText(QStringLiteral("SISMOKAOS"));
    heroTitle_->setText(tr("Start a study"));
    heroText_->setText(
        tr("A study runs the same analyses on several earthquakes and puts "
           "the results side by side. It is a folder that keeps the "
           "earthquakes, their settings and their results."));
    heroFirst_->setText(
        QCoreApplication::translate("skg::MainWindow", "Open study…"));
    heroSecond_->setText(
        QCoreApplication::translate("skg::MainWindow", "New study…"));
  }

  // The first steps: with no study, until dismissed.
  firstRun_->setVisible(!s.open && !home().firstStepsDismissed());

  // The tiles.
  tiles_->setVisible(s.open);
  casesTile_->setValue(QString::number(s.cases));
  casesTile_->setCaption(tr("Cases") + QStringLiteral(" · ") +
                         tr("%n earthquake(s)", nullptr, s.earthquakes) +
                         QStringLiteral(", ") +
                         tr("%n reference(s)", nullptr, s.references));
  rowsTile_->setValue(QString::number(s.stationRows));
  rowsTile_->setCaption(
      tr("Station rows · %1 with waveforms").arg(s.rowsWithData));
  rowsTile_->setTone(s.rowsWithData < s.stationRows ? Pill::Kind::Stale
                                                    : Pill::Kind::Ok);
  cellsTile_->setValue(
      QStringLiteral("%1 / %2").arg(s.cellsDone).arg(s.cellsTotal));
  cellsTile_->setCaption(
      tr("Cells done · %1 missing or stale").arg(s.cellsMissing + s.cellsStale) +
      (s.cellsBlocked > 0
           ? QStringLiteral(", ") +
                 tr("%n waiting for inputs", nullptr, s.cellsBlocked)
           : QString()));
  cellsTile_->setTone(s.cellsFailed > 0 ? Pill::Kind::Failed
                      : s.cellsDone < s.cellsTotal ? Pill::Kind::Stale
                                                   : Pill::Kind::Ok);

  for (int i = 0; i < int(cards_.size()); ++i)
    fillCard(i);
}

namespace {

// The state of a tool's cells as one pill, or nothing when the study has no
// recipe of the tool.
bool toolPill(const api::HomeSummary &s, const QString &tool, Pill::Kind *kind,
              QString *text) {
  const auto it = s.tools.constFind(tool);
  if (it == s.tools.constEnd() || it->total == 0)
    return false;
  const api::HomeSummary::Tool &t = *it;
  if (t.failed > 0) {
    *kind = Pill::Kind::Failed;
    *text = HomePage::tr("%n failed", nullptr, t.failed);
  } else if (t.stale > 0) {
    *kind = Pill::Kind::Stale;
    *text = HomePage::tr("%n stale", nullptr, t.stale);
  } else {
    *kind = t.done == t.total ? Pill::Kind::Ok : Pill::Kind::Missing;
    *text = QStringLiteral("%1 / %2").arg(t.done).arg(t.total);
  }
  return true;
}

// The tool whose cells a step's pill counts: the step that shows the
// tool's results (the chaos features of the features recipe, the scores of
// the classification), or the module's only step.
QString toolOfStep(const QString &stepId) {
  if (stepId == study::kToolIndicators)
    return study::kToolIndicators;
  if (stepId == study::kToolFeatures ||
      stepId == QLatin1String("features.chaos"))
    return study::kToolFeatures;
  if (stepId == study::kToolClassification ||
      stepId == QLatin1String("classification.results"))
    return study::kToolClassification;
  return {};
}

} // namespace

void HomePage::fillCard(int index) {
  ModuleCard &mc = cards_[index];
  const api::HomeSummary &s = summary_;
  // Emptied and filled again: the steps are few.
  while (QLayoutItem *item = mc.steps->takeAt(0)) {
    delete item->widget();
    if (QLayout *l = item->layout()) {
      while (QLayoutItem *inner = l->takeAt(0)) {
        delete inner->widget();
        delete inner;
      }
    }
    delete item;
  }
  const QList<StepInfo> steps =
      ctx_.nav ? ctx_.nav->steps(mc.group) : QList<StepInfo>{};
  for (int i = 0; i < int(steps.size()); ++i) {
    const StepInfo &st = steps[i];
    if (i > 0)
      mc.steps->addWidget(line(mc.card));
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 7, 0, 7);
    auto *name = new QLabel(st.title, mc.card);
    name->setObjectName(QStringLiteral("homeStep"));
    row->addWidget(name, 1);
    // A state where one can be told.
    Pill::Kind kind = Pill::Kind::Missing;
    QString text;
    bool shown = false;
    if (s.open) {
      if (st.id == QLatin1String("cases")) {
        shown = true;
        kind = s.cases > 0 ? Pill::Kind::Ok : Pill::Kind::Missing;
        text = s.cases > 0 ? tr("%n case(s)", nullptr, s.cases) : tr("none yet");
      } else if (st.id == QLatin1String("tdvms") && s.stationRows > 0) {
        shown = true;
        const int lacking = s.stationRows - s.rowsWithData;
        kind = lacking > 0 ? Pill::Kind::Stale : Pill::Kind::Ok;
        text = lacking > 0
                   ? tr("%n station(s) without waveforms", nullptr, lacking)
                   : tr("every station");
      } else if (st.id == QLatin1String("analysis.catalog") &&
                 !s.catalog.isEmpty()) {
        shown = true;
        kind = Pill::Kind::Ok;
        text = s.catalog;
      } else if (const QString tool = toolOfStep(st.id); !tool.isEmpty()) {
        shown = toolPill(s, tool, &kind, &text);
      }
    }
    if (shown) {
      auto *pill = new Pill(kind, text, mc.card);
      row->addWidget(pill, 0, Qt::AlignVCenter);
    }
    mc.steps->addLayout(row);
  }
}

void HomePage::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange) {
    retranslate();
    render();
  }
  QWidget::changeEvent(e);
}

void HomePage::retranslate() {
  const QString titles[] = {tr("1. Earthquake catalog"),
                            tr("2. Seismic signals"),
                            tr("3. Machine learning")};
  const QString texts[] = {
      tr("The study's earthquake catalog and the events kept from it, the "
         "sub-regions a self-organising map finds in them, and the "
         "seismicity indicators of each case."),
      tr("The earthquakes to study and their stations, their waveforms, "
         "filtered and windowed into chaos features; a station's figures "
         "and the comparison across cases."),
      tr("The windows of the feature tables in classes of days before the "
         "event, the models and their tuning, and the scores beside a "
         "baseline.")};
  for (int i = 0; i < int(cards_.size()) && i < 3; ++i) {
    cards_[i].card->setTitle(titles[i]);
    cards_[i].text->setText(texts[i]);
    cards_[i].go->setText(tr("Go to the module →"));
  }
  // What to do first; the walk-through in the manual has the detail. (The
  // texts are the window's, where they were before, so they keep their
  // translations.)
  firstRunText_->setText(
      QStringLiteral("<b>%1</b><br>1. %2<br>2. %3<br>3. %4<br>"
                     "<a href=\"%5\">%6</a>")
          .arg(QCoreApplication::translate("skg::MainWindow",
                                           "First time here?")
                   .toHtmlEscaped(),
               QCoreApplication::translate(
                   "skg::MainWindow",
                   "New study… and choose an empty folder: the study and "
                   "all its results live there.")
                   .toHtmlEscaped(),
               QCoreApplication::translate(
                   "skg::MainWindow",
                   "On Cases, add an earthquake from the built-in list and "
                   "tick the stations near it; then add the folder with your "
                   "waveforms, or get them on the Data page.")
                   .toHtmlEscaped(),
               QCoreApplication::translate(
                   "skg::MainWindow",
                   "On Runs, create a recipe and run it; Compare shows the "
                   "results side by side. Every option explains itself when "
                   "the pointer rests on it.")
                   .toHtmlEscaped(),
               manualUrl_,
               QCoreApplication::translate(
                   "skg::MainWindow",
                   "The manual walks through a first study in ten minutes")
                   .toHtmlEscaped()));
  firstRunClose_->setText(
      QCoreApplication::translate("skg::MainWindow", "Got it"));
  firstRunClose_->setToolTip(ui::helpText(QCoreApplication::translate(
      "skg::MainWindow",
      "Hides these first steps for good. The manual stays under Help.")));
}

} // namespace skg
