// Home: where the open study stands and what to do next. The first step of
// the "home" group (the Runs page is its second).
//
// From the top: a line with the next step and a button to it (the first
// thing missing: a study, cases, the waveforms of a case's stations, runs;
// else the comparison), a band with the study's name, three tiles (cases,
// station rows with waveforms, cells done), and a card per module listing
// its steps, with the state of those whose state can be told. With no study
// open, the band offers New study and Open study, and the first steps of a
// new user are shown until dismissed.
//
// What it shows is the home service's summary (api/homeservice.h), asked
// for only while Home is on screen (a change made elsewhere is caught up
// with when Home is shown again).
#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "api/homeservice.h"
#include "core/module.h"

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace skg {

class Card;
class StatTile;

class HomeModule : public Module {
  Q_OBJECT
public:
  // `manualUrl`: where the first steps send a new user to read on.
  explicit HomeModule(QString manualUrl = {}, QObject *parent = nullptr);
  QString id() const override { return QStringLiteral("home"); }
  QString group() const override { return groups::kHome; }
  QString title() const override { return tr("Overview"); }
  QString description() const override {
    return tr("Where the open study stands, and what to do next");
  }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;

private:
  QString manualUrl_;
};

class HomePage : public QWidget {
  Q_OBJECT
public:
  HomePage(AppContext ctx, const QString &manualUrl,
           QWidget *parent = nullptr);

  // Asks for the summary now (tests; Home itself does it when shown).
  void refresh();
  const api::HomeSummary &summary() const { return summary_; }
  // What the next-step line says and where its button goes.
  QString nextText() const;
  api::HomeNext next() const { return api::HomeService::nextStep(summary_); }

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void retranslate();
  void render();
  void markDirty();
  void goNext();
  void fillCard(int index);

  AppContext ctx_;
  QString manualUrl_;
  api::HomeService &home() const;
  api::HomeSummary summary_;
  bool dirty_ = true;

  QWidget *banner_;
  QLabel *bannerIcon_;
  QLabel *bannerText_;
  QPushButton *bannerButton_;
  QWidget *hero_;
  QLabel *heroCaption_, *heroTitle_, *heroText_;
  QPushButton *heroFirst_, *heroSecond_;
  QWidget *firstRun_;
  QLabel *firstRunText_;
  QPushButton *firstRunClose_;
  QWidget *tiles_;
  StatTile *casesTile_, *rowsTile_, *cellsTile_;
  struct ModuleCard {
    QString group;
    Card *card = nullptr;
    QLabel *text = nullptr;
    QVBoxLayout *steps = nullptr;
    QPushButton *go = nullptr;
  };
  QList<ModuleCard> cards_;
};

} // namespace skg
