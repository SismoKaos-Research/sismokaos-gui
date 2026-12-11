#include "modules/analysis/labelspane.h"

#include "core/ui.h"

#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QTableView>
#include <QVBoxLayout>

#include "analysis/label.h"
#include "fx/npy.h"
#include "modules/features/npymodel.h"

namespace skg {

LabelsPane::LabelsPane(api::CatalogService *cat, QWidget *parent)
    : QWidget(parent), cat_(cat) {
  info_ = new QLabel(this);
  info_->setWordWrap(true);
  result_ = new QLabel(this);
  result_->setWordWrap(true);
  winSec_ = new QDoubleSpinBox(this);
  winSec_->setRange(1, 86400);
  winSec_->setDecimals(0);
  winSec_->setValue(200);
  run_ = new QPushButton(this);
  model_ = new NpyModel(this);
  preview_ = new QTableView(this);
  preview_->setModel(model_);
  preview_->horizontalHeader()->setSectionResizeMode(
      QHeaderView::ResizeToContents);
  auto *bar = new QHBoxLayout;
  bar->addWidget(ui::buddyLabel(tr("Window length (s)"), winSec_, this));
  bar->addWidget(winSec_);
  bar->addWidget(run_);
  bar->addStretch(1);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(info_);
  layout->addLayout(bar);
  layout->addWidget(result_);
  layout->addWidget(preview_, 1);
  connect(run_, &QPushButton::clicked, this, &LabelsPane::run);
  retranslate();
}

void LabelsPane::refresh() {
  const api::CatalogService &c = *cat_;
  winSec_->setValue(c.winSec());
  const bool ready = c.hasTable() && !c.events()->empty();
  run_->setEnabled(ready);
  if (!c.hasTable())
    info_->setText(tr("Load a feature table first."));
  else if (c.events()->empty())
    info_->setText(tr("Load the earthquake catalog to label %1.")
                       .arg(QFileInfo(c.tablePath()).fileName()));
  else if (!c.position())
    info_->setText(tr("Without the station's position the labels carry "
                      "magnitudes and counts only; set the "
                      "station for distances and directions."));
  else
    info_->setText(
        tr("Every window gets the events whose origin time falls inside it: "
           "magnitude, position, "
           "distance and direction from %1, the distance class and a 0/1 flag.")
            .arg(c.position()->code));
}

void LabelsPane::run() {
  if (!cat_->hasTable() || cat_->events()->empty())
    return;
  api::CatalogService::Labels out;
  api::Error e;
  if (!cat_->labelWindows(winSec_->value(), &out, &e)) {
    QMessageBox::warning(this, tr("Labels"), e.message);
    return;
  }
  result_->setText(
      tr("%n window(s), %1 with events (%2%). Written: %3 and %4", nullptr,
         out.windows)
          .arg(out.withEvents)
          .arg(out.windows ? 100.0 * out.withEvents / out.windows : 0.0, 0, 'f',
               1)
          .arg(QFileInfo(out.csvPath).fileName(),
               QFileInfo(out.npyPath).fileName()));
  try {
    model_->loadNpy(out.npyPath);
  } catch (const std::exception &ex) {
    result_->setText(result_->text() + QStringLiteral("\n") +
                     QString::fromUtf8(ex.what()));
  }
}

void LabelsPane::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void LabelsPane::retranslate() {
  run_->setText(tr("Label the windows"));
  ui::setHelp(winSec_,
              tr("Length of one feature window in seconds. An earthquake is "
                 "assigned to the window its origin time falls in. Filled "
                 "from the table's run metadata when that is found."));
  run_->setToolTip(ui::helpText(
      tr("Adds to every window the earthquakes that happened in it "
         "(magnitude, position, distance and direction from the station, "
         "a 0/1 flag) and writes <name>_etiketli.csv and .npy beside the "
         "table.")));
}

} // namespace skg
