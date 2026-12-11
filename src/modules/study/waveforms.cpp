#include "modules/study/waveforms.h"
#include "modules/study/coveragedialog.h"

#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <exception>

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>

#include "api/backend.h"
#include "core/ui.h"
#include "modules/study/studysetup.h"
#include "study/store.h"

namespace skg {

using study::Study;
using study::WaveIndex;

namespace {

QString dayText(double epoch) {
  return QDateTime::fromSecsSinceEpoch(qint64(epoch), QTimeZone::UTC)
      .toString(QStringLiteral("yyyy-MM-dd"));
}

} // namespace

WaveformsDialog::WaveformsDialog(AppContext ctx, QWidget *parent)
    : QDialog(parent), ctx_(ctx), scan_(&ctx.api->cases().scan()) {
  setWindowTitle(tr("Waveforms of this study"));
  intro_ = new QLabel(
      tr("Folders holding the waveforms you already have. Any layout works: "
         "the station, the channels and the times are read from the miniSEED "
         "headers, plain files or zip archives, not from folder or file "
         "names. Other files are listed as skipped."),
      this);
  intro_->setWordWrap(true);
  intro_->setObjectName(QStringLiteral("fieldLabel"));

  folders_ = new QListWidget(this);
  folders_->setObjectName(QStringLiteral("waveFolders"));
  folders_->setMaximumHeight(96);
  setAcceptDrops(true);
  add_ = new QPushButton(tr("Add folders…"), this);
  ui::setPrimary(add_);
  repoint_ = new QPushButton(tr("Moved…"), this);
  remove_ = new QPushButton(tr("Remove"), this);
  rescan_ = new QPushButton(tr("Scan again"), this);
  stop_ = new QPushButton(tr("Stop"), this);
  auto *folderButtons = new QVBoxLayout;
  folderButtons->addWidget(add_);
  folderButtons->addWidget(repoint_);
  folderButtons->addWidget(remove_);
  folderButtons->addStretch(1);
  auto *folderRow = new QHBoxLayout;
  folderRow->addWidget(folders_, 1);
  folderRow->addLayout(folderButtons);

  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("fieldLabel"));
  auto *scanRow = new QHBoxLayout;
  scanRow->addWidget(status_, 1);
  scanRow->addWidget(stop_);
  scanRow->addWidget(rescan_);

