// The main window: a sidebar of pages, the current page under a header with
// its title, its description and a "Next: … →" button, and a status strip
// at the bottom that opens the jobs panel.
//
// The sidebar, top to bottom: the brand and the study card (the study
// switcher, addSidebarWidget()), Home, the pages of their own in the Study
// section (the map), "1. Catalog", "2. Waveforms", "3. Machine learning",
// a divider, then the other pages of their own (early warning, settings).
// Home and the three numbered entries are group pages of steps (app/
// grouppage.h); core/module.h says how a module's steps reach them.
// Alt+1… and Ctrl+1… pick the sidebar's pages in order.
//
// It also carries what belongs to the application as a whole: the menus
// (File: the study; View: the pages, the jobs, language and theme; Help: the
// manual, a problem report, the diagnostics, updates), the window title with
// the open study's name, a study folder dropped on the window, the question
// at quitting with jobs running, and the notifications when long jobs end
// (app/notifier.h).
#pragma once

#include <QHash>
#include <QList>
#include <QMainWindow>
#include <QPointer>

#include <functional>

#include "core/module.h"
#include "core/moduleregistry.h"

class QAbstractButton;
class QActionGroup;
class QButtonGroup;
class QFrame;
class QHBoxLayout;
class QLabel;
class QMenu;
class QMimeData;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;

namespace skg {

class GroupPage;
class I18n;
class Job;
class JobNotifier;
class JobsPanel;
class KeepAwake;
class UpdateCheck;

class MainWindow : public QMainWindow {
  Q_OBJECT
public:
  MainWindow(AppContext ctx, ModuleRegistry &modules, I18n *i18n,
             QWidget *parent = nullptr);

  // Brings forward the page and step of this id: a step's id, a module's id
  // (its first step), a group's id or a page's id (its current step).
  // Unknown ids are ignored.
  void showModule(const QString &id);
  // A widget placed in the page header, left of the language switch.
  void addHeaderWidget(QWidget *w);
  // A widget in the sidebar's study card, under the brand (the study
  // switcher). The card's caption says "Study".
  void addSidebarWidget(QWidget *w);

  // The sidebar's pages in order: a group's id, or the id of the module
  // whose own page it is.
  QStringList pageIds() const;
  // Every step's id, page by page in sidebar order.
  QStringList stepIds() const;
  // The page and the step on screen.
  QString currentPage() const;
  QString currentStep() const;
  // The page a step is on, and the group page of that id (null if none).
  QString pageOf(const QString &stepId) const;
  GroupPage *page(const QString &pageId) const;
  // What the header's "Next" button says and where it goes (empty when it
  // is hidden).
  QString nextText() const;
  QString nextTarget() const;
  // Opens the jobs panel, with `job` selected when given.
  void showJobs(Job *job = nullptr);
  // A line under the header the user closes (a study that would not reopen).
  void showNotice(const QString &text);

  // The study folder a drop means: a folder holding study.toml, or that file
  // itself; empty for anything else.
  static QString studyFolderOf(const QMimeData *mime);
  // What a drop on the window does: true when it was a study, whose opening
  // is then asked for (openStudyPathRequested).
  bool openDropped(const QMimeData *mime);
  // What the title bar says for a study of this name (empty: none open).
  static QString titleFor(const QString &studyName);
  // The question asked at quitting while jobs run: which jobs, and for how
  // long each has been running.
  QString quitQuestion() const;
  // Work that waits its turn: queued jobs, and the Runs page's queue.
  int queuedWork() const;
  // Asks it; true means "stop them and quit". Tests replace it.
  std::function<bool(const QString &question)> confirmQuit;
  // Jobs told to stop on quitting that are still in their step (by name),
  // and the wait for them, shown in a "Stopping…" window. The hook stands
  // in, in tests, for ending the process when the user gives the wait up.
  QStringList stoppingJobs() const;
  void waitForStoppingJobs();
  std::function<void()> quitWithoutWaiting;
  // Closes the window for an update: the jobs are stopped without a second
  // question. False when the window did not close.
  bool closeForUpdate();
  // The text of Help > Copy diagnostics.
  QString diagnostics() const;
  JobNotifier *notifier() const { return notifier_; }
  UpdateCheck *updates() const { return updates_; }

signals:
  // The "no study open" bar on the study pages, Home's buttons, and the
  // File menu.
  void newStudyRequested();
  void openStudyRequested();
  // A recent study, or a folder dropped on the window.
  void openStudyPathRequested(const QString &dir);
  // File > Study inputs…
  void studyInputsRequested();

protected:
  void changeEvent(QEvent *e) override;
  void closeEvent(QCloseEvent *e) override;
  void dragEnterEvent(QDragEnterEvent *e) override;
  void dropEvent(QDropEvent *e) override;
  bool eventFilter(QObject *o, QEvent *e) override;

private:
  void buildPages();
  void addPage(const QString &id, GroupPage *page, Module *own);
  void buildMenus();
  void fillRecentMenu();
  void retranslate();
  void restyle();
  void setCurrent(int index, int tab = -1);
  void updateHeader();
  // The header's "Next: … →": hidden while the step on screen shows a way
  // on of its own (a dark button).
  void updateNext();
  bool stepLeadsOn() const;
  void setJobsVisible(bool on);
  void updateStrip();
  void updateStudyBar();
  void updateStudyState();
  void updateKeepAwake();
  void restoreWindowGeometry();
  void saveWindowGeometry();
  QString geometryKey() const;

