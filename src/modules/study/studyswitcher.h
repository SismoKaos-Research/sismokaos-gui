// The study selector in the sidebar's study card: the open study's name,
// and a menu to open a recent study, open a folder, start a new study or
// close.
#pragma once

#include <QToolButton>

#include <functional>

#include "study/study.h"

namespace skg {

namespace api {
class Backend;
}

class StudySwitcher : public QToolButton {
  Q_OBJECT
public:
  explicit StudySwitcher(api::Backend *api, QWidget *parent = nullptr);

  // The dialogs, also used by the pages' "no study open" state. Opening,
  // creating and closing go through the study service (api->study()).
  static void newStudy(QWidget *parent, api::Backend *api);
  // Whether a new study goes on to the "Set up the study" dialog (tests
  // switch it off), and how the page of the given id is shown afterwards
  // (set by the application; unset in tests).
  static bool setupAfterCreate;
  static std::function<void(const QString &)> showPage;
  static void openStudy(QWidget *parent, api::Backend *api);
  // Opens the study in `dir` (a recent one, a dropped folder), saying why
  // when it cannot be. A study that is open elsewhere is refused with who
  // has it; one held from another computer can be opened anyway, after a
  // question (`breakLockAnswer` answers it in tests: 1 yes, 0 no; -1 asks).
  static bool openPath(QWidget *parent, api::Backend *api, const QString &dir,
                       int breakLockAnswer = -1);
  // The "Set up the study" dialog for the open study (File > Study inputs…).
  static void studyInputs(QWidget *parent, api::Backend *api);
  // Asks where each input of the open study that is not on disk has gone
  // (a moved catalog, a data disk mounted elsewhere) and rewrites the paths.
  // One answer fixes everything that moved with it. `ask` returns the new
  // place of the input, or nothing to skip it; the default asks the user.
  using Locator = std::function<QString(const study::MissingInput &)>;
  static int locateMissing(QWidget *parent, api::Backend *api,
                           Locator ask = {});

protected:
  void changeEvent(QEvent *e) override;

private:
  void refresh();
  void fillMenu();

  api::Backend *api_;
  QString checkedDir_; // the study whose inputs were last checked
};

} // namespace skg
