#include "app/mainwindow.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialog>
#include <QElapsedTimer>
#include <QThread>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QScreen>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdlib>

#include "app/diagnostics.h"
#include "app/grouppage.h"
#include "core/keepawake.h"
#include "app/notifier.h"
#include "app/updatecheck.h"

#include "core/appsettings.h"
#include "core/i18n.h"
#include "core/theme.h"
#include "core/ui.h"
#include "jobs/jobmodel.h"
#include "jobs/jobspanel.h"
#include "jobs/taskjob.h"
#include "study/store.h"

namespace skg {

MainWindow::MainWindow(AppContext ctx, ModuleRegistry &modules, I18n *i18n,
                       QWidget *parent)
    : QMainWindow(parent), ctx_(ctx), modules_(modules), i18n_(i18n) {
  auto *shell = new QWidget(this);
  shell->setObjectName(QStringLiteral("shell"));
  auto *root = new QHBoxLayout(shell);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  // The sidebar: the brand and the study card, the pages, the version.
  auto *side = new QFrame(shell);
  side->setObjectName(QStringLiteral("sidebar"));
  side->setFixedWidth(272);
  sideLayout_ = new QVBoxLayout(side);
  sideLayout_->setContentsMargins(0, 0, 0, 0);
  sideLayout_->setSpacing(0);
  auto *brandBlock = new QFrame(side);
  brandBlock->setObjectName(QStringLiteral("brandBlock"));
  auto *brandLayout = new QVBoxLayout(brandBlock);
  brandLayout->setContentsMargins(24, 28, 20, 20);
  brandLayout->setSpacing(6);
  auto *brandRow = new QHBoxLayout;
  brandRow->setSpacing(10);
  logo_ = new QLabel(brandBlock);
  auto *brand = new QLabel(QStringLiteral("SismoKaos"), brandBlock);
  brand->setObjectName(QStringLiteral("brand"));
  brandRow->addWidget(logo_);
  brandRow->addWidget(brand, 1);
  brandLayout->addLayout(brandRow);
  brandSub_ = new QLabel(brandBlock);
  brandSub_->setObjectName(QStringLiteral("brandSub"));
  brandLayout->addWidget(brandSub_);
  // The study card: its caption, and the study switcher once it is given.
  studyCard_ = new QFrame(brandBlock);
  studyCard_->setObjectName(QStringLiteral("studyCard"));
  auto *cardLayout = new QVBoxLayout(studyCard_);
  cardLayout->setContentsMargins(12, 9, 12, 9);
  cardLayout->setSpacing(2);
  studyCardCaption_ = new QLabel(studyCard_);
  studyCardCaption_->setObjectName(QStringLiteral("studyCardCaption"));
  cardLayout->addWidget(studyCardCaption_);
  studyCard_->hide();
  brandLayout->addSpacing(10);
  brandLayout->addWidget(studyCard_);
  sideLayout_->addWidget(brandBlock);
  navLayout_ = new QVBoxLayout;
  navLayout_->setContentsMargins(18, 20, 18, 12);
  navLayout_->setSpacing(6);
  sideLayout_->addLayout(navLayout_, 1);

  pages_ = new QStackedWidget(shell);
  pages_->setObjectName(QStringLiteral("pages"));
  navGroup_ = new QButtonGroup(this);
  buildPages();
  auto *footLine = new QFrame(side);
  footLine->setObjectName(QStringLiteral("sideFootLine"));
  sideLayout_->addWidget(footLine);
  sideFoot_ = new QLabel(side);
  sideFoot_->setObjectName(QStringLiteral("sideFoot"));
  sideFoot_->setContentsMargins(24, 12, 24, 14);
  sideLayout_->addWidget(sideFoot_);

  // The content: header, page, jobs panel (hidden until asked), strip.
  auto *content = new QWidget(shell);
  content->setObjectName(QStringLiteral("content"));
  auto *contentLayout = new QVBoxLayout(content);
  contentLayout->setContentsMargins(0, 0, 0, 0);
  contentLayout->setSpacing(0);

  auto *header = new QFrame(content);
  header->setObjectName(QStringLiteral("header"));
  auto *headerLayout = new QHBoxLayout(header);
  headerLayout->setContentsMargins(28, 16, 24, 16);
  headerLayout->setSpacing(0);
  auto *titles = new QVBoxLayout;
  titles->setSpacing(4);
  pageTitle_ = new QLabel(header);
  pageTitle_->setObjectName(QStringLiteral("pageTitle"));
  pageDesc_ = new QLabel(header);
  pageDesc_->setObjectName(QStringLiteral("pageDesc"));
  // A long line (a group's, in Turkish) wraps rather than widen the window.
  pageDesc_->setWordWrap(true);
  titles->addWidget(pageTitle_);
  titles->addWidget(pageDesc_);
  headerLayout->addLayout(titles, 1);
  // The way on: the next step of the page, or the next module.
  next_ = new QPushButton(header);
  next_->setObjectName(QStringLiteral("nextStep"));
  next_->setCursor(Qt::PointingHandCursor);
  ui::setLook(next_, ui::Look::Success);
  next_->hide();
  connect(next_, &QPushButton::clicked, this, [this] {
    const QString target = nextTarget();
    if (!target.isEmpty())
      showModule(target);
  });
  headerLayout->addSpacing(16); // the wrapped description keeps off it
  headerLayout->addWidget(next_, 0, Qt::AlignVCenter);
  headerLayout->addSpacing(14);
  headerExtras_ = new QHBoxLayout;
  headerExtras_->setSpacing(8);
  headerLayout->addLayout(headerExtras_);
  headerLayout->addSpacing(14);
  const QStringList codes = I18n::available();
  for (int i = 0; i < codes.size(); ++i) {
    const QString code = codes[i];
    auto *b = new QPushButton(code.toUpper(), header);
    b->setObjectName(QStringLiteral("lang"));
    b->setCheckable(true);
    b->setChecked(code == i18n_->current());
    b->setToolTip(QLocale(code).nativeLanguageName());
    b->setProperty("code", code);
    if (i == 0)
      b->setProperty("first", true);
    if (i == codes.size() - 1)
      b->setProperty("last", true);
    connect(b, &QPushButton::clicked, this,
            [this, code] { i18n_->setLanguage(code); });
    headerLayout->addWidget(b, 0, Qt::AlignVCenter);
    langButtons_ << b;
  }
  headerLayout->addSpacing(8);
  for (int i = 0; i < 2; ++i) {
    // A sun and a moon: a glyph each, the name in the tooltip.
    auto *b = new QPushButton(QString(i == 0 ? QChar(0x2600) : QChar(0x263E)),
                              header);
    b->setObjectName(QStringLiteral("themeSwitch"));
    b->setCheckable(true);
    b->setProperty(i == 0 ? "first" : "last", true);
    b->setAccessibleName(i == 0 ? QStringLiteral("light") : QStringLiteral("dark"));
    const Theme::Mode m = i == 0 ? Theme::Mode::Light : Theme::Mode::Dark;
    connect(b, &QPushButton::clicked, this, [this, m] {
      if (ctx_.theme)
        ctx_.theme->setMode(m);
      syncThemeButtons();
    });
    headerLayout->addWidget(b, 0, Qt::AlignVCenter);
    themeButtons_[i] = b;
    b->setVisible(ctx_.theme != nullptr);
  }
  contentLayout->addWidget(header);

  // Two bars under the header, shown when they have something to say: the
  // study steps with no study open, and a notice the user closes.
  const auto makeBar = [&](const char *name) {
    auto *bar = new QFrame(content);
    bar->setObjectName(QLatin1String(name));
    auto *l = new QHBoxLayout(bar);
    l->setContentsMargins(20, 8, 20, 8);
    l->setSpacing(8);
    contentLayout->addWidget(bar);
    bar->hide();
    return bar;
  };
  studyBar_ = makeBar("studyBar");
  studyBarText_ = new QLabel(studyBar_);
  studyBarNew_ = new QPushButton(studyBar_);
  studyBarNew_->setObjectName(QStringLiteral("studyBarNew"));
  ui::setPrimary(studyBarNew_);
  studyBarOpen_ = new QPushButton(studyBar_);
  studyBarOpen_->setObjectName(QStringLiteral("studyBarOpen"));
  studyBar_->layout()->addWidget(studyBarText_);
  static_cast<QHBoxLayout *>(studyBar_->layout())->addStretch(1);
  studyBar_->layout()->addWidget(studyBarNew_);
  studyBar_->layout()->addWidget(studyBarOpen_);
  connect(studyBarNew_, &QPushButton::clicked, this,
          &MainWindow::newStudyRequested);
  connect(studyBarOpen_, &QPushButton::clicked, this,
          &MainWindow::openStudyRequested);
  notice_ = makeBar("noticeBar");
  noticeText_ = new QLabel(notice_);
  noticeText_->setWordWrap(true);
  noticeText_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  noticeClose_ = new QPushButton(notice_);
  static_cast<QHBoxLayout *>(notice_->layout())->addWidget(noticeText_, 1);
  notice_->layout()->addWidget(noticeClose_);
  connect(noticeClose_, &QPushButton::clicked, notice_, &QWidget::hide);

  jobsPanel_ = new JobsPanel(ctx_.jobs, content);
  auto *jobsArea = new QWidget(content);
  jobsArea->setObjectName(QStringLiteral("jobsArea"));
  auto *jobsLayout = new QVBoxLayout(jobsArea);
  jobsLayout->setContentsMargins(14, 4, 14, 8);
  jobsLayout->addWidget(jobsPanel_);
  split_ = new QSplitter(Qt::Vertical, content);
  split_->setObjectName(QStringLiteral("mainSplit"));
  split_->addWidget(pages_);
  split_->addWidget(jobsArea);
  split_->setStretchFactor(0, 4);
  split_->setStretchFactor(1, 1);
  split_->setCollapsible(0, false);
  contentLayout->addWidget(split_, 1);

  auto *strip = new QFrame(content);
  strip->setObjectName(QStringLiteral("statusStrip"));
  auto *stripLayout = new QHBoxLayout(strip);
  stripLayout->setContentsMargins(16, 5, 16, 5);
  stripDot_ = new QLabel(QStringLiteral("●"), strip);
  stripDot_->setObjectName(QStringLiteral("statusDot"));
  stripText_ = new QLabel(strip);
  stripText_->setObjectName(QStringLiteral("statusText"));
  stripText_->setTextFormat(Qt::RichText);
  connect(stripText_, &QLabel::linkActivated, this,
          [this] { showJobs(lastFailed_); });
  jobsToggle_ = new QPushButton(strip);
  jobsToggle_->setObjectName(QStringLiteral("jobsToggle"));
  jobsToggle_->setCursor(Qt::PointingHandCursor);
  stripLayout->addWidget(stripDot_);
  stripLayout->addWidget(stripText_, 1);
  stripLayout->addWidget(jobsToggle_);
  contentLayout->addWidget(strip);

  root->addWidget(side);
  root->addWidget(content, 1);
  setCentralWidget(shell);

  buildMenus();

  connect(jobsToggle_, &QPushButton::clicked, this,
          [this] { setJobsVisible(!jobsPanel_->parentWidget()->isVisible()); });
  connect(ctx_.jobs, &JobModel::jobAdded, this, [this](Job *job) {
    connect(job, &Job::progressChanged, this, &MainWindow::updateStrip);
    connect(job, &Job::stateChanged, this, &MainWindow::updateStrip);
    stripText_->setProperty("last", tr("Started: %1").arg(job->name()));
    updateStrip();
    updateKeepAwake();
  });
  connect(ctx_.jobs, &JobModel::jobFinished, this, [this](Job *job) {
    stripText_->setProperty(
        "last", tr("%1: %2").arg(job->name(), stateName(job->state())));
    // A failure must not pass unseen: the strip becomes a link to its log.
    lastFailed_ = job->state() == Job::State::Failed ? job : nullptr;
    updateStrip();
    updateKeepAwake();
  });
  // Long work that ends while the user is elsewhere is announced; a click on
  // the announcement brings the window back, on the job.
  notifier_ = new JobNotifier(ctx_.jobs, ctx_.settings, this, this);
  // Runs that wait their turn on the Runs page are work too.
  notifier_->setQueue(ctx_.queue);
  if (ctx_.queue)
    connect(ctx_.queue, &WorkQueue::changed, this, &MainWindow::updateStrip);
  connect(notifier_, &JobNotifier::activated, this, [this](Job *job) {
    showNormal();
    raise();
    activateWindow();
    showJobs(job);
  });
  keepAwake_ = new KeepAwake(this);
  setAcceptDrops(true);
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if (id == kNavJobsPanel) {
                const int row = args.value(QStringLiteral("job"), -1).toInt();
                showJobs(row >= 0 && row < ctx_.jobs->rowCount()
                             ? ctx_.jobs->jobAt(row)
                             : nullptr);
              } else if (id == kNavNewStudy) {
                emit newStudyRequested();
              } else if (id == kNavOpenStudy) {
                emit openStudyRequested();
              } else if (navShows(args)) {
                // {kNavShow: false}: the target receives the request, the
                // window stays where it is (core/module.h).
                showModule(id);
              }
            });
  if (ctx_.study)
    connect(ctx_.study, &study::StudyStore::changed, this,
            &MainWindow::updateStudyState);
  connect(i18n_, &I18n::languageChanged, this, [this](const QString &code) {
    for (QPushButton *b : langButtons_)
      b->setChecked(b->property("code").toString() == code);
  });
  if (ctx_.theme) {
    connect(ctx_.theme, &Theme::changed, this, &MainWindow::restyle);
    connect(ctx_.theme, &Theme::changed, this, &MainWindow::syncThemeButtons);
  }
  syncThemeButtons();

  restyle();
  retranslate();
  restoreWindowGeometry();
  // The jobs panel starts closed, whatever it was last time: the strip
  // under the page says what runs, and the panel takes a fifth of a small
  // screen. Ctrl+J, the strip's button or a failed job's link open it.
  setJobsVisible(false);
  // A step's own way on can appear and go while the step is shown (a case
  // gets its waveforms, a guide opens): the header's button follows.
  auto *nextWatch = new QTimer(this);
  nextWatch->setInterval(400);
  connect(nextWatch, &QTimer::timeout, this, [this] {
    if (isVisible())
      updateNext();
  });
  nextWatch->start();
  const QByteArray splitState = ctx_.settings->value("ui/split").toByteArray();
  if (!splitState.isEmpty())
    split_->restoreState(splitState);
  // The step the window was closed on (an older version kept a module's
  // id, which still names its step), else the first page.
  const QString last = ctx_.settings->value("ui/page").toString();
  if (stepPlaces_.contains(last) || firstStep_.contains(last))
    showModule(last);
  else if (!pageList_.isEmpty())
    setCurrent(0);
  if (updatesOnStartAction_->isChecked())
    QTimer::singleShot(3000, this, [this] { updates_->check(true); });
}

