#include "modules/features/resultspane.h"

#include "core/ui.h"

#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>

#include <stdexcept>

#include "api/featuresservice.h"
#include "modules/features/npymodel.h"

namespace skg {

ResultsPane::ResultsPane(QWidget *parent) : QWidget(parent) {
  files_ = new QListWidget(this);
  refresh_ = new QPushButton(this);
  open_ = new QPushButton(this);
  summary_ = new QLabel(this);
  summary_->setWordWrap(true);
  model_ = new NpyModel(this);
  table_ = new QTableView(this);
  table_->setModel(model_);
  table_->horizontalHeader()->setSectionResizeMode(
      QHeaderView::ResizeToContents);
  text_ = new QPlainTextEdit(this);
  text_->setReadOnly(true);
  text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  stack_ = new QStackedWidget(this);
  stack_->addWidget(text_);
  stack_->addWidget(table_);

  auto *buttons = new QHBoxLayout;
  buttons->addWidget(refresh_);
  buttons->addWidget(open_);
  buttons->addStretch(1);
  auto *left = new QWidget(this);
  auto *ll = new QVBoxLayout(left);
  ll->setContentsMargins(0, 0, 0, 0);
  ll->addLayout(buttons);
  ll->addWidget(files_, 1);
  auto *right = new QWidget(this);
  auto *rl = new QVBoxLayout(right);
  rl->setContentsMargins(0, 0, 0, 0);
  rl->addWidget(summary_);
  rl->addWidget(stack_, 1);
  auto *split = new QSplitter(Qt::Horizontal, this);
  split->addWidget(left);
  split->addWidget(right);
  split->setStretchFactor(0, 1);
  split->setStretchFactor(1, 3);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(split);

  connect(refresh_, &QPushButton::clicked, this, &ResultsPane::refresh);
  connect(open_, &QPushButton::clicked, this, [this] {
    if (!dir_.isEmpty())
      QDesktopServices::openUrl(QUrl::fromLocalFile(dir_));
  });
  connect(files_, &QListWidget::currentItemChanged, this,
          [this](QListWidgetItem *cur, QListWidgetItem *) { preview(cur); });
  retranslate();
}

void ResultsPane::setDirectory(const QString &dir) {
  dir_ = dir;
  refresh();
}

void ResultsPane::refresh() {
  const QString selected =
      files_->currentItem() ? files_->currentItem()->text() : QString();
  files_->clear();
  if (dir_.isEmpty() || !QDir(dir_).exists()) {
    summary_->setText(tr("No output directory yet."));
    showText(QString());
    return;
  }
  const QList<api::FeaturesResultFile> entries =
      api::FeaturesService::results(dir_);
  for (const api::FeaturesResultFile &f : entries) {
    auto *item = new QListWidgetItem(f.name, files_);
    item->setData(Qt::UserRole, f.path);
    item->setToolTip(tr("%1 bytes").arg(f.bytes));
    if (f.name == selected)
      files_->setCurrentItem(item);
  }
  if (entries.isEmpty()) {
    summary_->setText(tr("No results in %1.").arg(dir_));
    showText(QString());
  } else if (!files_->currentItem())
    files_->setCurrentRow(0);
}

void ResultsPane::showText(const QString &text) {
  text_->setPlainText(text);
  stack_->setCurrentWidget(text_);
}

void ResultsPane::preview(QListWidgetItem *item) {
  if (!item) {
    showText(QString());
    return;
  }
  const api::FeaturesResult r =
      api::FeaturesService::readResult(item->data(Qt::UserRole).toString());
  summary_->setText(r.summary);
  if (r.table) {
    model_->setTable(r.columns, r.rows, r.totalRows);
    stack_->setCurrentWidget(table_);
  } else {
    showText(r.text);
  }
}

void ResultsPane::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QWidget::changeEvent(e);
}

void ResultsPane::retranslate() {
  refresh_->setText(tr("Refresh"));
  open_->setText(tr("Open folder"));
  refresh_->setToolTip(
      ui::helpText(tr("Lists the files of the output directory again.")));
  open_->setToolTip(
      ui::helpText(tr("Opens the output directory in the file manager.")));
}

} // namespace skg
