#include "core/stepstrip.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace skg {

StepStrip::StepStrip(QWidget *parent) : QFrame(parent) {
  setObjectName(QStringLiteral("stepStrip"));
  auto *row = new QHBoxLayout(this);
  row->setContentsMargins(22, 12, 16, 12);
  row->setSpacing(16);
  auto *texts = new QVBoxLayout;
  texts->setSpacing(3);
  caption_ = new QLabel(this);
  caption_->setObjectName(QStringLiteral("stepCaption"));
  // A recipe's name can make it long: it wraps rather than widen the page.
  caption_->setWordWrap(true);
  title_ = new QLabel(this);
  title_->setObjectName(QStringLiteral("stepTitle"));
  title_->setWordWrap(true);
  hint_ = new QLabel(this);
  hint_->setObjectName(QStringLiteral("stepHint"));
  hint_->setWordWrap(true);
  hint_->hide();
  texts->addWidget(caption_);
  texts->addWidget(title_);
  texts->addWidget(hint_);
  row->addLayout(texts, 1);
  actions_ = new QHBoxLayout;
  actions_->setSpacing(10);
  row->addLayout(actions_);
  retranslate();
}

void StepStrip::setTitle(const QString &title) { title_->setText(title); }

void StepStrip::setHint(const QString &hint) {
  hint_->setText(hint);
  hint_->setVisible(!hint.isEmpty());
}

void StepStrip::setCaption(const QString &caption) {
  ownCaption_ = caption;
  retranslate();
}

QPushButton *StepStrip::addButton(const QString &text, ui::Look look) {
  auto *b = new QPushButton(text, this);
  ui::setLook(b, look);
  actions_->addWidget(b, 0, Qt::AlignVCenter);
  return b;
}

void StepStrip::addWidget(QWidget *w) {
  w->setParent(this);
  actions_->addWidget(w, 0, Qt::AlignVCenter);
}

void StepStrip::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QFrame::changeEvent(e);
}

void StepStrip::retranslate() {
  caption_->setText(
      ui::caps(ownCaption_.isEmpty() ? tr("Current step") : ownCaption_));
}

} // namespace skg