void MainWindow::buildPages() {
  // Every module's steps, in the order the modules are registered.
  struct Made {
    Step step;
    Module *module;
  };
  QList<Made> made;
  for (const auto &m : modules_.modules())
    for (const Step &st : m->createSteps(ctx_, pages_))
      made << Made{st, m.get()};
  // Within a group, by order, then as registered.
  std::stable_sort(made.begin(), made.end(), [](const Made &a, const Made &b) {
    return a.step.order < b.step.order;
  });
  const auto stepsOf = [&made](const QString &group, const Module *own) {
    QList<Made> out;
    for (const Made &x : made)
      if (own ? (x.step.group.isEmpty() && x.module == own)
              : x.step.group == group)
        out << x;
    return out;
  };
  const auto fill = [this](GroupPage *page, const QList<Made> &steps) {
    const int index = int(pageList_.size()) - 1;
    for (const Made &x : steps) {
      page->addStep(x.step);
      stepPlaces_.insert(x.step.id,
                         StepPlace{index, page->count() - 1, x.module});
      if (!firstStep_.contains(x.module->id()))
        firstStep_.insert(x.module->id(), x.step.id);
    }
  };
  const auto groupPage = [&](const QString &group) {
    const QList<Made> steps = stepsOf(group, nullptr);
    if (steps.isEmpty())
      return;
    auto *page = new GroupPage(group, ctx_, group != groups::kHome,
                               GroupPage::hasContextBar(group), pages_);
    addPage(group, page, nullptr);
    fill(page, steps);
  };
  const auto ownPages = [&](Module::Section section) {
    for (const auto &m : modules_.modules()) {
      if (m->section() != section)
        continue;
      const QList<Made> steps = stepsOf(QString(), m.get());
      if (steps.isEmpty())
        continue;
      auto *page = new GroupPage(m->id(), ctx_, false, false, pages_);
      addPage(m->id(), page, m.get());
      fill(page, steps);
    }
  };
  // Home, the pages of their own that belong with it (the map), the three
  // modules in their order, and groups the window does not know (each a
  // page named after its first module).
  groupPage(groups::kHome);
  ownPages(Module::Section::Study);
  for (const QString &g : {groups::kCatalog, groups::kWaveform, groups::kMl})
    groupPage(g);
  QStringList unknown;
  for (const Made &x : std::as_const(made))
    if (!x.step.group.isEmpty() && !GroupPage::isGroup(x.step.group) &&
        !unknown.contains(x.step.group))
      unknown << x.step.group;
  for (const QString &g : std::as_const(unknown))
    groupPage(g);
  // Below the divider: the tools, then the settings.
  const int above = int(pageList_.size());
  ownPages(Module::Section::Tools);
  ownPages(Module::Section::Footer);
  if (above > 0 && int(pageList_.size()) > above) {
    auto *divider = new QFrame(this);
    divider->setObjectName(QStringLiteral("navDivider"));
    navLayout_->insertSpacing(above, 12);
    navLayout_->insertWidget(above + 1, divider);
    navLayout_->insertSpacing(above + 2, 8);
  }
  navLayout_->addStretch(1);
  // The steps of a group, for pages that list them (Home's module cards).
  if (ctx_.nav)
    ctx_.nav->setDirectory([this](const QString &group) {
      QList<StepInfo> out;
      for (const Page &p : std::as_const(pageList_))
        if (p.id == group && !p.own)
          for (int i = 0; i < p.page->count(); ++i) {
            const Step &st = p.page->step(i);
            out << StepInfo{st.id, group, st.title ? st.title() : st.id};
          }
      return out;
    });
}

