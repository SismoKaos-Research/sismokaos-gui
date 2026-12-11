// "Get waveforms for <case>": the guided way through the Data page. It lists
// the stations a case needs, says what the study's waveform folders already
// hold for the case's span and what is missing, and gets the missing days in
// one step. The work is TdvmsService's guide (api/tdvmsservice.h): this
// panel shows it and passes the clicks on. Nothing here asks the user to
// know what a campaign, a ledger or a slot is; the expert view below the
// panel shows the same download with all of that.
//
// The same panel offers to take up a download of the study that was left
// unfinished.
#pragma once

#include <QDateTime>
#include <QFrame>
#include <QMap>
#include <QStringList>

#include "api/tdvmsservice.h"
#include "core/module.h"

class QLabel;
class QPushButton;
class QTableWidget;

namespace skg {

class Card;
class StepStrip;

class CaseDownloads : public QFrame {
  Q_OBJECT
public:
  // What reaches outside the program, replaceable so that tests never do.
  using Hooks = api::TdvmsHooks;
  using Mode = api::TdvmsGuideMode;
  using Spans = api::TdvmsSpans; // [from, to) each
  using Planned = api::TdvmsPlanned;

  explicit CaseDownloads(AppContext ctx, QWidget *parent = nullptr);

  // These pass on to the service (TdvmsService's methods of the same
  // names).
  void setHooks(const Hooks &hooks);
  void setPortalStations(const QList<tdvms::CatalogStation> &stations);
  void setFdsnDefaults(const QString &service, const QString &channels);
  void setCase(const QString &name, const QStringList &stations,
               const QDateTime &from, const QDateTime &to,
               const QString &network);
  void setSpans(const QMap<QString, Spans> &perStation);
  void setStations(const QStringList &stations);
  void dismiss();
  Planned plan();
  void start();
  void refresh();

  // What the service's guide says.
  QStringList stations() const;
  Mode mode() const;
  bool guiding() const {
    return mode() == Mode::Case || mode() == Mode::Resume;
  }
  bool running() const;
  bool portalRunning() const;
  QString blockedReason() const;
  tdvms::Campaign download() const;
  QString caseName() const;
  // The strip over the panel: its title says what is wanted.
  StepStrip *strip() const { return strip_; }

signals:
  void mailboxRequested();
  void modeChanged();
  void runningChanged();
  void dismissed();

protected:
  void changeEvent(QEvent *e) override;

private:
  api::TdvmsService &service() const;
  void retranslate();
  void fillTable();
  void updateTexts();
  void sourceChosen(const QString &code, int index);

  AppContext ctx_;

  StepStrip *strip_; // the title and the lead, the way back and on
  Card *card_;       // the stations, what they need, the buttons
  QTableWidget *table_;
  QLabel *summary_;
  QLabel *mailNote_;
  QPushButton *mailButton_;
  QLabel *why_;
  QLabel *done_;
  QPushButton *go_;
  QPushButton *stop_;
  QPushButton *retry_;
  QPushButton *cases_;
  QPushButton *recipes_;
  QPushButton *dismiss_;
  QWidget *body_;
};

} // namespace skg
