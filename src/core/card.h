// A card: a white panel with a 1px border and rounded corners, a header row
// on the second surface colour (an icon, the title, an optional hint, and
// actions on the right), and a body below.
//
//   auto *card = new Card(parent);
//   card->setIcon(QStringLiteral("cases"));      // core/resources/icons
//   card->setTitle(tr("Cases"));                 // again on LanguageChange
//   card->setHint(tr("%n case(s)", nullptr, n));
//   card->addAction(someButton);
//   card->body()->addWidget(table);
//   card->setBodyMargins(0);                     // a table to the edges
//
// The icon is drawn in the accent colour and redrawn when the theme
// changes. A card with no title and no icon has no header row. Style:
// theme.qss "skg--Card", QFrame#cardHeader, QLabel#cardHeading,
// QLabel#cardHint; setStripe() puts a coloured line along the top (Home's
// module cards).
#pragma once

#include <QFrame>
#include <QString>
#include <QVBoxLayout>

class QHBoxLayout;
class QLabel;

namespace skg {

class Card : public QFrame {
  Q_OBJECT
public:
  explicit Card(QWidget *parent = nullptr);

  void setTitle(const QString &title);
  void setIcon(const QString &iconId);
  // Muted text after the title ("4 cases · 8 station rows").
  void setHint(const QString &hint);
  // A widget at the right end of the header row (a button, a combo box).
  void addAction(QWidget *w);
  // The body: add the card's contents here.
  QVBoxLayout *body() const { return body_; }
  // The body's margins (default 20 on every side).
  void setBodyMargins(int margin);
  // "accent", "orange" or "success": a 4px line of that colour on top;
  // empty for none.
  void setStripe(const QString &stripe);
  // The header row without its own background (for a card whose body
  // continues the header, as Home's module cards).
  void setPlainHeader(bool on);

  QLabel *titleLabel() const { return title_; }
  QWidget *header() const { return header_; }

private:
  void refreshIcon();
  void updateHeader();

  QFrame *header_;
  QHBoxLayout *headerLayout_;
  QLabel *icon_;
  QLabel *title_;
  QLabel *hint_;
  QVBoxLayout *body_;
  QString iconId_;
};

} // namespace skg