void MainWindow::addPage(const QString &id, GroupPage *page, Module *own) {
  const int index = int(pageList_.size());
  Page p;
  p.id = id;
  p.page = page;
  p.own = own;
  auto *b = new QToolButton(this);
  b->setObjectName(QStringLiteral("nav"));
  b->setProperty("page", id);
  if (id == groups::kHome)
    b->setProperty("home", true);
  b->setIconSize(QSize(18, 18));
  b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  b->setCheckable(true);
  b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  b->setCursor(Qt::PointingHandCursor);
  navGroup_->addButton(b, index);
  navLayout_->addWidget(b);
  connect(b, &QToolButton::clicked, this, [this, index] { setCurrent(index); });
  p.nav = b;
  pages_->addWidget(page);
  connect(page, &GroupPage::currentChanged, this, [this, page] {
    if (current_ >= 0 && pageList_[current_].page == page) {
      updateHeader();
      updateStudyBar();
    }
  });
  pageList_ << p;
}

void MainWindow::buildMenus() {
  // File: the study.
  fileMenu_ = menuBar()->addMenu(QString());
  fileMenu_->setToolTipsVisible(true);
  newStudyAction_ = fileMenu_->addAction(QString(), QKeySequence::New, this,
                                         &MainWindow::newStudyRequested);
  openStudyAction_ = fileMenu_->addAction(QString(), QKeySequence::Open, this,
                                          &MainWindow::openStudyRequested);
  recentMenu_ = fileMenu_->addMenu(QString());
  recentMenu_->setToolTipsVisible(true);
  connect(recentMenu_, &QMenu::aboutToShow, this, &MainWindow::fillRecentMenu);
  fileMenu_->addSeparator();
  studyInputsAction_ = fileMenu_->addAction(
      QString(), this, &MainWindow::studyInputsRequested);
  studyFolderAction_ = fileMenu_->addAction(QString(), this, [this] {
    if (ctx_.study && ctx_.study->isOpen())
      QDesktopServices::openUrl(
          QUrl::fromLocalFile(ctx_.study->study().dir));
  });
  studyFolderAction_->setShortcut(
      QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
  reloadStudyAction_ = fileMenu_->addAction(QString(), this, [this] {
    QString error;
    if (ctx_.study && !ctx_.study->reload(&error))
      showNotice(error);
  });
  closeStudyAction_ = fileMenu_->addAction(QString(), this, [this] {
    if (ctx_.study)
      ctx_.study->close();
  });
  closeStudyAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_W));
  fileMenu_->addSeparator();
  quitAction_ = fileMenu_->addAction(QString(), QKeySequence::Quit, this,
                                     &QWidget::close);

  // View: the pages (Ctrl+1 …), the jobs panel, language and theme.
  viewMenu_ = menuBar()->addMenu(QString());
  for (int i = 0; i < int(pageList_.size()); ++i) {
    QAction *a = viewMenu_->addAction(QString());
    if (i < 9)
      a->setShortcut(QKeySequence(Qt::CTRL | (Qt::Key_1 + i)));
    connect(a, &QAction::triggered, this, [this, i] { setCurrent(i); });
    pageList_[i].action = a;
  }
  viewMenu_->addSeparator();
  jobsAction_ = viewMenu_->addAction(QString());
  jobsAction_->setCheckable(true);
  jobsAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_J));
  connect(jobsAction_, &QAction::triggered, this,
          [this](bool on) { setJobsVisible(on); });
  languageMenu_ = viewMenu_->addMenu(QString());
  auto *group = new QActionGroup(this);
  for (const QString &code : I18n::available()) {
    QAction *a = languageMenu_->addAction(QLocale(code).nativeLanguageName());
    a->setCheckable(true);
    a->setChecked(code == i18n_->current());
    a->setData(code);
    group->addAction(a);
    connect(a, &QAction::triggered, this,
            [this, code] { i18n_->setLanguage(code); });
  }
  connect(i18n_, &I18n::languageChanged, this, [group](const QString &code) {
    for (QAction *a : group->actions())
      a->setChecked(a->data().toString() == code);
  });
  themeMenu_ = viewMenu_->addMenu(QString());
  auto *themeGroup = new QActionGroup(this);
  for (Theme::Mode m :
       {Theme::Mode::System, Theme::Mode::Light, Theme::Mode::Dark}) {
    QAction *a = themeMenu_->addAction(QString());
    a->setCheckable(true);
    a->setData(int(m));
    a->setChecked(ctx_.theme && ctx_.theme->mode() == m);
    themeGroup->addAction(a);
    themeActions_ << a;
    connect(a, &QAction::triggered, this, [this, m] {
      if (ctx_.theme)
        ctx_.theme->setMode(m);
    });
  }
  helpMenu_ = menuBar()->addMenu(QString());
  helpMenu_->setToolTipsVisible(true);
  manualAction_ = helpMenu_->addAction(QString(), this, [] {
    QDesktopServices::openUrl(QUrl(manualUrl()));
  });
  manualAction_->setShortcut(QKeySequence::HelpContents);
  reportAction_ = helpMenu_->addAction(QString(), this, [this] {
    // The report asks for the diagnostics: have them on the clipboard.
    QGuiApplication::clipboard()->setText(diagnostics());
    QDesktopServices::openUrl(QUrl(reportUrl()));
  });
  diagnosticsAction_ = helpMenu_->addAction(QString(), this, [this] {
    QGuiApplication::clipboard()->setText(diagnostics());
    stripText_->setProperty("last", tr("Diagnostics copied to the clipboard"));
    updateStrip();
  });
  helpMenu_->addSeparator();
  updates_ = new UpdateCheck(ctx_.settings, this, this);
  updates_->runningJobs = [this] { return ctx_.jobs->runningCount(); };
  updates_->closeForUpdate = [this] { return closeForUpdate(); };
  checkUpdatesAction_ =
      helpMenu_->addAction(QString(), this, [this] { updates_->check(false); });
  updatesOnStartAction_ = helpMenu_->addAction(QString());
  updatesOnStartAction_->setCheckable(true);
  updatesOnStartAction_->setChecked(
      ctx_.settings->value(UpdateCheck::kSettingOnStart, true).toBool());
  connect(updatesOnStartAction_, &QAction::toggled, this, [this](bool on) {
    ctx_.settings->setValue(UpdateCheck::kSettingOnStart, on);
  });
  helpMenu_->addSeparator();
  aboutAction_ = helpMenu_->addAction(QString(), this, [this] {
    QMessageBox::about(
        this, tr("About sismokaos-gui"),
        tr("<b>sismokaos-gui %1</b><br>A desktop front end for the sismokaos "
           "tools: feature extraction, classification and AFAD/TDVMS "
           "downloads.<br>Qt %2")
                .arg(QCoreApplication::applicationVersion(),
                     QLatin1String(qVersion())) +
            tr("<br><br>Copyright (C) 2026 H. Oğuz Bolat.<br>This program "
               "comes with ABSOLUTELY NO WARRANTY. It is free software, and "
               "you are welcome to redistribute it under the terms of the "
               "GNU General Public License, version 3 or (at your option) "
               "any later version: "
               "<a href=\"https://www.gnu.org/licenses/gpl-3.0.html\">"
               "gnu.org/licenses/gpl-3.0</a>. Source: "
               "<a href=\"https://github.com/SismoKaos-Research/"
               "sismokaos-gui\">github.com/SismoKaos-Research/"
               "sismokaos-gui</a>."));
  });
}

