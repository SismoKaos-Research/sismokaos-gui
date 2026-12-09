// A state in a word: "✓ 4 / 4 cases", "↻ 2 stale", "✕ failed". A small
// rounded label in the state's colours (theme.qss, QLabel#pill[kind=…]),
// with a glyph in front so the state does not rest on colour alone.
//
//   auto *p = new Pill(Pill::Kind::Ok, tr("4 / 4 cases"), parent);
//   p->set(Pill::Kind::Stale, tr("2 stale"));
//
// The text is the caller's and is set again on a language change by the
// caller, as any label's.
#pragma once

#include <QLabel>
#include <QString>

namespace skg {

class Pill : public QLabel {
  Q_OBJECT
public:
  // Missing is also the neutral kind ("skipped", "waiting").
  enum class Kind { Ok, Missing, Stale, Failed, Running };

  explicit Pill(QWidget *parent = nullptr);
  Pill(Kind kind, const QString &text, QWidget *parent = nullptr);

  // The glyph goes in front of `text`; withGlyph false leaves it out.
  void set(Kind kind, const QString &text, bool withGlyph = true);
  Kind kind() const { return kind_; }

  // "ok", "missing", "stale", "failed", "running": the style sheet's name.
  static QString kindName(Kind kind);
  // ✓ ○ ↻ ✕ ◔
  static QString glyph(Kind kind);

private:
  Kind kind_ = Kind::Missing;
};

} // namespace skg
