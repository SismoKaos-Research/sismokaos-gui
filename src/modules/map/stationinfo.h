// The box the Map page shows for a station clicked on the map: code,
// network, position, the periods it was operating (and whether it was on
// the slider's date), whether the open study has waveforms of it (from the
// study's waveform index, through study::spanData) and in how many of its
// cases it is ticked, and buttons that open a module with the station
// chosen.
//
// Those buttons send Navigator::show(target, args) with
//   {"station": code, "network": net, "lat": lat, "lon": lon}
// and what each target does with it:
//   "tdvms" (Data): the station becomes the one station wanted, with no
//     case and no dates (the period is left to the form); the FDSN form is
//     filled and the map tab shows it chosen (drawn at lat/lon when the
//     portal's list lacks it).
//   "features" (Filter and window, its first step): with the study's inputs
//     in use, the station becomes the active station
//     (study::ActiveCase::selectStation: in the active case, else in the
//     first case that ticks it); otherwise it fills the Station field and
//     the position. Held to a study whose cases lack it, the page says so
//     and changes nothing.
//   "classification": only through the active case, as above. Without a
//     study the steps read hand-chosen labelled windows and have no station
//     to choose, so the button is disabled then, and when no case of the
//     open study ticks the station.
//   "earlywarning": NET.STA joins the live SeedLink streams and the input
//     becomes the live stream (a replay reads files, not a station); the
//     button is disabled when the network is not known.
// Every button is disabled without a Navigator. Object names (tests):
// stationData, stationFeatures, stationClassification, stationEarlyWarning,
// stationClose, stationOperating, stationPeriods, stationWaveforms.
#pragma once

#include <QVariantMap>
#include <QWidget>

#include "core/module.h"
#include "modules/map/mapdata.h"

class QEvent;
class QLabel;
class QPushButton;
class QToolButton;

namespace skg {

class Card;
class Pill;

class StationInfo : public QWidget {
  Q_OBJECT
public:
  explicit StationInfo(AppContext ctx, QWidget *parent = nullptr);
  // The station to describe at the date `epoch` (UTC seconds; it says
  // whether the station was operating then). Null: nothing (hidden).
  void setStation(const mapdata::MapStation *station, double epoch);
  QString code() const { return code_; }
  // The arguments a button sends (tests).
  QVariantMap navArgs() const;

signals:
  void closeRequested();

protected:
  void changeEvent(QEvent *e) override;

private:
  void retranslate();
  void refresh();
  void go(const QString &target);
  // The cases of the open study that tick the station.
  int casesWithStation() const;

  AppContext ctx_;
  QString code_;
  mapdata::MapStation station_;
  double epoch_ = 0;

  Card *card_;
  QToolButton *close_;
  QLabel *position_, *periods_, *waveforms_;
  Pill *operating_;
  QPushButton *dataButton_, *featuresButton_, *classificationButton_,
      *earlyWarningButton_;
};

} // namespace skg
