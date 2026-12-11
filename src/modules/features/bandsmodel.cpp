#include "modules/features/bandsmodel.h"

#include <QVariant>

#include <algorithm>

#include "api/featuresservice.h"

namespace skg {

BandsModel::BandsModel(api::FeaturesService *service, QObject *parent)
    : QAbstractTableModel(parent), service_(service) {}

namespace {
bool same(const fx::Band &a, const fx::Band &b) {
  return a.name == b.name && a.freqmin == b.freqmin && a.freqmax == b.freqmax &&
         a.fs == b.fs && a.winSec == b.winSec && a.stepSec == b.stepSec &&
         a.staSec == b.staSec && a.ltaSec == b.ltaSec &&
         a.spectralSplitHz == b.spectralSplitHz;
}
} // namespace

void BandsModel::setBands(const QList<fx::Band> &bands) {
  if (bands.size() == bands_.size() &&
      std::equal(bands.begin(), bands.end(), bands_.begin(), same))
    return;
  beginResetModel();
  bands_ = bands;
  endResetModel();
}

int BandsModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : bands_.size();
}
int BandsModel::columnCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : ColumnCount;
}

QVariant BandsModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::EditRole))
    return {};
  const fx::Band &b = bands_[index.row()];
  switch (index.column()) {
  case Name:
    return role == Qt::DisplayRole && b.name.isEmpty() ? b.label() : b.name;
  case FreqMin:
    return b.freqmin;
  case FreqMax:
    return b.freqmax;
  case Fs:
    return b.fs;
  case WinSec:
    return b.winSec;
  case StepSec:
    return b.stepSec;
  case StaSec:
    return b.staSec;
  case LtaSec:
    return b.ltaSec;
  case SplitHz:
    if (b.spectralSplitHz)
      return *b.spectralSplitHz;
    return role == Qt::DisplayRole ? QVariant(tr("default")) : QVariant();
  }
  return {};
}

bool BandsModel::setData(const QModelIndex &index, const QVariant &value,
                         int role) {
  if (!index.isValid() || role != Qt::EditRole)
    return false;
  fx::Band &b = bands_[index.row()];
  bool ok = true;
  switch (index.column()) {
  case Name:
    b.name = value.toString().trimmed();
    break;
  case FreqMin:
    b.freqmin = value.toDouble(&ok);
    break;
  case FreqMax:
    b.freqmax = value.toDouble(&ok);
    break;
  case Fs:
    b.fs = value.toDouble(&ok);
    break;
  case WinSec:
    b.winSec = value.toInt(&ok);
    break;
  case StepSec:
    b.stepSec = value.toInt(&ok);
    break;
  case StaSec:
    b.staSec = value.toDouble(&ok);
    break;
  case LtaSec:
    b.ltaSec = value.toInt(&ok);
    break;
  case SplitHz: {
    const QString s = value.toString().trimmed();
    if (s.isEmpty())
      b.spectralSplitHz.reset();
    else {
      const double v = s.toDouble(&ok);
      if (ok)
        b.spectralSplitHz = v;
    }
    break;
  }
  }
  if (!ok)
    return false;
  emit dataChanged(index, index, {Qt::DisplayRole, Qt::EditRole});
  // The band is the service's: it keeps the change.
  api::Error e;
  service_->setBand(index.row(), b, &e);
  return true;
}

QVariant BandsModel::headerData(int section, Qt::Orientation o,
                                int role) const {
  if (o != Qt::Horizontal || role != Qt::DisplayRole)
    return {};
  switch (section) {
  case Name:
    return tr("Band");
  case FreqMin:
    return tr("f min (Hz)");
  case FreqMax:
    return tr("f max (Hz)");
  case Fs:
    return tr("fs (Hz)");
  case WinSec:
    return tr("Window (s)");
  case StepSec:
    return tr("Step (s)");
  case StaSec:
    return tr("STA (s)");
  case LtaSec:
    return tr("LTA (s)");
  case SplitHz:
    return tr("Split (Hz)");
  }
  return {};
}

Qt::ItemFlags BandsModel::flags(const QModelIndex &index) const {
  return QAbstractTableModel::flags(index) | Qt::ItemIsEditable;
}

} // namespace skg