  table_ = new QTableWidget(this);
  table_->setObjectName(QStringLiteral("waveStations"));
  table_->setColumnCount(10);
  table_->setHorizontalHeaderLabels(
      {tr("Station"), tr("Network"), tr("Channels"), tr("Rate"),
       tr("First day"), tr("Last day"), tr("Days with data"), tr("Files"),
       tr("Coordinates"), tr("Notes")});
  table_->verticalHeader()->hide();
  table_->setShowGrid(false);
  table_->setAlternatingRowColors(true);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft |
                                                  Qt::AlignVCenter);
  ui::setEmptyHint(table_, tr("No stations yet.\nAdd the folder that holds "
                              "your miniSEED files, or drop it here."));

  problem_ = new QLabel(this);
  problem_->setObjectName(QStringLiteral("fieldLabel"));
  problem_->setWordWrap(true);
  coords_ = new QPushButton(tr("Type coordinates…"), this);
  xml_ = new QPushButton(tr("Load StationXML…"), this);
  skipped_ = new QPushButton(this);
  near_ = new QPushButton(tr("Find earthquakes near these…"), this);
  near_->setObjectName(QStringLiteral("waveFindNear"));
  auto *below = new QHBoxLayout;
  below->addWidget(coords_);
  below->addWidget(xml_);
  below->addWidget(near_);
  coverage_ = new QPushButton(tr("Station coverage…"), this);
  coverage_->setObjectName(QStringLiteral("waveCoverage"));
  coverage_->setToolTip(ui::helpText(
      tr("A map of what the selected stations cover (all of them when none "
         "is selected): the area within a distance of them and the "
         "earthquakes of the catalog that fall inside it.")));
  below->addWidget(coverage_);
  below->addStretch(1);
  below->addWidget(skipped_);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);

  auto *layout = new QVBoxLayout(this);
  layout->addWidget(intro_);
  layout->addLayout(folderRow);
  layout->addLayout(scanRow);
  layout->addWidget(table_, 1);
  layout->addWidget(problem_);
  layout->addLayout(below);
  layout->addWidget(buttons);
  resize(980, 640);

  folders_->setToolTip(ui::helpText(
      tr("The waveform folders of this study. Each is scanned through all "
         "its sub-folders, except those whose name starts with _ or a dot.")));
  add_->setToolTip(ui::helpText(
      tr("Adds one or several folders of miniSEED files (plain or zipped) "
         "and scans them. Hold Ctrl or Shift to pick more than one. A folder "
         "of station folders (stations/CODE/…) is added once, as a whole; "
         "folders can also be dropped on this window.")));
  near_->setToolTip(ui::helpText(
      tr("Goes on to adding a case, listing only the earthquakes close to "
         "the stations selected in the table (all stations when none is "
         "selected).")));
  repoint_->setToolTip(ui::helpText(
      tr("Tells the study that the selected folder now lives somewhere else, "
         "for example on another drive. Files that did not change are not "
         "read again.")));
  remove_->setToolTip(ui::helpText(
      tr("Takes the selected folder out of the study. Nothing on disk is "
         "deleted.")));
  rescan_->setToolTip(ui::helpText(
      tr("Looks at the folders again. Only new or changed files are read.")));
  stop_->setToolTip(ui::helpText(
      tr("Stops the scan. What it has read so far is kept.")));
  table_->setToolTip(ui::helpText(
      tr("One row per station found in the files. Last day and Days with "
         "data are exact once the coverage has been read. Until then they "
         "are an estimate from the periods in the file names, marked ≈ "
         "(gaps are not known yet), or a dash when the names carry no "
         "period.")));
  coords_->setToolTip(ui::helpText(
      tr("For a station the station list does not know: type its latitude "
         "and longitude once. They are kept in the study and used for "
         "distances and for the Features calibration.")));
  xml_->setToolTip(ui::helpText(
      tr("Reads station coordinates from a StationXML file (as FDSN data "
         "centres provide) for the stations the station list does not "
         "know.")));
  skipped_->setToolTip(ui::helpText(
      tr("Lists the files that were not recognised as miniSEED, with the "
         "reason.")));

  connect(add_, &QPushButton::clicked, this, &WaveformsDialog::addFolder);
  connect(near_, &QPushButton::clicked, this, [this] {
    QStringList codes;
    const bool any = !table_->selectedItems().isEmpty();
    for (int row = 0; row < table_->rowCount(); ++row) {
      const QTableWidgetItem *it = table_->item(row, 0);
      if (it && (!any || it->isSelected()) && !codes.contains(it->text()))
        codes << it->text();
    }
    findNear_ = codes;
    if (!codes.isEmpty())
      accept();
  });
  connect(coverage_, &QPushButton::clicked, this, [this] {
    QStringList codes;
    const bool any = !table_->selectedItems().isEmpty();
    for (int row = 0; row < table_->rowCount(); ++row) {
      const QTableWidgetItem *it = table_->item(row, 0);
      if (it && (!any || it->isSelected()) && !codes.contains(it->text()))
        codes << it->text();
    }
    CoverageDialog dialog(ctx_, this, codes);
    dialog.exec();
  });
  connect(repoint_, &QPushButton::clicked, this, &WaveformsDialog::repoint);
  connect(remove_, &QPushButton::clicked, this, &WaveformsDialog::removeFolder);
  connect(rescan_, &QPushButton::clicked, this, &WaveformsDialog::rescan);
  connect(stop_, &QPushButton::clicked, scan_, &api::WaveScan::cancel);
  connect(coords_, &QPushButton::clicked, this,
          &WaveformsDialog::typeCoordinates);
  connect(xml_, &QPushButton::clicked, this, &WaveformsDialog::loadStationXml);
  connect(skipped_, &QPushButton::clicked, this, &WaveformsDialog::showSkipped);
  connect(folders_, &QListWidget::itemSelectionChanged, this,
          &WaveformsDialog::refresh);
  connect(table_, &QTableWidget::itemSelectionChanged, this, [this] {
    coords_->setEnabled(!table_->selectedItems().isEmpty());
  });
  connect(scan_, &api::WaveScan::updated, this, &WaveformsDialog::refresh);
  connect(ctx_.study, &study::StudyStore::changed, this,
          &WaveformsDialog::refresh);
  refresh();
}

