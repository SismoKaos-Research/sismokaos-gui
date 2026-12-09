#include "modules/indicators/resultspane.h"

#include "core/flowlayout.h"
#include "core/ui.h"

#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QButtonGroup>
#include <QComboBox>
#include <QFile>
#include <QSignalBlocker>
#include <QPainter>
#include <QPushButton>
#include <QSplitter>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

#include "modules/analysis/figureview.h"

namespace skg {

IndicatorTableModel::IndicatorTableModel(QObject *parent)
    : QAbstractTableModel(parent) {}

void IndicatorTableModel::setTable(cbi::IndicatorTable table) {
  beginResetModel();
  table_ = std::move(table);
  endResetModel();
}

int IndicatorTableModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : table_.rows();
}

int IndicatorTableModel::columnCount(const QModelIndex &parent) const {
  if (parent.isValid() || table_.empty())
    return 0;
  return 3 + int(table_.columns.size()) + (table_.risk.isEmpty() ? 0 : 1);
}

QVariant IndicatorTableModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::ToolTipRole))
    return {};
  const int r = index.row(), c = index.column();
  const size_t ur = static_cast<size_t>(r);
  if (c == 0)
    return table_.xLabel.value(r);
  if (c == 1)
    return table_.start[ur].toString(QStringLiteral("yyyy-MM-dd HH:mm"));
  if (c == 2)
    return table_.end[ur].toString(QStringLiteral("yyyy-MM-dd HH:mm"));
  const int k = c - 3;
  if (k < table_.columns.size()) {
    const double v = table_.values[static_cast<size_t>(k)][ur];
    if (std::isnan(v))
      return QStringLiteral("—");
    if (table_.columns[k] == QLatin1String("Event_Count"))
      return qint64(std::llround(v));
    return QString::number(v, 'g', 6);
  }
  return table_.risk.value(r);
}

QVariant IndicatorTableModel::headerData(int section, Qt::Orientation o,
                                         int role) const {
  if (role != Qt::DisplayRole)
    return {};
  if (o == Qt::Vertical)
    return section;
  switch (section) {
  case 0:
    return tr("Window");
  case 1:
    return tr("Start");
  case 2:
    return tr("End");
  default:
    break;
  }
  const int k = section - 3;
  if (k < table_.columns.size())
    return table_.columns[k];
  return QStringLiteral("Risk_Durumu");
}

QStringList IndicatorsResultsPane::indicatorKeys() {
  return {QStringLiteral("b_value"), QStringLiteral("a_value"),
          QStringLiteral("Delta_M"), QStringLiteral("dE_sqrt"),
          QStringLiteral("eta"),     QStringLiteral("mu"),
          QStringLiteral("Mmean"),   QString()};
}

