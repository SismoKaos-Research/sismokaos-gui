// The editor of the feature-extraction Config the Features steps share
// (FeaturesService::config): the filter and window settings, the chaos
// settings, the calibration on quiet periods and the band table, each on a
// card of its own. It shows the service's config and gives it every edit;
// config() reads the widgets back on top of the last config shown (fields
// the editor does not show, such as the calibrated SampEn tolerances, pass
// through unchanged).
//
// The pane lays nothing out itself: the Features steps put its cards where
// they belong (the filter and the bands on "Filter and window", the chaos
// and calibration cards on "Chaos features"), so the two steps edit the one
// configuration. The pane stays as an invisible child of the page that
// holds it and keeps the cards' texts in the interface language.
#pragma once

#include <QList>
#include <QWidget>

#include "fx/config.h"

class QLineEdit;
class QSpinBox;
class QDoubleSpinBox;
class QCheckBox;
class QPushButton;
class QTableView;
class QLabel;
class QGridLayout;

namespace skg {

class BandsModel;
class Card;
namespace api {
class FeaturesService;
}

class ConfigPane : public QWidget {
  Q_OBJECT
public:
  explicit ConfigPane(api::FeaturesService *service, QWidget *parent = nullptr);

  void setConfig(const fx::Config &cfg);
  fx::Config config() const;

  // The cards, to be put in a layout by the caller.
  Card *filterCard() const { return filterCard_; }
  Card *chaosCard() const { return chaosCard_; }
  Card *calibrationCard() const { return calibrationCard_; }
  Card *bandsCard() const { return bandsCard_; }
  // Held to a study's case: the station and the period read are the case's
  // and are not typed here.
  void setHeld(bool held);
  // The number of days the period read spans, for the window count under
  // the filter card (0: not known, the period is open).
  int periodDays() const;

signals:
  void edited();

protected:
  void changeEvent(QEvent *e) override;

private:
  void retranslate();
  // The widgets' config becomes the service's.
  void push();
  void updateWindowCount();
  QDoubleSpinBox *dspin(double lo, double hi, int decimals, double step);
  QSpinBox *ispin(int lo, int hi);
  void browseFile(QLineEdit *target, const QString &filter);

  api::FeaturesService *service_;
  bool pushing_ = false;
  fx::Config base_;
  struct Row {
    QLabel *label;
    const char *source;
  };
  QList<Row> rows_;
  Card *filterCard_, *chaosCard_, *calibrationCard_, *bandsCard_;
  QLabel *windowCount_;

  QLineEdit *station_;
  // Optional: the period read (ISO dates, UTC) and the sensor read.
  QLineEdit *from_, *to_, *channels_;
  QDoubleSpinBox *fs_, *staSec_, *freqmin_, *freqmax_, *splitHz_;
  QSpinBox *winSec_, *stepSec_, *ltaSec_;
  QCheckBox *chaosOnly_;

  QSpinBox *tau_, *dim_, *evolve_, *minSamples_, *sampentM_;
  QDoubleSpinBox *meanPeriod_, *riseLo_, *riseHi_, *horizon_, *sampentR_;
  QLabel *sampentTol_;

  QLineEdit *catalog_, *stationCoords_;
  QPushButton *catalogBrowse_, *stationCoordsBrowse_;
  QCheckBox *useCoords_;
  QDoubleSpinBox *lat_, *lon_, *minMag_, *maxDist_, *preSec_, *minPost_, *coda_,
      *loud_;
  QSpinBox *maxWindows_, *seed_, *maxTau_, *maxDim_;

  BandsModel *bands_;
  QTableView *bandsView_;
  QPushButton *addBand_, *removeBand_;
  QLabel *bandsNote_;
};

} // namespace skg
