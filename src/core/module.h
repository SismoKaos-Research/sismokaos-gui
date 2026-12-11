// The Module interface: what a part of the application contributes to the
// window.
//
// To add a module: create src/modules/<name>/ with its own CMakeLists.txt
// (see modules/placeholder for the smallest one), subclass Module, and
// register it in app/main.cpp. The module gets an AppContext with the jobs
// table (to start tools), the tool registry (to build commands) and the
// settings. All user-visible strings go through tr(); widgets re-read them on
// QEvent::LanguageChange.
//
// Pages, groups and steps. The sidebar lists pages. Most of the work lives
// in four group pages, each a row of numbered step tabs:
//
//   "home"      Ana Sayfa: the study's overview, then its runs
//   "catalog"   1. Katalog
//   "waveform"  2. Dalga Formu
//   "ml"        3. Makine Öğrenmesi
//
// A module joins a group by returning its id from group(); it then gives the
// group one step, its createWidget() under its own id and title. A module
// that wants several steps, possibly in several groups, overrides
// createSteps() instead and returns them, each with an id of its own (e.g.
// "features.preprocess"). A module with no group (group() empty) is a page
// of its own in the sidebar: in the upper block next to Home when its
// section() is Study (the map), under the divider otherwise (early warning,
// then settings). If such a module returns several steps, its page shows
// them as tabs too.
//
// Within a group, steps are ordered by Step::order, and equal orders by the
// order the modules are registered in app/main.cpp (and then the order
// createSteps() returns them in).
//
// Navigation: Navigator::show(id) with a step id, a module id (its first
// step), a group id or a page's id brings that page forward with that step
// current; the step's widget still receives `requested` with its args, as a
// page did before there were groups. With {kNavShow: false} in the args the
// window stays on the page and step it is on and the target still receives
// the request: a step's "Run for this case" hands its work to the Runs page
// this way without taking the user away (see kNavShow below).
#pragma once

#include <QList>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QWidget>

#include <functional>