IndicatorsResultsPane::IndicatorsResultsPane(
    std::shared_ptr<IndicatorsState> state, QWidget *parent)
    : QWidget(parent), state_(std::move(state)) {
  setObjectName(QStringLiteral("indicatorsResults"));
  model_ = new IndicatorTableModel(this);
  table_ = new QTableView(this);
  table_->setObjectName(QStringLiteral("indicatorWindows"));
  table_->setModel(model_);
  table_->horizontalHeader()->setDefaultSectionSize(110);
  table_->setAlternatingRowColors(true);
  table_->setVisible(false);
  chips_ = new QButtonGroup(this);
  chips_->setExclusive(true);
  // Wraps when the page is narrow.
  auto *chipRow = new FlowLayout(nullptr, 8, 8);
  for (int i = 0; i < indicatorKeys().size(); ++i) {
    auto *b = new QPushButton(this);
    b->setObjectName(QStringLiteral("layerChip"));
    b->setCheckable(true);
    chips_->addButton(b, i);
    chipButtons_ << b;
    chipRow->addWidget(b);
  }
  chipButtons_.first()->setChecked(true);
  variant_ = new QComboBox(this);
  variant_->setObjectName(QStringLiteral("figureVariant"));
  view_ = new FigureView(this);
  view_->setMinimumHeight(260);
  info_ = new QLabel(this);
  info_->setObjectName(QStringLiteral("cardText"));
  info_->setWordWrap(true);
  tableToggle_ = new QPushButton(this);
  tableToggle_->setCheckable(true);
  export_ = new QPushButton(this);
  open_ = new QPushButton(this);
  choose_ = new QPushButton(this);

  auto *variantRow = new QHBoxLayout;
  variantRow->addWidget(variant_);
  variantRow->addWidget(info_, 1);
  auto *buttons = new FlowLayout(nullptr, 8, 8);
  buttons->addWidget(tableToggle_);
  buttons->addWidget(export_);
  buttons->addWidget(open_);
  buttons->addWidget(choose_);
  auto *split = new QSplitter(Qt::Vertical, this);
  split->addWidget(view_);
  split->addWidget(table_);
  split->setStretchFactor(0, 3);
  split->setStretchFactor(1, 2);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(12);
  layout->addLayout(chipRow);
  layout->addLayout(variantRow);
  layout->addWidget(split, 1);
  layout->addLayout(buttons);

  connect(chips_, &QButtonGroup::idClicked, this,
          &IndicatorsResultsPane::showIndicator);
  connect(variant_, &QComboBox::currentIndexChanged, this, [this] {
    showFigure(variant_->currentData().toString());
  });
  connect(tableToggle_, &QPushButton::toggled, table_, &QWidget::setVisible);
  connect(export_, &QPushButton::clicked, this,
          &IndicatorsResultsPane::exportFigure);
  connect(open_, &QPushButton::clicked, this,
          &IndicatorsResultsPane::openFolder);
  connect(choose_, &QPushButton::clicked, this,
          &IndicatorsResultsPane::chooseFolder);
  retranslate();
  showIndicator(0);
}

void IndicatorsResultsPane::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void IndicatorsResultsPane::retranslate() {
  ui::setEmptyHint(table_, tr("No results yet.\nRun the indicators, or open an "
                              "earlier run's folder."));
  const QStringList names{tr("b-value"),
                          tr("a-value"),
                          tr("ΔM"),
                          tr("E^(1/2)"),
                          tr("η"),
                          tr("μ"),
                          tr("M_mean"),
                          tr("Other")};
  for (int i = 0; i < chipButtons_.size(); ++i)
    chipButtons_[i]->setText(names.value(i));
  chipButtons_.last()->setToolTip(
      ui::helpText(tr("The elapsed time T and the annual event counts.")));
  tableToggle_->setText(tr("Window table"));
  export_->setText(tr("Export the figure…"));
  open_->setText(tr("Open folder"));
  choose_->setText(tr("Open an earlier run…"));
  ui::setHelp(variant_, tr("The figure of the chosen indicator: alone, "
                           "with each moving average, or with Bollinger "
                           "bands."));
  tableToggle_->setToolTip(ui::helpText(
      tr("Shows or hides the table of the windows: one row per window with "
         "every indicator and the risk label.")));
  export_->setToolTip(
      ui::helpText(tr("Saves a copy of the shown figure (PNG).")));
  open_->setToolTip(ui::helpText(
      tr("Opens the shown run's folder in the file manager.")));
  choose_->setToolTip(ui::helpText(
      tr("Shows the table and figures of a run folder written "
         "earlier.")));
  if (dir_.isEmpty())
    info_->setText(tr("No run yet. Run the indicators or open an earlier "
                      "output folder."));
}

void IndicatorsResultsPane::refresh() {
  if (!state_->hasResult)
    return;
  showFolder(state_->result.outDir);
}

void IndicatorsResultsPane::clear() {
  dir_.clear();
  model_->setTable({});
  figures_.clear();
  retranslate();
  showIndicator(std::max(0, chips_->checkedId()));
}