void MainWindow::showModule(const QString &id) {
  // A step, a module's first step, or a page as it was left.
  QString step = stepPlaces_.contains(id) ? id : firstStep_.value(id);
  if (!step.isEmpty()) {
    const StepPlace &at = stepPlaces_[step];
    setCurrent(at.page, at.tab);
    return;
  }
  for (int i = 0; i < int(pageList_.size()); ++i)
    if (pageList_[i].id == id) {
      setCurrent(i);
      return;
    }
}

void MainWindow::addHeaderWidget(QWidget *w) {
  headerExtras_->addWidget(w, 0, Qt::AlignVCenter);
}

void MainWindow::addSidebarWidget(QWidget *w) {
  w->setParent(studyCard_);
  studyCard_->layout()->addWidget(w);
  studyCard_->show();
  // A click anywhere on the card is a click on the widget's button.
  studyCard_->setCursor(Qt::PointingHandCursor);
  studyCardCaption_->setAttribute(Qt::WA_TransparentForMouseEvents);
  studyCard_->installEventFilter(this);
}

bool MainWindow::eventFilter(QObject *o, QEvent *e) {
  if (o == studyCard_ && e->type() == QEvent::MouseButtonRelease &&
      static_cast<QMouseEvent *>(e)->button() == Qt::LeftButton) {
    const auto buttons = studyCard_->findChildren<QToolButton *>();
    if (!buttons.isEmpty()) {
      if (buttons.first()->menu())
        buttons.first()->showMenu();
      else
        buttons.first()->click();
      return true;
    }
  }
  return QMainWindow::eventFilter(o, e);
}

