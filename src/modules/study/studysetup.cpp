#include "modules/study/studysetup.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDateEdit>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>
#include <QRadioButton>
#include <QTimeZone>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <exception>
#include <memory>

#include "api/backend.h"
#include "api/casesservice.h"
#include "core/ui.h"
#include "jobs/job.h"
#include "study/store.h"

namespace skg {

using study::Study;

std::function<QStringList(QWidget *, const QString &, const QString &)>
    pickFoldersHook;

QStringList pickFolders(QWidget *parent, const QString &title,
                        const QString &startDir) {
  if (pickFoldersHook)
    return pickFoldersHook(parent, title, startDir);
  QFileDialog dialog(parent, title, startDir);
  dialog.setFileMode(QFileDialog::Directory);
  dialog.setOption(QFileDialog::ShowDirsOnly, true);
  dialog.setOption(QFileDialog::DontUseNativeDialog, true);
  // Qt's own dialog picks one folder unless its two views are told
  // otherwise.
  for (QAbstractItemView *view : dialog.findChildren<QAbstractItemView *>())
    if (qobject_cast<QListView *>(view) || qobject_cast<QTreeView *>(view))
      view->setSelectionMode(QAbstractItemView::ExtendedSelection);
  if (dialog.exec() != QDialog::Accepted)
    return {};
  QStringList out;
  for (const QString &p : dialog.selectedFiles())
    if (QFileInfo(p).isDir())
      out << QDir::cleanPath(p);
  // With several folders selected the dialog also reports the folder they
  // are in; that one was not what the user picked.
  if (out.size() > 1) {
    const QString shown = QDir::cleanPath(dialog.directory().absolutePath());
    out.removeAll(shown);
  }
  return out;
}

QStringList foldersOf(const QMimeData *mime) {
  QStringList out;
  if (!mime || !mime->hasUrls())
    return out;
  for (const QUrl &u : mime->urls()) {
    if (!u.isLocalFile())
      continue;
    const QFileInfo fi(u.toLocalFile());
    const QString dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    if (QFileInfo(dir).isDir() && !out.contains(QDir::cleanPath(dir)))
      out << QDir::cleanPath(dir);
  }
  return out;
}

// ---- FolderList ----

FolderList::FolderList(const QString &startDir, QWidget *parent)
    : QWidget(parent), startDir_(startDir) {
  setAcceptDrops(true);
  list_ = new QListWidget(this);
  list_->setObjectName(QStringLiteral("setupFolders"));
  list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  list_->setMinimumHeight(96);
  ui::setEmptyHint(list_, tr("No waveform folders.\nAdd them, or drop "
                             "folders here from the file manager."));
  add_ = new QPushButton(tr("Add folders…"), this);
  add_->setObjectName(QStringLiteral("setupAddFolders"));
  add_->setAutoDefault(false);
  remove_ = new QPushButton(tr("Remove"), this);
  remove_->setAutoDefault(false);
  note_ = new QLabel(this);
  note_->setObjectName(QStringLiteral("fieldLabel"));
  note_->setWordWrap(true);
  note_->hide();
  auto *buttons = new QVBoxLayout;
  buttons->addWidget(add_);
  buttons->addWidget(remove_);
  buttons->addStretch(1);
  auto *row = new QHBoxLayout;
  row->addWidget(list_, 1);
  row->addLayout(buttons);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addLayout(row);
  layout->addWidget(note_);

  list_->setToolTip(ui::helpText(
      tr("The folders holding the waveforms you already have. A folder is "
         "read through all its sub-folders, so a folder of station folders "
         "(stations/CODE/…) is added once, as a whole. Folders can also be "
         "dropped here from the file manager.")));
  add_->setToolTip(ui::helpText(
      tr("Picks one or several folders. Hold Ctrl or Shift to pick more "
         "than one. Pick the folder that holds the station folders, not "
         "each station folder.")));
  remove_->setToolTip(ui::helpText(
      tr("Takes the selected folders off the list. Nothing on disk is "
         "deleted.")));

  connect(add_, &QPushButton::clicked, this, [this] {
    const QStringList picked =
        pickFolders(this, tr("Folders of waveforms"),
                    settings_ ? ui::dialogFolder(settings_, key_, startDir_)
                              : startDir_);
    if (!picked.isEmpty() && settings_)
      ui::rememberDialogFolder(settings_, key_,
                               QFileInfo(picked.first()).absolutePath());
    addFolders(picked);
  });
  connect(remove_, &QPushButton::clicked, this, [this] {
    qDeleteAll(list_->selectedItems());
    note_->hide();
    emit changed();
  });
}

QStringList FolderList::folders() const {
  QStringList out;
  for (int i = 0; i < list_->count(); ++i)
    out << list_->item(i)->text();
  return out;
}

QString FolderList::note() const { return note_->text(); }

void FolderList::addFolders(const QStringList &paths) {
  if (paths.isEmpty())
    return;
  // The study's own rule decides what a second folder may add.
  Study::RootsAdded r;
  const QStringList now =
      api::CasesService::previewWaveRoots(startDir_, folders(), paths, &r);
  list_->clear();
  for (const QString &p : now)
    list_->addItem(QDir::toNativeSeparators(p));
  QStringList notes;
  if (!r.covered.isEmpty())
    notes << tr("Already covered by a listed folder: %1")
                 .arg(r.covered.join(QStringLiteral(", ")));
  if (!r.replaced.isEmpty())
    notes << tr("Now covered by a folder that holds it, so taken off the "
                "list: %1")
                 .arg(r.replaced.join(QStringLiteral(", ")));
  note_->setText(notes.join(QStringLiteral("\n")));
  note_->setVisible(!notes.isEmpty());
  emit changed();
}

void FolderList::dragEnterEvent(QDragEnterEvent *e) {
  if (!foldersOf(e->mimeData()).isEmpty())
    e->acceptProposedAction();
}

void FolderList::dropEvent(QDropEvent *e) {
  const QStringList dropped = foldersOf(e->mimeData());
  if (dropped.isEmpty())
    return;
  addFolders(dropped);
  e->acceptProposedAction();
}

// ---- StudySetupDialog ----

StudySetupDialog::StudySetupDialog(api::Backend *api, QWidget *parent)
    : QDialog(parent), api_(api) {
  const Study &s = api_->store()->study();
  setWindowTitle(tr("Set up the study"));
  setAcceptDrops(true);

  auto *intro = new QLabel(
      tr("Both parts can be left as they are and changed later on the Cases "
         "page."),
      this);
  intro->setObjectName(QStringLiteral("fieldLabel"));
  intro->setWordWrap(true);

  auto *catBox = new QGroupBox(tr("Earthquake catalog"), this);
  builtIn_ = new QRadioButton(tr("Start with the built-in list"), catBox);
  builtIn_->setObjectName(QStringLiteral("setupBuiltIn"));
  own_ = new QRadioButton(tr("Use my own file"), catBox);
  own_->setObjectName(QStringLiteral("setupOwn"));
  const study::BuiltInCatalog b = study::builtInCatalog();
  builtInNote_ = new QLabel(
      tr("%1 earthquakes of magnitude %2 and above since %3, updated %4. "
         "Enough to pick the earthquakes of the study. The Indicators and "
         "the Features calibration count small earthquakes and need a full "
         "catalog, which can be chosen or downloaded later.")
          .arg(b.count)
          .arg(b.minMagnitude, 0, 'f', 1)
          .arg(b.first.year())
          .arg(b.updated.toString(Qt::ISODate)),
      catBox);
  builtInNote_->setObjectName(QStringLiteral("fieldLabel"));
  builtInNote_->setWordWrap(true);
  catalog_ = new QLineEdit(catBox);
  catalog_->setObjectName(QStringLiteral("setupCatalog"));
  catalog_->setReadOnly(true);
  catalog_->setPlaceholderText(tr("AFAD catalog export, CSV or .gz"));
  browse_ = new QPushButton(QStringLiteral("…"), catBox);
  browse_->setAutoDefault(false);
  ui::setCompact(browse_);
  time_ = new QComboBox(catBox);
  time_->setObjectName(QStringLiteral("setupCatalogTime"));
  time_->addItem(tr("times in UTC"), 0.0);
  time_->addItem(tr("times in Turkey time (+3)"), 3.0);
  auto *ownRow = new QHBoxLayout;
  ownRow->addWidget(catalog_, 1);
  ownRow->addWidget(browse_);
  ownRow->addWidget(time_);
  auto *catLayout = new QVBoxLayout(catBox);
  catLayout->addWidget(builtIn_);
  catLayout->addWidget(builtInNote_);
  catLayout->addWidget(own_);
  catLayout->addLayout(ownRow);

  auto *waveBox = new QGroupBox(tr("Waveform folders"), this);
  later_ = new QLabel(
      tr("Folders of miniSEED you already have, plain files or zip "
         "archives, in any layout. Waveforms downloaded with the Data page "
         "are added by themselves."),
      waveBox);
  later_->setObjectName(QStringLiteral("fieldLabel"));
  later_->setWordWrap(true);
  folders_ = new FolderList(s.dir, waveBox);
  folders_->rememberIn(api_->qsettings(),
                       QStringLiteral("cases/waveformFolders"));
  auto *waveLayout = new QVBoxLayout(waveBox);
  waveLayout->addWidget(later_);
  waveLayout->addWidget(folders_);

  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Done"));
  buttons->button(QDialogButtonBox::Cancel)->setText(tr("Not now"));
  ui::setPrimary(buttons->button(QDialogButtonBox::Ok));
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  auto *layout = new QVBoxLayout(this);
  layout->addWidget(intro);
  layout->addWidget(catBox);
  layout->addWidget(waveBox, 1);
  layout->addWidget(buttons);
  resize(720, 560);
  ui::polishPage(this);

  ui::setHelp(builtIn_,
              tr("The list of large earthquakes that comes with the "
                 "application, so cases can be added at once."));
  ui::setHelp(own_, tr("A catalog file of your own, for example an AFAD "
                       "export: used for picking the cases and by the "
                       "analyses."));
  ui::setHelp({catalog_, browse_},
              tr("The catalog file: an AFAD export as CSV, plain or .gz."));
  ui::setHelp(time_, tr("Whether the times in the catalog file are UTC or "
                        "Turkey time (UTC+3). A wrong choice shifts every "
                        "event by three hours."));

  // What the study already has.
  if (s.catalog.isEmpty()) {
    builtIn_->setChecked(true);
  } else {
    own_->setChecked(true);
    catalog_->setText(QDir::toNativeSeparators(s.catalogPath()));
  }
  time_->setCurrentIndex(std::max(0, time_->findData(s.catalogUtcOffsetHours)));
  folders_->addFolders(s.waveformRoots());

  connect(builtIn_, &QRadioButton::toggled, this,
          &StudySetupDialog::updateState);
  connect(browse_, &QPushButton::clicked, this,
          &StudySetupDialog::chooseCatalog);
  updateState();
}

void StudySetupDialog::chooseCatalog() {
  const QString path = ui::pickFile(
      this, api_->qsettings(), QStringLiteral("cases/catalog"),
      tr("Earthquake catalog"), tr("AFAD catalog (*.csv *.gz);;All files (*)"),
      api_->store()->study().dir);
  if (path.isEmpty())
    return;
  catalog_->setText(QDir::toNativeSeparators(path));
  own_->setChecked(true);
  updateState();
}

void StudySetupDialog::updateState() {
  const bool own = own_->isChecked();
  catalog_->setEnabled(own);
  time_->setEnabled(own);
  builtInNote_->setEnabled(!own);
}

void StudySetupDialog::accept() {
  const bool own = own_->isChecked() && !catalog_->text().trimmed().isEmpty();
  const QString catalog =
      own ? QDir::fromNativeSeparators(catalog_->text().trimmed()) : QString();
  api::Error e;
  if (!api_->cases().applySetup(catalog, time_->currentData().toDouble(),
                                folders_->folders(), &e)) {
    later_->setText(tr("⚠ The study could not be saved: %1").arg(e.message));
    return;
  }
  QDialog::accept();
}


} // namespace skg
