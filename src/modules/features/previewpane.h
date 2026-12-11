// The "Time series" card of the Filter and window step: one hour of the
// station's waveforms as the features see them, filtered and decimated by
// the preprocessing of the settings shown, one component at a time. It
// reads only when asked ("Show an hour"), through FeaturesService::preview
// (off this thread), which stops at the first hour-long block it gets: the
// hour the period read starts with, or the first of the files.
#pragma once

#include <QPointer>
#include <QWidget>

#include <functional>
#include <vector>

#include "fx/config.h"

class QComboBox;
class QLabel;
class QPushButton;

namespace skg {

class Card;
namespace api {
class FeaturesService;
struct FeaturesPreview;
struct Error;
} // namespace api

// The trace itself: min and max per pixel column, so an hour fits.
class TracePlot : public QWidget {
  Q_OBJECT
public:
  explicit TracePlot(QWidget *parent = nullptr);
  void setTrace(std::vector<double> samples, double fs, double startEpoch);
  void clear();
  bool hasTrace() const { return !samples_.empty(); }
  QSize sizeHint() const override { return {420, 200}; }

protected:
  void paintEvent(QPaintEvent *e) override;

private:
  std::vector<double> samples_;
  double fs_ = 0, start_ = 0;
};

class PreviewPane : public QObject {
  Q_OBJECT
public:
  PreviewPane(api::FeaturesService *service, QWidget *parent);
  ~PreviewPane() override;

  Card *card() const { return card_; }
  // What "Show an hour" reads, asked for when it is pressed.
  void setSource(std::function<fx::Config()> source) {
    source_ = std::move(source);
  }
  // Forgets what was shown (another station or case).
  void clear();
  void retranslate();

private:
  void show();
  void shown(const api::FeaturesPreview &p, const api::Error &e);
  void showComponent();

  Card *card_;
  QComboBox *component_;
  QPushButton *read_;
  QLabel *note_;
  TracePlot *plot_;
  api::FeaturesService *service_;
  std::function<fx::Config()> source_;
  bool reading_ = false;
  int asked_ = 0; // which reading the pane waits for
  std::vector<double> e_, n_, z_;
  double fs_ = 0, start_ = 0;
  QString what_; // what is shown, for the note
};

} // namespace skg
