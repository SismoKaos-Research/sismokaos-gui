#include "core/stattile.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QStyle>
#include <QVBoxLayout>

#include "core/theme.h"
#include "core/ui.h"

namespace skg {

StatTile::StatTile(const QString &iconId, Pill::Kind tone, QWidget *parent)
    : QFrame(parent), iconId_(iconId), tone_(tone) {
  setObjectName(QStringLiteral("statTile"));
  auto *row = new QHBoxLayout(this);
  row->setContentsMargins(20, 18, 20, 18);
  row->setSpacing(16);
  icon_ = new QLabel(this);
  icon_->setObjectName(QStringLiteral("statIcon"));
  icon_->setFixedSize(48, 48);
  icon_->setAlignment(Qt::AlignCenter);
  auto *texts = new QVBoxLayout;
  texts->setSpacing(6);
  value_ = new QLabel(this);
  value_->setObjectName(QStringLiteral("statValue"));
  caption_ = new QLabel(this);
  caption_->setObjectName(QStringLiteral("statCaption"));
  caption_->setWordWrap(true);
  texts->addStretch(1);
  texts->addWidget(value_);
  texts->addWidget(caption_);
  texts->addStretch(1);
  row->addWidget(icon_, 0, Qt::AlignVCenter);
  row->addLayout(texts, 1);
  if (Theme *t = Theme::current())
    connect(t, &Theme::changed, this, &StatTile::refreshIcon);
  setTone(tone);
}

void StatTile::setValue(const QString &value) { value_->setText(value); }

void StatTile::setCaption(const QString &caption) {
  caption_->setText(ui::caps(caption));
}

void StatTile::setTone(Pill::Kind tone) {
  tone_ = tone;
  icon_->setProperty("tone", Pill::kindName(tone));
  icon_->style()->unpolish(icon_);
  icon_->style()->polish(icon_);
  refreshIcon();
}

void StatTile::refreshIcon() {
  const Theme *t = Theme::current();
  if (!t)
    return;
  const char *token = tone_ == Pill::Kind::Ok       ? "okText"
                      : tone_ == Pill::Kind::Stale  ? "warnText"
                      : tone_ == Pill::Kind::Failed ? "dangerText"
                      : tone_ == Pill::Kind::Missing ? "neutralText"
                                                    : "infoText";
  icon_->setPixmap(
      t->icon(iconId_, t->color(QLatin1String(token))).pixmap(24, 24));
}

} // namespace skg
