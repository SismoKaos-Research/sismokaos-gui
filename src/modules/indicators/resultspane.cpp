#include "modules/indicators/resultspane.h"

#include "core/flowlayout.h"
#include "core/ui.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

#include "modules/analysis/figureview.h"

namespace skg {

IndicatorTableModel::IndicatorTableModel(const api::IndicatorsService *svc,
                                         QObject *parent)
    : QAbstractTableModel(parent), svc_(svc) {}

void IndicatorTableModel::reset() {
  beginResetModel();
  endResetModel();
}

int IndicatorTableModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : table().rows();
}

int IndicatorTableModel::columnCount(const QModelIndex &parent) const {
  if (parent.isValid() || table().empty())
    return 0;
  return 3 + int(table().columns.size()) + (table().risk.isEmpty() ? 0 : 1);
}

QVariant IndicatorTableModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::ToolTipRole))
    return {};
  const int r = index.row(), c = index.column();
  const size_t ur = static_cast<size_t>(r);
  if (c == 0)
    return table().xLabel.value(r);
  if (c == 1)
    return table().start[ur].toString(QStringLiteral("yyyy-MM-dd HH:mm"));
  if (c == 2)
    return table().end[ur].toString(QStringLiteral("yyyy-MM-dd HH:mm"));
  const int k = c - 3;
  if (k < table().columns.size()) {
    const double v = table().values[static_cast<size_t>(k)][ur];
    if (std::isnan(v))
      return QStringLiteral("—");
    if (table().columns[k] == QLatin1String("Event_Count"))
      return qint64(std::llround(v));
    return QString::number(v, 'g', 6);
  }
  return table().risk.value(r);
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
  if (k < table().columns.size())
    return table().columns[k];
  return QStringLiteral("Risk_Durumu");
}

QStringList IndicatorsResultsPane::indicatorKeys() {
  return api::IndicatorsService::indicatorKeys();
}

IndicatorsResultsPane::IndicatorsResultsPane(api::IndicatorsService *svc,
                                             QWidget *parent)
    : QWidget(parent), svc_(svc) {
  setObjectName(QStringLiteral("indicatorsResults"));
  model_ = new IndicatorTableModel(svc_, this);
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
  connect(variant_, &QComboBox::currentIndexChanged, this,
          [this] { showFigure(variant_->currentData().toString()); });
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
  const QStringList names{tr("b-value"), tr("a-value"), tr("ΔM"),
                          tr("E^(1/2)"), tr("η"),       tr("μ"),
                          tr("M_mean"),  tr("Other")};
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
  open_->setToolTip(
      ui::helpText(tr("Opens the shown run's folder in the file manager.")));
  choose_->setToolTip(
      ui::helpText(tr("Shows the table and figures of a run folder written "
                      "earlier.")));
  if (svc_->shown().dir.isEmpty())
    info_->setText(tr("No run yet. Run the indicators or open an earlier "
                      "output folder."));
}

void IndicatorsResultsPane::refresh() {
  const api::IndicatorsService::Shown &sh = svc_->shown();
  model_->reset();
  if (sh.dir.isEmpty())
    retranslate();
  else
    info_->setText(
        tr("%1: %n window(s), %2 figure(s)%3", nullptr, sh.table.rows())
            .arg(QDir(sh.dir).dirName())
            .arg(sh.figures.size())
            .arg(sh.note.isEmpty() ? QString()
                                   : QStringLiteral(" — ") + sh.note));
  showIndicator(std::max(0, chips_->checkedId()));
}

void IndicatorsResultsPane::clear() { svc_->clear(); }

void IndicatorsResultsPane::showFolder(const QString &dir) { svc_->open(dir); }

void IndicatorsResultsPane::showIndicator(int index) {
  const QStringList keys = indicatorKeys();
  index = std::clamp(index, 0, int(keys.size()) - 1);
  if (QAbstractButton *b = chips_->button(index))
    b->setChecked(true);
  const QSignalBlocker block(variant_);
  variant_->clear();
  for (const api::IndicatorsService::Figure &f : svc_->figuresOf(index))
    variant_->addItem(f.label, f.path);
  variant_->setEnabled(variant_->count() > 1);
  variant_->setVisible(variant_->count() > 0);
  showFigure(variant_->count() > 0 ? variant_->itemData(0).toString()
                                   : QString());
}

void IndicatorsResultsPane::showFigure(const QString &path) {
  shown_.clear();
  view_->setFile(path);
  export_->setEnabled(view_->hasFigure());
  if (view_->hasFigure())
    shown_ = path;
}

void IndicatorsResultsPane::exportFigure() {
  if (shown_.isEmpty())
    return;
  const QString to = QFileDialog::getSaveFileName(
      this, tr("Export the figure"),
      QDir::home().filePath(QFileInfo(shown_).fileName()), tr("PNG (*.png)"));
  if (to.isEmpty() || to == shown_)
    return;
  QFile::remove(to);
  if (!QFile::copy(shown_, to))
    info_->setText(tr("Could not write %1.").arg(to));
}

void IndicatorsResultsPane::openFolder() {
  const QString dir = svc_->shown().dir;
  if (!dir.isEmpty())
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void IndicatorsResultsPane::chooseFolder() {
  const QString dir = QFileDialog::getExistingDirectory(
      this, tr("Output folder of an indicators run"),
      shownFolder().isEmpty() ? QDir::homePath()
                              : QFileInfo(shownFolder()).path());
  if (!dir.isEmpty())
    showFolder(dir);
}

} // namespace skg
