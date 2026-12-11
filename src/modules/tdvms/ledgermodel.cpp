#include "modules/tdvms/ledgermodel.h"

#include "api/tdvmsservice.h"

#include <QBrush>
#include <QColor>
#include <QVariant>

namespace skg {

LedgerModel::LedgerModel(QObject *parent) : QAbstractTableModel(parent) {}

void LedgerModel::setLedgerPath(const QString &path) {
  path_ = path;
  reload();
}

void LedgerModel::reload() {
  beginResetModel();
  rows_ = api::TdvmsService::chunks(path_);
  endResetModel();
}

int LedgerModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : rows_.size();
}

int LedgerModel::columnCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : ColumnCount;
}

QString LedgerModel::idAt(int row) const {
  return rows_.value(row).value(QStringLiteral("id")).toString();
}

static QString shortStamp(const QString &iso) {
  return iso.isEmpty() ? QString() : iso.left(16).replace('T', ' ');
}

QVariant LedgerModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() >= rows_.size())
    return {};
  const QJsonObject &r = rows_[index.row()];
  const auto str = [&r](const char *key) {
    return r.value(QLatin1String(key)).toString();
  };
  if (role == Qt::DisplayRole) {
    switch (index.column()) {
    case Station:
      return str("station");
    case Start:
      return shortStamp(str("start"));
    case End:
      return shortStamp(str("end"));
    case State:
      return str("state");
    case Email:
      // Which slot holds the request; the person's address stays off screen
      // (the service masks it).
      return str("slot");
    case Attempts:
      return r.value(QLatin1String("attempts")).toInt();
    case Bytes: {
      const qint64 b = qint64(r.value(QLatin1String("bytes")).toDouble());
      return b ? QStringLiteral("%1 MB").arg(b / 1e6, 0, 'f', 1) : QString();
    }
    case Note:
      return str("note");
    case Submitted:
      return shortStamp(str("submittedAt"));
    case Fetched:
      return shortStamp(str("fetchedAt"));
    }
  }
  if (role == Qt::ForegroundRole && index.column() == State) {
    const QString s = str("state");
    if (s == QLatin1String("fetched"))
      return QBrush(QColor(0x2e, 0x8b, 0x57));
    if (s == QLatin1String("failed"))
      return QBrush(QColor(0xc0, 0x39, 0x2b));
    if (s == QLatin1String("nodata") || s == QLatin1String("retired"))
      return QBrush(QColor(0x80, 0x80, 0x80));
    if (s == QLatin1String("submitted") || s == QLatin1String("claimed"))
      return QBrush(QColor(0x1f, 0x6f, 0xb5));
  }
  if (role == Qt::ToolTipRole)
    return str("note");
  return {};
}

QVariant LedgerModel::headerData(int section, Qt::Orientation o,
                                 int role) const {
  if (o != Qt::Horizontal || role != Qt::DisplayRole)
    return {};
  switch (section) {
  case Station:
    return tr("Station");
  case Start:
    return tr("Start");
  case End:
    return tr("End");
  case State:
    return tr("State");
  case Email:
    return tr("Slot");
  case Attempts:
    return tr("Tries");
  case Bytes:
    return tr("Size");
  case Note:
    return tr("Note");
  case Submitted:
    return tr("Submitted");
  case Fetched:
    return tr("Fetched");
  }
  return {};
}

} // namespace skg
