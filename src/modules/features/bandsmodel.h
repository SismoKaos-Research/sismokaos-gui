// The band list of the feature-extraction config the Features steps edit,
// as an editable table: a view over FeaturesService's bands, whose edits go
// to the service.
#pragma once

#include <QAbstractTableModel>
#include <QList>
#include <QVariant>

#include "fx/config.h"

namespace skg {

namespace api {
class FeaturesService;
}

class BandsModel : public QAbstractTableModel {
  Q_OBJECT
public:
  enum Column {
    Name,
    FreqMin,
    FreqMax,
    Fs,
    WinSec,
    StepSec,
    StaSec,
    LtaSec,
    SplitHz,
    ColumnCount
  };

  explicit BandsModel(api::FeaturesService *service, QObject *parent = nullptr);

  QList<fx::Band> bands() const { return bands_; }
  // Shows these bands (the service's); nothing happens when they are the
  // ones shown.
  void setBands(const QList<fx::Band> &bands);

  int rowCount(const QModelIndex &parent = {}) const override;
  int columnCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  bool setData(const QModelIndex &index, const QVariant &value,
               int role) override;
  QVariant headerData(int section, Qt::Orientation o, int role) const override;
  Qt::ItemFlags flags(const QModelIndex &index) const override;

private:
  api::FeaturesService *service_;
  QList<fx::Band> bands_;
};

} // namespace skg
