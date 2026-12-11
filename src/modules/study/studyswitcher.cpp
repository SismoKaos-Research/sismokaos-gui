#include "modules/study/studyswitcher.h"

#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>

#include <QFontMetrics>

#include "api/backend.h"
#include "api/casesservice.h"
#include "api/studyservice.h"
#include "core/ui.h"
#include "modules/study/studysetup.h"
#include "study/store.h"

namespace skg {

bool StudySwitcher::setupAfterCreate = true;
std::function<void(const QString &)> StudySwitcher::showPage;

StudySwitcher::StudySwitcher(api::Backend *api, QWidget *parent)
    : QToolButton(parent), api_(api) {
  setObjectName(QStringLiteral("studySwitch"));
  setPopupMode(QToolButton::InstantPopup);
  setCursor(Qt::PointingHandCursor);
  auto *menu = new QMenu(this);
  setMenu(menu);
  connect(menu, &QMenu::aboutToShow, this, &StudySwitcher::fillMenu);
  connect(api_->store(), &study::StudyStore::changed, this,
          &StudySwitcher::refresh);
  refresh();
}

void StudySwitcher::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    refresh();
  QToolButton::changeEvent(e);
}

void StudySwitcher::refresh() {
  const study::StudyStore *store_ = api_->store();
  // Under the "Study" caption of the sidebar's study card.
  setText(store_->isOpen() ? store_->study().name + QStringLiteral("  ▾")
                           : tr("No study open  ▾"));
  setToolTip(store_->isOpen() ? store_->study().dir : QString());
  // A study that has just been opened: are its inputs where it says?
  const QString dir = store_->isOpen() ? store_->study().dir : QString();
  if (dir != checkedDir_) {
    checkedDir_ = dir;
    if (!dir.isEmpty() && !store_->study().missingInputs().isEmpty())
      QTimer::singleShot(0, this, [this, dir] {
        if (api_->store()->isOpen() && api_->store()->study().dir == dir)
          locateMissing(this, api_);
      });
  }
}

namespace {

QString kindName(study::MissingInput::Kind k) {
  using K = study::MissingInput::Kind;
  switch (k) {
  case K::Catalog:
    return StudySwitcher::tr("The earthquake catalog");
  case K::StationList:
    return StudySwitcher::tr("The station list");
  case K::WaveformRoot:
    return StudySwitcher::tr("A waveform folder");
  case K::StationData:
    return StudySwitcher::tr("A station's waveform folder");
  case K::FaultFile:
    return StudySwitcher::tr("A fault file");
  }
  return {};
}

bool isFolder(study::MissingInput::Kind k) {
  return k == study::MissingInput::Kind::WaveformRoot ||
         k == study::MissingInput::Kind::StationData;
}

} // namespace

int StudySwitcher::locateMissing(QWidget *parent, api::Backend *api,
                                 Locator ask) {
  const study::StudyStore *store = api->store();
  if (!ask)
    ask = [parent, store](const study::MissingInput &m) -> QString {
      QMessageBox box(parent);
      box.setIcon(QMessageBox::Warning);
      box.setWindowTitle(tr("Study inputs"));
      box.setText(tr("%1 of this study is not where it was:\n%2")
                      .arg(kindName(m.kind), m.path));
      box.setInformativeText(
          tr("If it moved (another disk, another folder), show where it is "
             "now. Everything else that moved with it is found from that."));
      QPushButton *locate =
          box.addButton(tr("Locate…"), QMessageBox::AcceptRole);
      box.addButton(tr("Skip"), QMessageBox::RejectRole);
      box.exec();
      if (box.clickedButton() != locate)
        return {};
      const QString start = store->study().dir;
      return isFolder(m.kind)
                 ? QFileDialog::getExistingDirectory(
                       parent, tr("Where is %1 now?").arg(m.path), start)
                 : QFileDialog::getOpenFileName(
                       parent, tr("Where is %1 now?").arg(m.path), start);
    };
  int fixed = 0;
  QStringList skipped;
  for (;;) {
    if (!store->isOpen())
      break;
    study::MissingInput next{};
    bool any = false;
    for (const study::MissingInput &m : store->study().missingInputs())
      if (!skipped.contains(m.path)) {
        next = m;
        any = true;
        break;
      }
    if (!any)
      break;
    skipped << next.path; // asked once, whatever the answer
    const QString now = ask(next);
    if (now.isEmpty())
      continue;
    api::Error error;
    const int changed = api->cases().relocate(next.path, now, &error);
    if (changed < 0) {
      QMessageBox::warning(parent, tr("Study inputs"), error.message);
      break;
    }
    fixed += changed;
  }
  return fixed;
}