void IndicatorsResultsPane::showFolder(const QString &dir) {
  dir_ = dir;
  const QDir d(dir);
  const QStringList csvs = d.entryList({QStringLiteral("*_pencereler.csv")},
                                       QDir::Files, QDir::Name);
  cbi::IndicatorTable table;
  QString note;
  if (!csvs.isEmpty()) {
    try {
      table = cbi::readTableCsv(d.filePath(csvs.first()));
    } catch (const std::exception &e) {
      note = QString::fromUtf8(e.what());
    }
  }
  model_->setTable(table);
  figures_.clear();
  const QString prefix =
      csvs.isEmpty() ? QString()
                     : csvs.first().section(QStringLiteral("_pencereler"), 0,
                                            0) +
                           QLatin1Char('_');
  for (const QString &png :
       d.entryList({QStringLiteral("*.png")}, QDir::Files, QDir::Name)) {
    // The file name without the run's prefix: "b_value · MA 7".
    QString key = QFileInfo(png).completeBaseName();
    if (!prefix.isEmpty() && key.startsWith(prefix))
      key = key.mid(prefix.size());
    QString label = key;
    label.replace(QStringLiteral("_MA"), QStringLiteral("  ·  MA "));
    label.replace(QStringLiteral("_BB"), QStringLiteral("  ·  Bollinger "));
    figures_.push_back({label, key, d.filePath(png)});
  }
  info_->setText(
      tr("%1: %n window(s), %2 figure(s)%3", nullptr, table.rows())
          .arg(d.dirName())
          .arg(figures_.size())
          .arg(note.isEmpty() ? QString() : QStringLiteral(" — ") + note));
  showIndicator(std::max(0, chips_->checkedId()));
}

void IndicatorsResultsPane::showIndicator(int index) {
  const QStringList keys = indicatorKeys();
  index = std::clamp(index, 0, int(keys.size()) - 1);
  if (QAbstractButton *b = chips_->button(index))
    b->setChecked(true);
  const QString want = keys[index];
  const QSignalBlocker block(variant_);
  variant_->clear();
  for (const Figure &f : std::as_const(figures_)) {
    bool match = false;
    if (!want.isEmpty())
      match = f.key.startsWith(want);
    else {
      match = true;
      for (const QString &k : keys)
        if (!k.isEmpty() && f.key.startsWith(k))
          match = false;
    }
    if (match)
      variant_->addItem(f.label, f.path);
  }
  variant_->setEnabled(variant_->count() > 1);
  variant_->setVisible(variant_->count() > 0);
  showFigure(variant_->count() > 0 ? variant_->itemData(0).toString()
                                   : QString());
}

void IndicatorsResultsPane::showFigure(const QString &path) {
  shown_.clear();
  const QImage img(path);
  export_->setEnabled(!img.isNull());
  if (path.isEmpty() || img.isNull()) {
    view_->clearFigure();
    return;
  }
  shown_ = path;
  view_->setFigure(
      [img](QPainter &p, const QRectF &r) {
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(r, img);
      },
      img.size());
}

void IndicatorsResultsPane::exportFigure() {
  if (shown_.isEmpty())
    return;
  const QString to = QFileDialog::getSaveFileName(
      this, tr("Export the figure"),
      QDir::home().filePath(QFileInfo(shown_).fileName()),
      tr("PNG (*.png)"));
  if (to.isEmpty() || to == shown_)
    return;
  QFile::remove(to);
  if (!QFile::copy(shown_, to))
    info_->setText(tr("Could not write %1.").arg(to));
}

void IndicatorsResultsPane::openFolder() {
  if (!dir_.isEmpty())
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir_));
}

void IndicatorsResultsPane::chooseFolder() {
  const QString dir = QFileDialog::getExistingDirectory(
      this, tr("Output folder of an indicators run"),
      dir_.isEmpty() ? QDir::homePath() : QFileInfo(dir_).path());
  if (!dir.isEmpty())
    showFolder(dir);
}

} // namespace skg