namespace skg {

class JobModel;
class ToolRegistry;
class Theme;
namespace api {
class Backend;
} // namespace api
namespace study {
class StudyStore;
class ActiveCase;
} // namespace study

// The ids of the group pages (see the top of this file).
namespace groups {
inline const QString kHome = QStringLiteral("home");
inline const QString kCatalog = QStringLiteral("catalog");
inline const QString kWaveform = QStringLiteral("waveform");
inline const QString kMl = QStringLiteral("ml");
} // namespace groups

// A step as the rest of the application sees it: what Home lists under a
// module card, for example.
struct StepInfo {
  QString id;
  QString group;
  QString title; // translated
};

// Lets a page send the user to another page ("Next: get waveforms"). `args`
// carries what the target should show or prefill; a page that cares connects
// to `requested` and looks for its own id. May be null in tests.
class Navigator : public QObject {
  Q_OBJECT
public:
  using QObject::QObject;
  // `id`: a step, a module, a group or a page (see the top of this file), or
  // one of the kNav… ids below.
  void show(const QString &id, const QVariantMap &args = {}) {
    emit requested(id, args);
  }
  // The steps of a group, in order, as the window has them; empty before the
  // window is built and in tests that build no window. Titles are translated
  // at the time of the call.
  QList<StepInfo> steps(const QString &group) const {
    return directory_ ? directory_(group) : QList<StepInfo>{};
  }
  // Set by the main window.
  void setDirectory(std::function<QList<StepInfo>(const QString &)> d) {
    directory_ = std::move(d);
  }

signals:
  void requested(const QString &id, const QVariantMap &args);

private:
  std::function<QList<StepInfo>(const QString &)> directory_;
};

// An argument of Navigator::show() that the window reads. False: the window
// does not change page for the request (the page and step on screen stay),
// and the target still receives `requested` with all of its args. Absent or
// true: the target is brought forward. Every "Run for this case", "Run for
// every case" and "Run missing" button of a step sends
// Navigator::show("runs", {{"runRecipe", id}, …, {kNavShow, false}}).
inline const QString kNavShow = QStringLiteral("show");
// Whether a request with these args brings its target forward.
inline bool navShows(const QVariantMap &args) {
  return args.value(kNavShow, true).toBool();
}

// Navigator::show() with this id opens the jobs panel instead of a page;
// args "job" may hold the job's row in the JobModel to select it.
inline const QString kNavJobsPanel = QStringLiteral("@jobs");
// Navigator::show() with these asks the window for File > New study… and
// File > Open study… (Home's buttons).
inline const QString kNavNewStudy = QStringLiteral("@new-study");
inline const QString kNavOpenStudy = QStringLiteral("@open-study");

// Work that waits its turn outside the jobs table: the Runs page queues
// cells before they become jobs. A page that keeps such a queue reports how
// many wait (set(), under a name of its own); the shell adds them up for the
// status strip, the question at quitting, and for not announcing "all jobs
// have finished" between two queued runs. May be null in tests.
class WorkQueue : public QObject {
  Q_OBJECT
public:
  using QObject::QObject;
  void set(const QString &owner, int waiting) {
    waiting = waiting < 0 ? 0 : waiting;
    if (counts_.value(owner).toInt() == waiting)
      return;
    counts_.insert(owner, waiting);
    emit changed();
  }
  int waiting() const {
    int n = 0;
    for (auto it = counts_.cbegin(); it != counts_.cend(); ++it)
      n += it.value().toInt();
    return n;
  }
signals:
  void changed();

private:
  QVariantMap counts_;
};

struct AppContext {
  JobModel *jobs = nullptr;
  ToolRegistry *tools = nullptr;
  QSettings *settings = nullptr;
  Theme *theme = nullptr; // colours and icons of the current look
  study::StudyStore *study = nullptr; // the open study, if any
  Navigator *nav = nullptr;           // page-to-page navigation
  WorkQueue *queue = nullptr;         // what waits outside the jobs table
  // The case (and station) every page works on, shared by the context bars
  // and the tool pages' study bars (study/activecase.h). May be null in
  // tests; ActiveCase::of(study) finds it from the store as well.
  study::ActiveCase *active = nullptr;
  // The application's logic and state as services (api/backend.h): what a
  // page asks of the study, the runs, the catalogue, … goes through it, so
  // that another front end can do the same through skg-core. May be null in
  // tests that make none.
  api::Backend *api = nullptr;
};

// One tab of a page.
struct Step {
  // Unique in the application; Navigator::show(id) lands on it. The default
  // step of a module has the module's id.
  QString id;
  // The group page it is a tab of (groups::k…), or empty for the module's
  // own page.
  QString group;
  // The tab's title, and the line its tooltip shows; called again on every
  // language change, so they return tr() of their text.
  std::function<QString()> title;
  std::function<QString()> description;
  // The step's widget; the window takes it over.
  QWidget *widget = nullptr;
  // Place within the group (see the top of this file).
  int order = 0;
};

class Module : public QObject {
  Q_OBJECT
public:
  using QObject::QObject;

  // For a module with a page of its own: where it appears in the sidebar
  // (see the top of this file). For a module in a group: whether its steps
  // belong to the study workflow (Study: the window offers New and Open
  // study over them while none is open) or are tools that work without one.
  enum class Section { Study, Tools, Footer };

  // Stable identifier used in settings keys; never translated.
  virtual QString id() const = 0;
  // Sidebar and page title (or the step's title in a group), and the one
  // line under the page title (or the step's tooltip); both translated at
  // call time.
  virtual QString title() const = 0;
  virtual QString description() const { return {}; }
  virtual Section section() const { return Section::Tools; }
  // The group page the module's steps go to (groups::k…), or empty for a
  // page of its own.
  virtual QString group() const { return {}; }
  // Name of the sidebar icon in core/resources/icons (without ".svg");
  // defaults to the id, and to a plain square when there is no such file.
  virtual QString iconId() const { return id(); }
  // Tool ids the module drives; the settings page reports them per module.
  virtual QStringList requiredTools() const { return {}; }
  // The page's widget; created once by the main window.
  virtual QWidget *createWidget(AppContext &ctx, QWidget *parent) = 0;
  // The module's steps; created once by the main window. The default is one
  // step: id(), group(), title(), description() and createWidget().
  virtual QList<Step> createSteps(AppContext &ctx, QWidget *parent) {
    Step s;
    s.id = id();
    s.group = group();
    s.title = [this] { return title(); };
    s.description = [this] { return description(); };
    s.widget = createWidget(ctx, parent);
    return {s};
  }
};

} // namespace skg