QStringList MainWindow::pageIds() const {
  QStringList out;
  for (const Page &p : pageList_)
    out << p.id;
  return out;
}

QStringList MainWindow::stepIds() const {
  QStringList out;
  for (const Page &p : pageList_)
    for (int i = 0; i < p.page->count(); ++i)
      out << p.page->step(i).id;
  return out;
}

QString MainWindow::currentPage() const {
  return current_ >= 0 ? pageList_[current_].id : QString();
}

QString MainWindow::currentStep() const {
  if (current_ < 0)
    return {};
  const GroupPage *p = pageList_[current_].page;
  return p->current() >= 0 ? p->step(p->current()).id : QString();
}

QString MainWindow::pageOf(const QString &stepId) const {
  const auto it = stepPlaces_.constFind(stepId);
  return it == stepPlaces_.constEnd() ? QString() : pageList_[it->page].id;
}

GroupPage *MainWindow::page(const QString &pageId) const {
  for (const Page &p : pageList_)
    if (p.id == pageId)
      return p.page;
  return nullptr;
}

QString MainWindow::nextTarget() const {
  if (current_ < 0)
    return {};
  const Page &p = pageList_[current_];
  // Only the three modules lead on: to their next step, and from the last
  // one to the next module.
  if (p.own || GroupPage::number(p.id) == 0)
    return {};
  const int tab = p.page->current();
  if (tab >= 0 && tab + 1 < p.page->count())
    return p.page->step(tab + 1).id;
  for (int i = current_ + 1; i < int(pageList_.size()); ++i)
    if (!pageList_[i].own && GroupPage::number(pageList_[i].id) > 0)
      return pageList_[i].id;
  return {};
}

QString MainWindow::nextText() const {
  const QString target = nextTarget();
  if (target.isEmpty())
    return {};
  QString name;
  if (const auto it = stepPlaces_.constFind(target);
      it != stepPlaces_.constEnd()) {
    const Step &st = pageList_[it->page].page->step(it->tab);
    name = st.title ? st.title() : st.id;
  } else {
    name = GroupPage::navTitle(target);
  }
  return tr("Next: %1 →").arg(name);
}

void MainWindow::showJobs(Job *job) {
  setJobsVisible(true);
  if (job && ctx_.jobs->rowOf(job) >= 0)
    jobsPanel_->showJob(job);
}

void MainWindow::showNotice(const QString &text) {
  noticeText_->setText(text);
  notice_->setVisible(!text.isEmpty());
}

void MainWindow::updateStudyBar() {
  // The steps of the study workflow say "no study is open" and offer New and
  // Open. (Home says it in its own way.)
  const auto it = stepPlaces_.constFind(currentStep());
  const bool studyStep = it != stepPlaces_.constEnd() && it->module &&
                         it->module->section() == Module::Section::Study;
  studyBar_->setVisible(studyStep && ctx_.study && !ctx_.study->isOpen());
}

QString MainWindow::titleFor(const QString &studyName) {
  return studyName.isEmpty()
             ? QStringLiteral("sismokaos-gui")
             : studyName + QStringLiteral(" — sismokaos-gui");
}

void MainWindow::updateStudyState() {
  const bool open = ctx_.study && ctx_.study->isOpen();
  setWindowTitle(titleFor(open ? ctx_.study->study().name : QString()));
  for (QAction *a : {closeStudyAction_, reloadStudyAction_, studyFolderAction_,
                     studyInputsAction_})
    a->setEnabled(open);
  updateStudyBar();
}

void MainWindow::fillRecentMenu() {
  recentMenu_->clear();
  const QStringList dirs =
      ctx_.study ? ctx_.study->recent() : QStringList();
  const QFontMetrics fm(recentMenu_->font());
  for (const QString &dir : dirs) {
    // The study's own name, and where it is, shortened in the middle.
    const QString where = fm.elidedText(
        QDir::toNativeSeparators(QFileInfo(dir).absolutePath()),
        Qt::ElideMiddle, 320);
    QAction *a = recentMenu_->addAction(
        QStringLiteral("%1   —   %2")
            .arg(study::StudyStore::nameOf(dir).replace(
                     QLatin1Char('&'), QStringLiteral("&&")),
                 QString(where).replace(QLatin1Char('&'),
                                        QStringLiteral("&&"))));
    a->setToolTip(QDir::toNativeSeparators(dir));
    a->setCheckable(true);
    a->setChecked(ctx_.study->isOpen() && ctx_.study->study().dir == dir);
    connect(a, &QAction::triggered, this,
            [this, dir] { emit openStudyPathRequested(dir); });
  }
  if (dirs.isEmpty()) {
    QAction *none = recentMenu_->addAction(tr("No study has been opened yet"));
    none->setEnabled(false);
  }
}

