// For the tests that hold a page to the smallest screen: where a widget's
// minimum width comes from, as the chain of its widest children, each with
// its class, name and minimum width. Where children side by side make the
// width, all of them are named in brackets. The fonts of the CI runners are
// wider than a desktop's, so this is what a failure there has to say.
#pragma once

#include <QScrollArea>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <algorithm>

inline QString widestPath(const QWidget *w) {
  QStringList chain;
  while (w) {
    const int least = std::max(w->minimumSizeHint().width(), w->minimumWidth());
    chain << QStringLiteral("%1#%2 %3")
                 .arg(QLatin1String(w->metaObject()->className()),
                      w->objectName())
                 .arg(least);
    const QWidget *widest = nullptr;
    int most = -1;
    QList<QWidget *> children =
        w->findChildren<QWidget *>(Qt::FindDirectChildrenOnly);
    if (const auto *scroll = qobject_cast<const QScrollArea *>(w))
      children = {scroll->widget()};
    QStringList beside;
    for (const QWidget *c : std::as_const(children)) {
      if (!c)
        continue;
      if (c->isWindow() || c->isHidden())
        continue;
      const int m = std::max(c->minimumSizeHint().width(), c->minimumWidth());
      if (m > 80)
        beside << QStringLiteral("%1#%2 %3")
                      .arg(QLatin1String(c->metaObject()->className()),
                           c->objectName())
                      .arg(m);
      if (m > most) {
        most = m;
        widest = c;
      }
    }
    if (most > 0 && least > most + most / 4 && beside.size() > 1)
      chain.last() +=
          QStringLiteral(" [%1]").arg(beside.join(QStringLiteral(" + ")));
    w = widest && most > 200 ? widest : nullptr;
  }
  return chain.join(QStringLiteral(" > "));
}
