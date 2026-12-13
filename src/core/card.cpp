#include "core/card.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QStyle>
#include <QVBoxLayout>

#include "core/elidedlabel.h"
#include "core/theme.h"

namespace skg {

Card::Card(QWidget *parent) : QFrame(parent) {
  setAttribute(Qt::WA_StyledBackground, true);
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(1, 1, 1, 1);
  outer->setSpacing(0);
  header_ = new QFrame(this);
  header_->setObjectName(QStringLiteral("cardHeader"));
  headerLayout_ = new QHBoxLayout(header_);
  headerLayout_->setContentsMargins(20, 12, 16, 12);
  headerLayout_->setSpacing(10);
  icon_ = new QLabel(header_);
  icon_->setObjectName(QStringLiteral("cardIcon"));
  icon_->setFixedSize(18, 18);
  // The heading and the hint give way to the header's buttons and to a
  // narrow window (ElidedLabel): they never set the card's width.
  title_ = new ElidedLabel(header_);
  title_->setObjectName(QStringLiteral("cardHeading"));
  hint_ = new ElidedLabel(header_);
  hint_->setObjectName(QStringLiteral("cardHint"));
  headerLayout_->addWidget(icon_);
  headerLayout_->addWidget(title_);
  headerLayout_->addWidget(hint_);
  headerLayout_->addStretch(1);
  outer->addWidget(header_);
  auto *bodyWidget = new QWidget(this);
  bodyWidget->setObjectName(QStringLiteral("cardBody"));
  body_ = new QVBoxLayout(bodyWidget);
  body_->setContentsMargins(20, 18, 20, 18);
  body_->setSpacing(10);
  outer->addWidget(bodyWidget, 1);
  if (Theme *t = Theme::current())
    connect(t, &Theme::changed, this, &Card::refreshIcon);
  updateHeader();
}

void Card::setTitle(const QString &title) {
  title_->setText(title);
  updateHeader();
}

void Card::setIcon(const QString &iconId) {
  iconId_ = iconId;
  refreshIcon();
  updateHeader();
}

void Card::setHint(const QString &hint) {
  hint_->setText(hint);
  updateHeader();
}

void Card::addAction(QWidget *w) {
  w->setParent(header_);
  headerLayout_->addWidget(w);
  updateHeader();
}

void Card::setBodyMargins(int margin) {
  body_->setContentsMargins(margin, margin, margin, margin);
}

void Card::setStripe(const QString &stripe) {
  setProperty("stripe", stripe);
  style()->unpolish(this);
  style()->polish(this);
}

void Card::setPlainHeader(bool on) {
  header_->setProperty("plain", on);
  header_->style()->unpolish(header_);
  header_->style()->polish(header_);
}

void Card::refreshIcon() {
  const Theme *t = Theme::current();
  icon_->setVisible(!iconId_.isEmpty());
  if (iconId_.isEmpty() || !t)
    return;
  icon_->setPixmap(t->icon(iconId_, t->color(QStringLiteral("accentText")))
                       .pixmap(18, 18));
}

void Card::updateHeader() {
  icon_->setVisible(!iconId_.isEmpty());
  hint_->setVisible(!hint_->text().isEmpty());
  header_->setVisible(!title_->text().isEmpty() || !iconId_.isEmpty() ||
                      headerLayout_->count() > 4);
}

} // namespace skg
