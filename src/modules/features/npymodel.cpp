#include "modules/features/npymodel.h"

#include <stdexcept>

#include "api/featuresservice.h"

namespace skg {

NpyModel::NpyModel(QObject *parent) : QAbstractTableModel(parent) {}

void NpyModel::clear() {
  beginResetModel();
  columns_.clear();
  rows_.clear();
  total_ = 0;
  endResetModel();
}

void NpyModel::loadNpy(const QString &path, int maxRows) {
  load(path, maxRows);
}

void NpyModel::loadCsv(const QString &path, int maxRows) {
  load(path, maxRows);
}

void NpyModel::load(const QString &path, int maxRows) {
  QStringList columns;
  QList<QStringList> rows;
  int total = 0;
  QString error;
  if (!api::FeaturesService::readTable(path, maxRows, &columns, &rows, &total,
                                       &error))
    throw std::runtime_error(error.toStdString());
  setTable(columns, rows, total);
}

void NpyModel::setTable(const QStringList &columns,
                        const QList<QStringList> &rows, int total) {
  beginResetModel();
  columns_ = columns;
  rows_ = rows;
  total_ = total;
  endResetModel();
}

int NpyModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : rows_.size();
}
int NpyModel::columnCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : columns_.size();
}

QVariant NpyModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || role != Qt::DisplayRole)
    return {};
  return rows_[index.row()].value(index.column());
}

QVariant NpyModel::headerData(int section, Qt::Orientation o, int role) const {
  if (role != Qt::DisplayRole)
    return {};
  if (o == Qt::Horizontal)
    return columns_.value(section);
  return section + 1;
}

} // namespace skg