void WaveformsDialog::refused(const api::Error &e) {
  problem_->setProperty("auto", false);
  problem_->setText(e.code == QLatin1String("cases.saveFailed") ||
                            e.code == QLatin1String("cases.changedOnDisk")
                        ? tr("The study could not be saved: %1").arg(e.message)
                        : e.message);
}

void WaveformsDialog::refresh() {
  if (!ctx_.study->isOpen())
    return;
  const Study &s = ctx_.study->study();
  const QString keepFolder =
      folders_->currentItem()
          ? folders_->currentItem()->data(Qt::UserRole).toString()
          : QString();
  {
    const QSignalBlocker block(folders_);
    folders_->clear();
    const QStringList away =
        study::unavailableWaveRoots(s, *WaveIndex::shared(s.dir));
    for (const study::WaveRoot &r : s.waveRoots) {
      const QString path = s.resolved(r.path);
      auto *item = new QListWidgetItem(
          !QDir(path).exists()
              ? tr("%1  (not found)").arg(path)
              : away.contains(QDir(path).path())
                    ? tr("%1  (holds nothing now: a drive that is not "
                         "connected? What was known of it is kept)")
                          .arg(path)
                    : path,
          folders_);
      item->setData(Qt::UserRole, r.id);
      if (r.id == keepFolder)
        folders_->setCurrentItem(item);
    }
  }
  const bool selected = folders_->currentItem() != nullptr;
  // Also while a scan runs: it is stopped first and started again after.
  repoint_->setEnabled(selected);
  remove_->setEnabled(selected);
  rescan_->setEnabled(!scan_->running() && !s.waveRoots.isEmpty());
  stop_->setVisible(scan_->running());

  const auto index = WaveIndex::shared(s.dir);
  const QString path = s.stationListPath();
  if (path != listedFrom_) {
    listedFrom_ = path;
    try {
      listed_ = analysis::loadStations(path);
    } catch (const std::exception &) {
      listed_.clear();
    }
  }
  const auto inList = [this](const QString &code) {
    for (const analysis::Station &st : listed_)
      if (st.code.compare(code, Qt::CaseInsensitive) == 0)
        return true;
    return false;
  };
  const QString keepStation =
      table_->currentRow() >= 0 && table_->item(table_->currentRow(), 0)
          ? table_->item(table_->currentRow(), 0)->text()
          : QString();
  const QList<study::WaveStation> stations = index->stations();
  int unknown = 0;
  {
    const QSignalBlocker block(table_);
    table_->setRowCount(int(stations.size()));
    for (int i = 0; i < int(stations.size()); ++i) {
      const study::WaveStation &w = stations[i];
      QStringList rates;
      for (double r : w.rates)
        rates << tr("%1 Hz").arg(r);
      QString coords = tr("unknown");
      bool known = true;
      if (inList(w.code)) {
        coords = tr("station list");
      } else {
        known = false;
        for (const study::ExtraStation &e : s.extraStations)
          if (e.code.compare(w.code, Qt::CaseInsensitive) == 0) {
            coords = e.source == QLatin1String("stationxml") ? tr("StationXML")
                                                              : tr("typed");
            known = true;
          }
      }
      QStringList notes;
      if (!known) {
        ++unknown;
        notes << tr("⚠ no coordinates");
      }
      if (w.mixedRates)
        notes << tr("⚠ mixed sample rates");
      if (!w.otherFolders.isEmpty())
        notes << tr("⚠ in a folder named %1")
                     .arg(w.otherFolders.join(QStringLiteral(", ")));
      if (w.sharedFiles)
        notes << tr("shares files with other stations");
      const QStringList cells = {
          w.code,
          w.network,
          w.channels.join(QStringLiteral(" ")),
          rates.join(QStringLiteral(", ")),
          dayText(w.first),
          // Exact once every file has been read; "≈" while some of it is an
          // estimate from the file names; a lower bound when even that is
          // missing.
          w.coverageKnown
              ? dayText(w.last - 1e-3)
              : w.extentEstimated ? tr("≈ %1").arg(dayText(w.last - 1e-3))
                                  : tr("≥ %1").arg(dayText(w.last)),
          w.coverageKnown
              ? QString::number(w.days)
              : w.extentEstimated ? tr("≈ %1").arg(w.days)
                                  : QStringLiteral("–"),
          QString::number(w.files),
          coords,
          notes.join(QStringLiteral(" · "))};
      for (int col = 0; col < int(cells.size()); ++col)
        table_->setItem(i, col, new QTableWidgetItem(cells[col]));
      // The notes can be longer than the column is wide.
      table_->item(i, 9)->setToolTip(notes.join(QLatin1Char('\n')));
      if (w.code == keepStation)
        table_->selectRow(i);
    }
    table_->resizeColumnsToContents();
  }
  coords_->setEnabled(!table_->selectedItems().isEmpty());
  const int nSkipped = int(index->skipped().size());
  skipped_->setText(tr("Skipped files (%1)…").arg(nSkipped));
  skipped_->setEnabled(nSkipped > 0);
  const int pending = index->pendingCoverage();
  const int estimated = index->estimatedFiles();
  QString status = scan_->detail();
  if (status.isEmpty() && !index->isEmpty())
    status = pending > 0
                 ? tr("%1 stations in %2 files; coverage not read yet for %3 "
                      "of them.")
                       .arg(stations.size())
                       .arg(index->fileCount())
                       .arg(pending)
                 : tr("%1 stations in %2 files; coverage read for all.")
                       .arg(stations.size())
                       .arg(index->fileCount());
  else if (scan_->running() && estimated > 0)
    status += QStringLiteral(" · ") +
              tr("%n file(s) shown by an estimate from their names until "
                 "then (≈)",
                 nullptr, estimated);
  status_->setText(status);
  if (unknown > 0) {
    problem_->setProperty("auto", true);
    problem_->setText(
        tr("⚠ %n station(s) are not in the station list. Select the row and "
           "type the coordinates, or load a StationXML file; without them "
           "the station cannot be offered for a case.",
           nullptr, unknown));
  } else if (problem_->property("auto").toBool()) {
    problem_->clear();
  }
}