  AppContext ctx_;
  ModuleRegistry &modules_;
  I18n *i18n_;
  int current_ = -1;
  bool closingForUpdate_ = false;

  // A sidebar entry and its page.
  struct Page {
    QString id;
    GroupPage *page = nullptr;
    Module *own = nullptr; // the module of a page of its own
    QToolButton *nav = nullptr;
    QAction *action = nullptr; // View menu
  };
  // Where a step is: its page, its tab, its module.
  struct StepPlace {
    int page = -1;
    int tab = -1;
    Module *module = nullptr;
  };

  QVBoxLayout *sideLayout_;
  QVBoxLayout *navLayout_;
  QLabel *logo_;
  QLabel *brandSub_;
  QFrame *studyCard_;
  QLabel *studyCardCaption_;
  QLabel *sideFoot_;
  QButtonGroup *navGroup_;
  QList<Page> pageList_;                 // in sidebar order
  QHash<QString, StepPlace> stepPlaces_; // by step id
  QHash<QString, QString> firstStep_;    // module id -> its first step's id
  QStackedWidget *pages_;
  QLabel *pageTitle_;
  QLabel *pageDesc_;
  QPushButton *next_;
  QHBoxLayout *headerExtras_;
  QList<QPushButton *> langButtons_;
  // The light/dark switch beside the language: [0] light, [1] dark. The one
  // of the scheme in effect is checked (also when the mode follows the
  // system); a click sets that mode. "Follow the system" stays in View ->
  // Theme and in the Settings.
  QPushButton *themeButtons_[2] = {nullptr, nullptr};
  void syncThemeButtons();
  QSplitter *split_;
  JobsPanel *jobsPanel_;
  QLabel *stripDot_;
  QLabel *stripText_;
  QPushButton *jobsToggle_;
  QPointer<Job> lastFailed_; // the strip links to it
  QWidget *studyBar_;        // "no study open" with New / Open
  QLabel *studyBarText_;
  QPushButton *studyBarNew_;
  QPushButton *studyBarOpen_;
  QWidget *notice_;
  QLabel *noticeText_;
  QPushButton *noticeClose_;

  QMenu *fileMenu_;
  QMenu *recentMenu_;
  QMenu *viewMenu_;
  QMenu *languageMenu_;
  QMenu *themeMenu_;
  QMenu *helpMenu_;
  QAction *newStudyAction_;
  QAction *openStudyAction_;
  QAction *closeStudyAction_;
  QAction *reloadStudyAction_;
  QAction *studyFolderAction_;
  QAction *studyInputsAction_;
  QAction *quitAction_;
  QAction *jobsAction_;
  QAction *manualAction_;
  QAction *reportAction_;
  QAction *diagnosticsAction_;
  QAction *aboutAction_;
  QAction *checkUpdatesAction_;
  QAction *updatesOnStartAction_;
  QList<QAction *> themeActions_;
  UpdateCheck *updates_;
  JobNotifier *notifier_;
  KeepAwake *keepAwake_;
};

} // namespace skg