QString MainWindow::studyFolderOf(const QMimeData *mime) {
  if (!mime || !mime->hasUrls() || mime->urls().size() != 1)
    return {};
  const QUrl url = mime->urls().first();
  if (!url.isLocalFile())
    return {};
  const QFileInfo fi(url.toLocalFile());
  const QString file = study::Study::kFileName;
  if (fi.isDir() && QFileInfo::exists(QDir(fi.filePath()).filePath(file)))
    return fi.absoluteFilePath();
  if (fi.isFile() && fi.fileName() == file)
    return fi.absolutePath();
  return {};
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e) {
  if (!studyFolderOf(e->mimeData()).isEmpty())
    e->acceptProposedAction();
  else
    QMainWindow::dragEnterEvent(e);
}

bool MainWindow::openDropped(const QMimeData *mime) {
  const QString dir = studyFolderOf(mime);
  if (dir.isEmpty())
    return false;
  // After the drop has returned to the file manager it came from.
  QTimer::singleShot(0, this,
                     [this, dir] { emit openStudyPathRequested(dir); });
  return true;
}

void MainWindow::dropEvent(QDropEvent *e) {
  if (openDropped(e->mimeData()))
    e->acceptProposedAction();
  else
    QMainWindow::dropEvent(e);
}

void MainWindow::updateKeepAwake() {
  const bool wanted =
      ctx_.settings
          ->value(QLatin1String(appsettings::kKeepAwakeKey),
                  appsettings::kKeepAwakeDefault)
          .toBool() &&
      ctx_.jobs->runningCount() > 0;
  keepAwake_->setActive(wanted);
}

QString MainWindow::diagnostics() const {
  DiagnosticsInput in;
  in.jobs = ctx_.jobs;
  in.study = ctx_.study;
  in.language = i18n_->current();
  in.theme = !ctx_.theme                               ? QStringLiteral("none")
             : ctx_.theme->mode() == Theme::Mode::Dark ? QStringLiteral("dark")
             : ctx_.theme->mode() == Theme::Mode::Light
                 ? QStringLiteral("light")
                 : QStringLiteral("system");
  return diagnosticsText(in);
}

// The window is put back where it was on the same arrangement of screens;
// on another one (a laptop without its monitor) it starts at a default size
// on the primary screen rather than where a screen used to be.
QString MainWindow::geometryKey() const {
  QByteArray layout;
  for (const QScreen *s : QGuiApplication::screens()) {
    const QRect g = s->geometry();
    layout += QByteArray::number(g.x()) + ',' + QByteArray::number(g.y()) +
              ',' + QByteArray::number(g.width()) + ',' +
              QByteArray::number(g.height()) + ';';
  }
  return QStringLiteral("ui/geometry-") +
         QString::fromLatin1(
             QCryptographicHash::hash(layout, QCryptographicHash::Sha1)
                 .toHex()
                 .left(10));
}

void MainWindow::restoreWindowGeometry() {
  QByteArray saved = ctx_.settings->value(geometryKey()).toByteArray();
  bool restored = !saved.isEmpty() && restoreGeometry(saved);
  if (restored) {
    // Enough of the title bar on some screen to take hold of.
    bool reachable = false;
    const QRect top(frameGeometry().topLeft(), QSize(width(), 40));
    for (const QScreen *s : QGuiApplication::screens()) {
      const QRect hit = s->availableGeometry().intersected(top);
      reachable = reachable || (hit.width() >= 120 && hit.height() >= 20);
    }
    restored = reachable && width() >= 400 && height() >= 300;
  }
  if (!restored) {
    setWindowState(windowState() & ~(Qt::WindowMaximized | Qt::WindowFullScreen));
    QSize size(1280, 820);
    if (const QScreen *s = QGuiApplication::primaryScreen()) {
      const QRect avail = s->availableGeometry();
      size = size.boundedTo(avail.size() - QSize(40, 60));
      resize(size);
      move(avail.center() - QPoint(size.width() / 2, size.height() / 2));
    } else {
      resize(size);
    }
  }
}

void MainWindow::saveWindowGeometry() {
  ctx_.settings->setValue(geometryKey(), saveGeometry());
}

QString MainWindow::quitQuestion() const {
  QStringList lines;
  for (int i = 0; i < ctx_.jobs->rowCount(); ++i) {
    const Job *job = ctx_.jobs->jobAt(i);
    if (job->state() != Job::State::Running)
      continue;
    lines << tr("• %1, running for %2")
                 .arg(job->name(), JobModel::elapsedText(job->elapsedMs()));
  }
  // A long list says the same with its first lines.
  const int more = int(lines.size()) - 8;
  if (more > 0) {
    lines = lines.mid(0, 8);
    lines << tr("… and %n more", nullptr, more);
  }
  // What waits its turn would not run at all.
  const int queued = queuedWork();
  return tr("%n job(s) are still running:", nullptr,
            ctx_.jobs->runningCount()) +
         QLatin1Char('\n') + lines.join(QLatin1Char('\n')) +
         (queued > 0 ? QLatin1Char('\n') +
                           tr("%n more are queued and will not run.", nullptr,
                              queued)
                     : QString()) +
         QStringLiteral("\n\n") +
         tr("Quitting stops them. What a run has not finished is lost and "
            "starts again next time; finished runs are kept.");
}

int MainWindow::queuedWork() const {
  return ctx_.jobs->queuedCount() + (ctx_.queue ? ctx_.queue->waiting() : 0);
}

bool MainWindow::closeForUpdate() {
  closingForUpdate_ = true;
  const bool closed = close();
  closingForUpdate_ = false;
  return closed;
}

void MainWindow::setCurrent(int index, int tab) {
  if (index < 0 || index >= int(pageList_.size()))
    return;
  current_ = index;
  const Page &p = pageList_[index];
  p.nav->setChecked(true);
  pages_->setCurrentWidget(p.page);
  if (tab >= 0)
    p.page->setCurrent(tab);
  updateHeader();
  updateStudyBar();
}

void MainWindow::updateHeader() {
  if (current_ < 0)
    return;
  const Page &p = pageList_[current_];
  const Module *first =
      p.page->count() > 0 ? stepPlaces_.value(p.page->step(0).id).module
                          : nullptr;
  // A page of its own, or a group the window does not know, goes by its
  // module's name.
  const bool known = !p.own && GroupPage::isGroup(p.id);
  const Module *named = p.own ? p.own : first;
  const QString title =
      known ? GroupPage::pageTitle(p.id) : (named ? named->title() : p.id);
  const QString desc = known ? GroupPage::description(p.id)
                             : (named ? named->description() : QString());
  pageTitle_->setText(title);
  pageDesc_->setText(desc);
  // A page of several steps has their tabs right under the title, each
  // with its own line: the page's line would only push them down, and is
  // the title's tooltip there.
  const bool tabbed = p.page->count() > 1;
  pageDesc_->setVisible(!desc.isEmpty() && !tabbed);
  pageTitle_->setToolTip(tabbed ? ui::helpText(desc) : QString());
  updateNext();
}