void WaveformsDialog::addFolder() {
  addFolders(
      pickFolders(this, tr("Folders of waveforms"), ctx_.study->study().dir));
}

void WaveformsDialog::addFolders(const QStringList &paths) {
  if (paths.isEmpty())
    return;
  // The service stops a running scan for the change and starts it again.
  Study::RootsAdded r;
  api::Error e;
  if (!ctx_.api->cases().addWaveRoots(paths, &r, &e)) {
    refused(e);
    return;
  }
  QStringList notes;
  if (!r.covered.isEmpty())
    notes << tr("Already covered by a listed folder: %1")
                 .arg(r.covered.join(QStringLiteral(", ")));
  if (!r.replaced.isEmpty())
    notes << tr("Now covered by a folder that holds it, so taken off the "
                "list (its files are read again once): %1")
                 .arg(r.replaced.join(QStringLiteral(", ")));
  if (!notes.isEmpty()) {
    problem_->setProperty("auto", false);
    problem_->setText(notes.join(QStringLiteral("\n")));
  }
}

void WaveformsDialog::rescan() {
  // A folder that is there but lists nothing keeps what the index knows of
  // it (a drive that is not connected looks the same as files that were
  // deleted). Forgetting it is the user's word.
  const QStringList away = scan_->unavailable();
  bool forget = false;
  if (!away.isEmpty()) {
    const QString question =
        tr("These folders hold nothing now:\n\n%1\n\nIf a drive is just not "
           "connected, keep what the study knows of them: connect it and "
           "scan again. Forget their files only if they are really gone.\n\n"
           "Forget what the study knows of these folders?")
            .arg(away.join(QLatin1Char('\n')));
    forget = confirmForget
                 ? confirmForget(question)
                 : QMessageBox::question(this, tr("Scan again"), question,
                                         QMessageBox::Yes | QMessageBox::No,
                                         QMessageBox::No) == QMessageBox::Yes;
  }
  scan_->start(forget);
}

void WaveformsDialog::dragEnterEvent(QDragEnterEvent *e) {
  if (!foldersOf(e->mimeData()).isEmpty())
    e->acceptProposedAction();
}

