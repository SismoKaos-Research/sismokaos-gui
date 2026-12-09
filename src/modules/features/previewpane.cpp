#include "modules/features/previewpane.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QThread>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <exception>

#include "core/card.h"
#include "core/theme.h"
#include "core/ui.h"
#include "fx/preprocess.h"

namespace skg {

// ---- the plot -------------------------------------------------------------

TracePlot::TracePlot(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("tracePlot"));
  setMinimumHeight(150);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void TracePlot::setTrace(std::vector<double> samples, double fs,
                         double startEpoch) {
  samples_ = std::move(samples);
  fs_ = fs;
  start_ = startEpoch;
  update();
}

void TracePlot::clear() {
  samples_.clear();
  update();
}

void TracePlot::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const Theme *t = Theme::current();
  const QColor ink = t ? t->color(QStringLiteral("accent")) : QColor(Qt::blue);
  const QColor muted =
      t ? t->color(QStringLiteral("muted")) : QColor(Qt::gray);
  const QColor frame =
      t ? t->color(QStringLiteral("border")) : QColor(Qt::lightGray);
  const QRectF area = QRectF(rect()).adjusted(8, 8, -8, -24);
  p.setPen(QPen(frame, 1));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(area, 6, 6);
  if (samples_.empty() || area.width() < 10)
    return;
  // The level: a robust range, so one spike does not flatten the rest.
  std::vector<double> sorted = samples_;
  std::sort(sorted.begin(), sorted.end());
  const auto at = [&sorted](double q) {
    return sorted[size_t(q * double(sorted.size() - 1))];
  };
  double lo = at(0.001), hi = at(0.999);
  if (!(hi > lo)) {
    lo -= 1;
    hi += 1;
  }
  const double pad = 0.08 * (hi - lo);
  lo -= pad;
  hi += pad;
  const auto y = [&](double v) {
    v = std::clamp(v, lo, hi);
    return area.bottom() - (v - lo) / (hi - lo) * area.height();
  };
  // Zero line, then min and max per column.
  p.setPen(QPen(frame, 1, Qt::DashLine));
  if (lo < 0 && hi > 0)
    p.drawLine(QPointF(area.left(), y(0)), QPointF(area.right(), y(0)));
  p.setPen(QPen(ink, 1));
  const int columns = int(area.width());
  const double perColumn = double(samples_.size()) / double(columns);
  for (int c = 0; c < columns; ++c) {
    const size_t a = size_t(c * perColumn);
    const size_t b = std::min(samples_.size(),
                              std::max(a + 1, size_t((c + 1) * perColumn)));
    double mn = samples_[a], mx = samples_[a];
    for (size_t i = a; i < b; ++i) {
      mn = std::min(mn, samples_[i]);
      mx = std::max(mx, samples_[i]);
    }
    const double x = area.left() + c + 0.5;
    p.drawLine(QPointF(x, y(mn)), QPointF(x, y(mx) - 0.5));
  }
  // The time axis: start and end of what is shown.
  p.setPen(muted);
  const QDateTime t0 = QDateTime::fromMSecsSinceEpoch(
      qint64(start_ * 1000.0), QTimeZone::UTC);
  const QDateTime t1 =
      t0.addMSecs(qint64(double(samples_.size()) / fs_ * 1000.0));
  const QRectF axis(area.left(), area.bottom() + 4, area.width(), 18);
  p.drawText(axis, Qt::AlignLeft | Qt::AlignVCenter,
             t0.toString(QStringLiteral("yyyy-MM-dd HH:mm")) +
                 QStringLiteral(" UTC"));
  p.drawText(axis, Qt::AlignRight | Qt::AlignVCenter,
             t1.toString(QStringLiteral("HH:mm")));
}

// ---- the card ---------------------------------------------------------------

PreviewPane::PreviewPane(QWidget *parent) : QObject(parent) {
  card_ = new Card(parent);
  card_->setObjectName(QStringLiteral("timeSeriesCard"));
  card_->setIcon(QStringLiteral("waveform"));
  component_ = new QComboBox(card_);
  component_->setObjectName(QStringLiteral("previewComponent"));
  component_->addItem(QStringLiteral("Z"), 2);
  component_->addItem(QStringLiteral("N"), 1);
  component_->addItem(QStringLiteral("E"), 0);
  read_ = new QPushButton(card_);
  read_->setObjectName(QStringLiteral("previewRead"));
  ui::setLook(read_, ui::Look::Outline);
  card_->addAction(component_);
  card_->addAction(read_);
  plot_ = new TracePlot(card_);
  note_ = new QLabel(card_);
  note_->setObjectName(QStringLiteral("previewNote"));
  note_->setProperty("role", QStringLiteral("hint"));
  note_->setWordWrap(true);
  card_->body()->addWidget(plot_, 1);
  card_->body()->addWidget(note_);
  connect(read_, &QPushButton::clicked, this, &PreviewPane::show);
  connect(component_, &QComboBox::currentIndexChanged, this,
          &PreviewPane::showComponent);
  retranslate();
}

