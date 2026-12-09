// One number with what it counts, on a card: an icon in a tinted square,
// the value large, the caption small in capitals below it.
//
//   auto *tile = new StatTile(QStringLiteral("cases"), Pill::Kind::Running);
//   tile->setValue(QStringLiteral("4"));
//   tile->setCaption(tr("Cases · 3 earthquakes, 1 reference"));
//
// The tone tints the icon's square with a state's colours (Running: blue,
// Ok: green, Stale: orange, Failed: red). The caption is put in capitals
// here; set it again on a language change. Style: theme.qss
// QFrame#statTile, QLabel#statIcon[tone=…], #statValue, #statCaption.
#pragma once

#include <QFrame>
#include <QString>

#include "core/pill.h"

class QLabel;

namespace skg {

class StatTile : public QFrame {
  Q_OBJECT
public:
  explicit StatTile(const QString &iconId,
                    Pill::Kind tone = Pill::Kind::Running,
                    QWidget *parent = nullptr);

  void setValue(const QString &value);
  void setCaption(const QString &caption);
  void setTone(Pill::Kind tone);

  QLabel *valueLabel() const { return value_; }
  QLabel *captionLabel() const { return caption_; }

private:
  void refreshIcon();

  QString iconId_;
  Pill::Kind tone_;
  QLabel *icon_;
  QLabel *value_;
  QLabel *caption_;
};

} // namespace skg
