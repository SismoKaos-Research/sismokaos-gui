#include "core/pill.h"

#include <QStyle>

namespace skg {

Pill::Pill(QWidget *parent) : QLabel(parent) {
  setObjectName(QStringLiteral("pill"));
  setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  set(Kind::Missing, QString(), false);
}

Pill::Pill(Kind kind, const QString &text, QWidget *parent) : Pill(parent) {
  set(kind, text);
}

QString Pill::kindName(Kind kind) {
  switch (kind) {
  case Kind::Ok:
    return QStringLiteral("ok");
  case Kind::Missing:
    return QStringLiteral("missing");
  case Kind::Stale:
    return QStringLiteral("stale");
  case Kind::Failed:
    return QStringLiteral("failed");
  case Kind::Running:
    return QStringLiteral("running");
  }
  return QStringLiteral("missing");
}

QString Pill::glyph(Kind kind) {
  switch (kind) {
  case Kind::Ok:
    return QStringLiteral("✓");
  case Kind::Missing:
    return QStringLiteral("○");
  case Kind::Stale:
    return QStringLiteral("↻");
  case Kind::Failed:
    return QStringLiteral("✕");
  case Kind::Running:
    return QStringLiteral("◔");
  }
  return {};
}

void Pill::set(Kind kind, const QString &text, bool withGlyph) {
  setText(withGlyph && !text.isEmpty()
              ? glyph(kind) + QLatin1Char(' ') + text
              : text);
  const QString name = kindName(kind);
  kind_ = kind;
  if (property("kind").toString() != name) {
    setProperty("kind", name);
    style()->unpolish(this);
    style()->polish(this);
  }
}

} // namespace skg