bool MainWindow::stepLeadsOn() const {
  if (current_ < 0)
    return false;
  const GroupPage *page = pageList_[current_].page;
  const int tab = page->current();
  if (tab < 0 || tab >= page->count() || !page->step(tab).widget)
    return false;
  const QWidget *step = page->step(tab).widget;
  const QList<QAbstractButton *> buttons =
      step->findChildren<QAbstractButton *>();
  for (const QAbstractButton *b : buttons)
    if (b->property("look").toString() == QLatin1String("dark") &&
        b->isVisibleTo(step))
      return true;
  return false;
}

void MainWindow::updateNext() {
  // One way on per page: a step that shows its own (a dark button: "Next:
  // get waveforms →", "Split into sub-regions") knows better than the order
  // of the tabs, and the header's button stays away.
  const QString next = stepLeadsOn() ? QString() : nextText();
  if (next_->text() != next)
    next_->setText(next);
  if (next_->isHidden() == !next.isEmpty())
    next_->setVisible(!next.isEmpty());
}

void MainWindow::setJobsVisible(bool on) {
  jobsPanel_->parentWidget()->setVisible(on);
  jobsAction_->setChecked(on);
  jobsToggle_->setText(on ? tr("Jobs ▾") : tr("Jobs ▴"));
}

void MainWindow::updateStrip() {
  const int running = ctx_.jobs->runningCount();
  QString text;
  if (running > 0) {
    text = tr("%n job(s) running", nullptr, running);
    // What waits its turn, in the jobs table or on the Runs page.
    if (const int queued = queuedWork())
      text += QStringLiteral(", ") + tr("%n queued", nullptr, queued);
    for (int i = ctx_.jobs->rowCount() - 1; i >= 0; --i) {
      const Job *job = ctx_.jobs->jobAt(i);
      if (job->state() != Job::State::Running)
        continue;
      text += QStringLiteral(" · ") + job->name();
      const ProgressState &p = job->progress();
      if (!p.text.isEmpty())
        text += QStringLiteral(" · ") + p.text;
      if (p.fraction >= 0)
        text += QStringLiteral(" · %1%").arg(qRound(p.fraction * 100));
      break;
    }
  } else {
    const QString last = stripText_->property("last").toString();
    text = last.isEmpty() ? tr("No jobs running") : last;
  }
  text = text.toHtmlEscaped();
  if (running == 0 && lastFailed_)
    text = QStringLiteral("<a href=\"job\">%1</a>")
               .arg(text + QStringLiteral(" · ") +
                    tr("show what went wrong").toHtmlEscaped());
  stripText_->setText(text);
  const bool idle = running == 0;
  if (stripDot_->property("idle").toBool() != idle) {
    stripDot_->setProperty("idle", idle);
    stripDot_->style()->unpolish(stripDot_);
    stripDot_->style()->polish(stripDot_);
  }
}

void MainWindow::syncThemeButtons() {
  if (!ctx_.theme || !themeButtons_[0])
    return;
  const bool dark = ctx_.theme->dark();
  themeButtons_[0]->setChecked(!dark);
  themeButtons_[1]->setChecked(dark);
}

void MainWindow::restyle() {
  if (!ctx_.theme)
    return;
  logo_->setPixmap(
      ctx_.theme->icon(QStringLiteral("brand"), QColor(0x3b, 0x82, 0xf6))
          .pixmap(26, 26));
  for (const Page &p : std::as_const(pageList_)) {
    const QString icon = p.own ? p.own->iconId() : GroupPage::iconId(p.id);
    p.nav->setIcon(ctx_.theme->navIcon(icon.isEmpty() ? p.id : icon));
  }
  for (QAction *a : themeActions_)
    a->setChecked(Theme::Mode(a->data().toInt()) == ctx_.theme->mode());
}

void MainWindow::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QMainWindow::changeEvent(e);
}

void MainWindow::closeEvent(QCloseEvent *e) {
  if (ctx_.jobs->runningCount() > 0) {
    // An update has asked already; anything else names what would be lost.
    bool stop = closingForUpdate_;
    if (!stop) {
      const QString question = quitQuestion();
      if (confirmQuit) {
        stop = confirmQuit(question);
      } else {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(tr("Jobs still running"));
        box.setText(question);
        QPushButton *quit =
            box.addButton(tr("Stop them and quit"), QMessageBox::DestructiveRole);
        QPushButton *stay =
            box.addButton(tr("Keep running"), QMessageBox::RejectRole);
        box.setDefaultButton(stay);
        box.setEscapeButton(stay);
        box.exec();
        stop = box.clickedButton() == quit;
      }
    }
    if (!stop) {
      e->ignore();
      return;
    }
    for (int i = 0; i < ctx_.jobs->rowCount(); ++i)
      ctx_.jobs->jobAt(i)->cancel();
  }
  keepAwake_->setActive(false);
  saveWindowGeometry();
  ctx_.settings->setValue("ui/split", split_->saveState());
  if (!currentStep().isEmpty())
    ctx_.settings->setValue("ui/page", currentStep());
  // The settings are safe; now the jobs are let come to their stop.
  ctx_.settings->sync();
  waitForStoppingJobs();
  QMainWindow::closeEvent(e);
}

QStringList MainWindow::stoppingJobs() const {
  QStringList names;
  for (int i = 0; i < ctx_.jobs->rowCount(); ++i)
    if (auto *task = qobject_cast<TaskJob *>(ctx_.jobs->jobAt(i));
        task && !task->wait(0))
      names << task->name();
  return names;
}