void WaveformsDialog::dropEvent(QDropEvent *e) {
  const QStringList dropped = foldersOf(e->mimeData());
  if (dropped.isEmpty())
    return;
  addFolders(dropped);
  e->acceptProposedAction();
}

void WaveformsDialog::repoint() {
  if (!folders_->currentItem())
    return;
  const QString id = folders_->currentItem()->data(Qt::UserRole).toString();
  const QString path = QFileDialog::getExistingDirectory(
      this, tr("Where the folder is now"),
      ctx_.study->study().waveRootPath(id));
  if (path.isEmpty())
    return;
  api::Error e;
  if (!ctx_.api->cases().moveWaveRoot(id, path, &e))
    refused(e);
}

void WaveformsDialog::removeFolder() {
  if (!folders_->currentItem())
    return;
  const QString id = folders_->currentItem()->data(Qt::UserRole).toString();
  api::Error e;
  if (!ctx_.api->cases().removeWaveRoot(id, &e)) {
    refused(e);
    return;
  }
  refresh();
}

void WaveformsDialog::typeCoordinates() {
  const int row = table_->currentRow();
  if (row < 0 || !table_->item(row, 0))
    return;
  const QString code = table_->item(row, 0)->text();
  const QString network = table_->item(row, 1)->text();
  QDialog d(this);
  d.setWindowTitle(tr("Coordinates of %1").arg(code));
  auto *lat = new QDoubleSpinBox(&d);
  lat->setRange(-90, 90);
  lat->setDecimals(4);
  auto *lon = new QDoubleSpinBox(&d);
  lon->setRange(-180, 180);
  lon->setDecimals(4);
  for (const study::ExtraStation &e : ctx_.study->study().extraStations)
    if (e.code == code) {
      lat->setValue(e.lat);
      lon->setValue(e.lon);
    }
  auto *form = new QFormLayout;
  form->addRow(tr("Latitude (°N)"), lat);
  form->addRow(tr("Longitude (°E)"), lon);
  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
  connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  auto *l = new QVBoxLayout(&d);
  l->addLayout(form);
  l->addWidget(buttons);
  ui::setHelp(lat, tr("Latitude of the station in decimal degrees, north "
                      "positive."));
  ui::setHelp(lon, tr("Longitude of the station in decimal degrees, east "
                      "positive."));
  if (d.exec() != QDialog::Accepted)
    return;
  api::Error e;
  if (!ctx_.api->cases().setStationCoordinates(code, network, lat->value(),
                                               lon->value(), &e))
    refused(e);
}

void WaveformsDialog::loadStationXml() {
  const QString path = QFileDialog::getOpenFileName(
      this, tr("StationXML file"), ctx_.study->study().dir,
      tr("StationXML (*.xml);;All files (*)"));
  if (path.isEmpty())
    return;
  // Only stations the folders hold; a whole network's list is not copied
  // into the study.
  int taken = 0, read = 0;
  api::Error e;
  if (!ctx_.api->cases().addStationXml(path, true, &taken, &read, &e)) {
    refused(e);
    return;
  }
  problem_->setProperty("auto", false);
  problem_->setText(
      tr("%1 of the %2 stations in the file are in the waveform folders "
         "and now have coordinates.")
          .arg(taken)
          .arg(read));
}

void WaveformsDialog::showSkipped() {
  const Study &s = ctx_.study->study();
  QStringList lines;
  for (const study::SkippedFile &f : WaveIndex::shared(s.dir)->skipped())
    lines << QStringLiteral("%1\t%2")
                 .arg(QDir(s.waveRootPath(f.rootId)).filePath(f.rel), f.why);
  QDialog d(this);
  d.setWindowTitle(tr("Files that were skipped"));
  auto *text = new QPlainTextEdit(lines.join(QLatin1Char('\n')), &d);
  text->setReadOnly(true);
  text->setLineWrapMode(QPlainTextEdit::NoWrap);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &d);
  connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::accept);
  auto *l = new QVBoxLayout(&d);
  l->addWidget(text);
  l->addWidget(buttons);
  d.resize(760, 420);
  d.exec();
}

} // namespace skg