PreviewPane::~PreviewPane() {
  // A read still going on ends at its next look at the flag, and finds
  // nobody to tell.
  if (stop_)
    stop_->store(true);
}

void PreviewPane::retranslate() {
  card_->setTitle(tr("Time series"));
  read_->setText(reading_ ? tr("Stop") : tr("Show an hour"));
  read_->setToolTip(ui::helpText(
      tr("Reads one hour of the station's waveforms, the first of the "
         "period read (or of the files), and shows it filtered and "
         "decimated by the settings beside, as the features see it.")));
  ui::setHelp(component_, tr("Which component of the hour is drawn: Z "
                             "(vertical), N or E."));
  if (!reading_ && !plot_->hasTrace() && what_.isEmpty())
    note_->setText(tr("Nothing read yet. \"Show an hour\" reads the first "
                      "hour of the period with the settings shown."));
  else if (!what_.isEmpty())
    note_->setText(what_);
}

void PreviewPane::clear() {
  // A read going on is dropped: what it finds is not of this station.
  if (stop_)
    stop_->store(true);
  stop_.reset();
  reading_ = false;
  e_.clear();
  n_.clear();
  z_.clear();
  what_.clear();
  plot_->clear();
  retranslate();
}

void PreviewPane::showComponent() {
  const int c = component_->currentData().toInt();
  const std::vector<double> &v = c == 0 ? e_ : c == 1 ? n_ : z_;
  if (v.empty())
    plot_->clear();
  else
    plot_->setTrace(v, fs_, start_);
}

void PreviewPane::show() {
  if (reading_) {
    if (stop_)
      stop_->store(true);
    return;
  }
  if (!source_)
    return;
  fx::Config cfg = source_();
  if (cfg.dataDir.isEmpty() && cfg.inputFiles.isEmpty()) {
    what_ = tr("⚠ No waveforms to read: choose the station's folder, or a "
               "case and a station of the study.");
    retranslate();
    return;
  }
  // One block is enough: stop as soon as it is in.
  if (cfg.startEpoch)
    cfg.endEpoch = *cfg.startEpoch + 3600.0;
  auto stop = std::make_shared<std::atomic_bool>(false);
  stop_ = stop;
  reading_ = true;
  what_ = tr("Reading…");
  retranslate();
  QPointer<PreviewPane> self(this);
  QThread *worker = QThread::create([self, cfg, stop] {
    fx::ChannelChunk first;
    bool got = false;
    QString error;
    try {
      fx::PreprocessOptions opt;
      opt.stagingRoot = QDir::tempPath();
      opt.shouldStop = [&] { return stop->load() || got; };
      fx::preprocessDirectory(cfg.dataDir, cfg, opt,
                              [&](fx::ChannelChunk &&c) {
                                if (!got && !c.z.empty()) {
                                  first = std::move(c);
                                  got = true;
                                }
                              });
    } catch (const std::exception &e) {
      if (!got)
        error = QString::fromUtf8(e.what());
    }
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [self, first = std::move(first), got, error, stop]() mutable {
          if (!self || stop.get() != self->stop_.get())
            return;
          self->reading_ = false;
          if (got) {
            self->e_ = std::move(first.e);
            self->n_ = std::move(first.n);
            self->z_ = std::move(first.z);
            self->fs_ = first.fs;
            self->start_ = first.startEpoch;
            self->what_ =
                tr("%1 Hz after decimation, band %2 to %3 Hz: the first "
                   "block of the period read.")
                    .arg(first.fs, 0, 'g', 4)
                    .arg(self->source_().freqmin, 0, 'g', 3)
                    .arg(self->source_().freqmax, 0, 'g', 3);
            self->showComponent();
          } else {
            self->what_ = error.isEmpty()
                              ? tr("Nothing was read (stopped, or no data "
                                   "of the station in the period).")
                              : tr("⚠ Could not be read: %1").arg(error);
          }
          self->retranslate();
        },
        Qt::QueuedConnection);
  });
  connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  worker->start(QThread::LowestPriority);
}

} // namespace skg