void MainWindow::waitForStoppingJobs() {
  // A job that was told to stop is still in the step it was in: a file
  // being unpacked ends at once, a model being fitted only when the fit
  // does. Its thread cannot be taken away from it (that ends the whole
  // process, uncleanly), so it is waited for, where the user can see what
  // for. After ten seconds the wait can be given up: the application then
  // ends at once and leaves the job's temporary files, which the study's
  // clean-up removes.
  if (stoppingJobs().isEmpty())
    return;
  QDialog box(this);
  box.setWindowTitle(tr("Stopping…"));
  box.setModal(true);
  box.setWindowFlag(Qt::WindowCloseButtonHint, false);
  auto *text = new QLabel(&box);
  text->setWordWrap(true);
  text->setMinimumWidth(420);
  auto *now = new QPushButton(tr("Quit now"), &box);
  now->setEnabled(false);
  now->setToolTip(ui::helpText(
      tr("Ends the application without waiting for the step to finish. "
         "Results that were finished are safe; the temporary files of the "
         "stopped runs stay on disk until \"Clean up leftovers\" on the "
         "Runs page removes them.")));
  auto *layout = new QVBoxLayout(&box);
  layout->addWidget(text);
  layout->addWidget(now, 0, Qt::AlignRight);
  bool giveUp = false;
  connect(now, &QPushButton::clicked, &box, [&giveUp] { giveUp = true; });
  QElapsedTimer waited;
  waited.start();
  box.show();
  for (;;) {
    const QStringList names = stoppingJobs();
    if (names.isEmpty())
      break;
    text->setText(
        tr("Waiting for %n job(s) to stop: %1.\n\nA job stops at the end of "
           "the step it is in. Most steps end within seconds; fitting one "
           "model can take minutes.",
           nullptr, int(names.size()))
            .arg(names.join(QStringLiteral(", "))));
    now->setEnabled(waited.elapsed() > 10000);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
    QThread::msleep(30);
    if (giveUp) {
      if (quitWithoutWaiting)
        quitWithoutWaiting(); // tests
      else
        std::_Exit(0); // no destructors: a running thread cannot be destroyed
      return;
    }
  }
}

void MainWindow::retranslate() {
  updateStudyState();
  for (int index = 0; index < int(pageList_.size()); ++index) {
    const Page &p = pageList_[index];
    const bool known = !p.own && GroupPage::isGroup(p.id);
    const Module *first =
        p.page->count() > 0 ? stepPlaces_.value(p.page->step(0).id).module
                            : nullptr;
    const Module *named = p.own ? p.own : first;
    const QString title =
        known ? GroupPage::navTitle(p.id) : (named ? named->title() : p.id);
    const QString desc = known ? GroupPage::description(p.id)
                               : (named ? named->description() : QString());
    p.nav->setText(QStringLiteral("  ") + title);
    // Setting the text resets a button's shortcut (to its mnemonic).
    if (index < 9)
      p.nav->setShortcut(QKeySequence(Qt::ALT | (Qt::Key_1 + index)));
    p.nav->setToolTip(ui::helpText(desc));
    if (p.action) {
      p.action->setText(QString(title).replace(QLatin1Char('&'),
                                               QStringLiteral("&&")));
      p.action->setStatusTip(desc);
    }
    p.page->retranslate();
  }
  brandSub_->setText(tr("Seismology toolkit"));
  studyCardCaption_->setText(ui::caps(tr("Study")));
  studyBarText_->setText(
      tr("No study is open. A study is a folder that keeps the earthquakes "
         "you compare, their settings and their results."));
  studyBarNew_->setText(tr("New study…"));
  studyBarNew_->setToolTip(ui::helpText(
      tr("Starts a study in a folder you choose; its results are written "
         "there.")));
  studyBarOpen_->setText(tr("Open study…"));
  studyBarOpen_->setToolTip(
      ui::helpText(tr("Opens an existing study folder (the one holding "
                      "study.toml).")));
  noticeClose_->setText(tr("Dismiss"));
  sideFoot_->setText(QStringLiteral("v%1 · GPL-3.0-or-later")
                         .arg(QCoreApplication::applicationVersion()));
  if (current_ >= 0)
    setCurrent(current_);
  jobsAction_->setText(tr("Jobs"));
  setJobsVisible(jobsPanel_->parentWidget()->isVisible());
  updateStrip();
  fileMenu_->setTitle(tr("&File"));
  newStudyAction_->setText(tr("&New study…"));
  newStudyAction_->setToolTip(
      tr("Starts a study in a folder you choose; its results are written "
         "there."));
  openStudyAction_->setText(tr("&Open study…"));
  openStudyAction_->setToolTip(
      tr("Opens an existing study folder (the one holding study.toml). A "
         "study folder can also be dropped on the window."));
  recentMenu_->setTitle(tr("Open &recent"));
  studyInputsAction_->setText(tr("Study &inputs…"));
  studyInputsAction_->setToolTip(
      tr("The earthquake catalog and the waveform folders of the open "
         "study."));
  studyFolderAction_->setText(tr("Open the study &folder"));
  studyFolderAction_->setToolTip(
      tr("Shows the open study's folder, with its results, in the file "
         "manager."));
  reloadStudyAction_->setText(tr("Re&load the study from disk"));
  reloadStudyAction_->setToolTip(
      tr("Reads study.toml again, after it was edited outside the "
         "application."));
  closeStudyAction_->setText(tr("&Close study"));
  quitAction_->setText(tr("&Quit"));
  if (themeButtons_[0]) {
    themeButtons_[0]->setToolTip(ui::helpText(
        tr("Light theme: white pages. \"Follow the system\" is in View → "
           "Theme and in the Settings.")));
    themeButtons_[1]->setToolTip(ui::helpText(
        tr("Dark theme. \"Follow the system\" is in View → Theme and in "
           "the Settings.")));
  }
  manualAction_->setText(tr("Open the &manual"));
  manualAction_->setToolTip(
      tr("The manual of this version, on the web, at the first-study "
         "walk-through."));
  reportAction_->setText(tr("&Report a problem…"));
  reportAction_->setToolTip(
      tr("Opens the report form on the web and copies the diagnostics, so "
         "they can be pasted into it."));
  diagnosticsAction_->setText(tr("Copy &diagnostics"));
  diagnosticsAction_->setToolTip(
      tr("Copies the version, the system and the size of the open study to "
         "the clipboard, for a problem report. It holds no personal paths "
         "and no addresses."));
  viewMenu_->setTitle(tr("&View"));
  languageMenu_->setTitle(tr("&Language"));
  themeMenu_->setTitle(tr("&Theme"));
  const QStringList themeNames = {tr("Follow the system"), tr("Light"),
                                  tr("Dark")};
  for (int i = 0; i < themeActions_.size(); ++i)
    themeActions_[i]->setText(themeNames[i]);
  helpMenu_->setTitle(tr("&Help"));
  aboutAction_->setText(tr("&About"));
  checkUpdatesAction_->setText(tr("Check for &updates…"));
  updatesOnStartAction_->setText(tr("Check for updates at start"));
}

} // namespace skg
