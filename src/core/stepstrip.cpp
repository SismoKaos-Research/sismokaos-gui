#include "core/stepstrip.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "core/elidedlabel.h"
#include "core/flowlayout.h"

namespace skg {

StepStrip::StepStrip(QWidget *parent) : QFrame(parent) {
  setObjectName(QStringLiteral("stepStrip"));
  // One line: what the step is about, its hint beside it, its actions at
  // the right end. The tab over the page already says which step is the
  // current one, so the caption shows only when the step sets its own (a
  // recipe's name and revision).
  auto *row = new QHBoxLayout(this);
  row->setContentsMargins(16, 7, 12, 7);
  row->setSpacing(16);
  auto *texts = new QVBoxLayout;
  texts->setSpacing(2);
  caption_ = new QLabel(this);
  caption_->setObjectName(QStringLiteral("stepCaption"));
  // A recipe's name can make it long: it wraps rather than widen the page.
  caption_->setWordWrap(true);
  caption_->hide();
  // The title gives way to the actions and to a narrow window.
  title_ = new ElidedLabel(this);
  title_->setObjectName(QStringLiteral("stepTitle"));
  hint_ = new QLabel(this);
  hint_->setObjectName(QStringLiteral("stepHint"));
  hint_->setWordWrap(true);
  hint_->hide();
  auto *line = new QHBoxLayout;
  line->setSpacing(12);
  line->addWidget(title_, 0, Qt::AlignVCenter);
  line->addWidget(hint_, 1, Qt::AlignVCenter);
  texts->addWidget(caption_);
  texts->addLayout(line);
  row->addLayout(texts, 1);
  // The actions stand on one line when there is room and go on to a second
  // when there is not, so their texts never set the page's width.
  actions_ = new FlowLayout(nullptr, 10, 6);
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
  actions_->addWidget(b);
  return b;
}

void StepStrip::addWidget(QWidget *w) {
  w->setParent(this);
  actions_->addWidget(w);
}

void StepStrip::changeEvent(QEvent *e) {
  if (e->type() == QEvent::LanguageChange)
    retranslate();
  QFrame::changeEvent(e);
}

void StepStrip::retranslate() {
  caption_->setText(ui::caps(ownCaption_));
  caption_->setVisible(!ownCaption_.isEmpty());
}

} // namespace skg