void StudySwitcher::fillMenu() {
  const study::StudyStore *store_ = api_->store();
  QMenu *m = menu();
  m->clear();
  m->setToolTipsVisible(true);
  const QFontMetrics fm(m->font());
  for (const QJsonValue &v : api_->study().recent()) {
    const QString dir = v.toObject().value(QStringLiteral("dir")).toString();
    // The study's own name, then where it is, shortened in the middle.
    QAction *a = m->addAction(
        QStringLiteral("%1   —   %2")
            .arg(v.toObject().value(QStringLiteral("name")).toString(),
                 fm.elidedText(
                     QDir::toNativeSeparators(QFileInfo(dir).absolutePath()),
                     Qt::ElideMiddle, 280))
            .replace(QLatin1Char('&'), QStringLiteral("&&")));
    a->setToolTip(QDir::toNativeSeparators(dir));
    a->setCheckable(true);
    a->setChecked(store_->isOpen() && store_->study().dir == dir);
    connect(a, &QAction::triggered, this,
            [this, dir] { openPath(this, api_, dir); });
  }
  if (!m->isEmpty())
    m->addSeparator();
  m->addAction(tr("New study…"), this, [this] { newStudy(this, api_); });
  m->addAction(tr("Open study…"), this, [this] { openStudy(this, api_); });
  QAction *close =
      m->addAction(tr("Close study"), this, [this] { api_->study().close(); });
  close->setEnabled(store_->isOpen());
}

bool StudySwitcher::openPath(QWidget *parent, api::Backend *api,
                             const QString &dir, int breakLockAnswer) {
  api::Error error;
  if (api->study().open(dir, false, &error))
    return true;
  // Held from another computer: that cannot be checked from here, so the
  // user may know better (it crashed, it was switched off).
  const QJsonObject holder =
      error.details.value(QStringLiteral("holder")).toObject();
  if (error.code == QLatin1String("study.locked") &&
      holder.value(QStringLiteral("otherHost")).toBool()) {
    bool anyway = breakLockAnswer == 1;
    if (breakLockAnswer < 0) {
      QMessageBox box(parent);
      box.setIcon(QMessageBox::Warning);
      box.setWindowTitle(tr("Open study"));
      box.setText(error.message);
      box.setInformativeText(
          tr("Opening it here while it is in use there lets the two write "
             "over each other's results."));
      QPushButton *open =
          box.addButton(tr("Open anyway"), QMessageBox::DestructiveRole);
      QPushButton *cancel = box.addButton(QMessageBox::Cancel);
      box.setDefaultButton(cancel);
      box.exec();
      anyway = box.clickedButton() == open;
    }
    if (!anyway)
      return false;
    error = {};
    if (api->study().open(dir, true, &error))
      return true;
  }
  if (breakLockAnswer < 0)
    QMessageBox::warning(parent, tr("Open study"), error.message);
  return false;
}

void StudySwitcher::studyInputs(QWidget *parent, api::Backend *api) {
  if (!api->store()->isOpen())
    return;
  StudySetupDialog setup(api, parent);
  setup.exec();
}

void StudySwitcher::newStudy(QWidget *parent, api::Backend *api) {
  const QString dir = ui::pickFolder(
      parent, api->qsettings(), QStringLiteral("study/new"),
      tr("Folder for the new study (its results are written here)"));
  if (dir.isEmpty())
    return;
  // A folder that already is a study: that is the one they mean.
  if (QFileInfo::exists(QDir(dir).filePath(study::Study::kFileName))) {
    if (QMessageBox::question(
            parent, tr("New study"),
            tr("%1 already holds a study. Open it instead?").arg(dir)) ==
        QMessageBox::Yes)
      openPath(parent, api, dir);
    return;
  }
  // Results are written next to whatever is there; say so before it happens.
  if (!QDir(dir).isEmpty() &&
      QMessageBox::question(
          parent, tr("New study"),
          tr("%1 is not empty. A study writes one folder per earthquake "
             "there, beside what the folder holds now. Use it anyway?")
              .arg(dir)) != QMessageBox::Yes)
    return;
  bool ok = false;
  const QString name =
      QInputDialog::getText(parent, tr("New study"), tr("Name"),
                            QLineEdit::Normal, QFileInfo(dir).fileName(), &ok);
  if (!ok)
    return;
  api::Error error;
  if (!api->study().create(dir, name.trimmed(), &error)) {
    QMessageBox::warning(parent, tr("New study"), error.message);
    return;
  }
  // The catalog and the waveform folders in one go; both can be skipped.
  if (setupAfterCreate) {
    StudySetupDialog setup(api, parent);
    setup.exec();
  }
  if (showPage)
    showPage(QStringLiteral("cases"));
}

void StudySwitcher::openStudy(QWidget *parent, api::Backend *api) {
  const QString dir =
      ui::pickFolder(parent, api->qsettings(), QStringLiteral("study/open"),
                     tr("Open a study folder (the one holding study.toml)"));
  if (dir.isEmpty())
    return;
  openPath(parent, api, dir);
}

} // namespace skg
