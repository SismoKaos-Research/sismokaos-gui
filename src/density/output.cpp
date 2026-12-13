// The outputs of a density run, compatible with SYAS: the grids as NumPy
// .npy files (what np.save(grid_z) writes into maps_data/NNN.npy), the
// window summary and the fullest cells as CSV (UTF-8, '.' decimals).
#include "density/density.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QString>
#include <QStringList>
#include <QtEndian>

#include <cstring>

namespace skg::density {

namespace {

struct Text {
  Q_DECLARE_TR_FUNCTIONS(skg::density::DensityText)
};

void setError(QString *error, const QString &text) {
  if (error)
    *error = text;
}

bool save(const QString &path, const QByteArray &bytes, QString *error) {
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() ||
      !f.commit()) {
    setError(error, Text::tr("Cannot write %1: %2")
                        .arg(QDir::toNativeSeparators(path), f.errorString()));
    return false;
  }
  return true;
}

QString csvField(const QString &s) {
  if (!s.contains(QLatin1Char(',')) && !s.contains(QLatin1Char('"')) &&
      !s.contains(QLatin1Char('\n')) && !s.contains(QLatin1Char('\r')))
    return s;
  QString q = s;
  q.replace(QLatin1String("\""), QLatin1String("\"\""));
  return QLatin1Char('"') + q + QLatin1Char('"');
}

QString number(double v) { return QString::number(v, 'g', 12); }

QString statusName(Window::Status s) {
  switch (s) {
  case Window::Status::Ok:
    return QStringLiteral("ok");
  case Window::Status::TooFew:
    return QStringLiteral("too_few");
  case Window::Status::Failed:
    return QStringLiteral("failed");
  }
  return {};
}

QString npyName(int number) {
  return QStringLiteral("%1.npy").arg(number, 3, 10, QLatin1Char('0'));
}

} // namespace

bool writeNpy(const QString &path, const std::vector<double> &grid, int rows,
              int cols, QString *error) {
  if (rows < 0 || cols < 0 || size_t(rows) * size_t(cols) != grid.size()) {
    setError(error, Text::tr("The grid is not %1 x %2.").arg(rows).arg(cols));
    return false;
  }
  // NPY 1.0, as numpy.save writes it: the header dict padded with spaces and
  // a newline so that the data starts on a multiple of 64 bytes.
  QByteArray dict = QStringLiteral("{'descr': '<f8', 'fortran_order': False, "
                                   "'shape': (%1, %2), }")
                        .arg(rows)
                        .arg(cols)
                        .toLatin1();
  const int hlen = int(dict.size()) + 1;
  const int pad = 64 - ((6 + 2 + 2 + hlen) % 64);
  dict += QByteArray(pad, ' ');
  dict += '\n';
  QByteArray out("\x93NUMPY\x01\x00", 8);
  char len[2];
  qToLittleEndian<quint16>(quint16(dict.size()), len);
  out.append(len, 2);
  out += dict;
  const qsizetype start = out.size();
  out.resize(start + qsizetype(grid.size() * 8));
  char *p = out.data() + start;
  for (double d : grid) {
    quint64 bits;
    std::memcpy(&bits, &d, 8);
    qToLittleEndian<quint64>(bits, p);
    p += 8;
  }
  return save(path, out, error);
}

bool readNpy(const QString &path, std::vector<double> *grid, int *rows,
             int *cols, QString *error) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    setError(error, Text::tr("Cannot read %1: %2")
                        .arg(QDir::toNativeSeparators(path), f.errorString()));
    return false;
  }
  const QByteArray b = f.readAll();
  const QString bad =
      Text::tr("%1 is not a 2-D float NumPy file.")
          .arg(QDir::toNativeSeparators(path));
  if (b.size() < 10 || !b.startsWith(QByteArray("\x93NUMPY", 6))) {
    setError(error, bad);
    return false;
  }
  const int major = quint8(b[6]);
  qsizetype hlen = 0, at = 0;
  if (major == 1) {
    hlen = qFromLittleEndian<quint16>(b.constData() + 8);
    at = 10;
  } else if ((major == 2 || major == 3) && b.size() >= 12) {
    hlen = qsizetype(qFromLittleEndian<quint32>(b.constData() + 8));
    at = 12;
  } else {
    setError(error, bad);
    return false;
  }
  if (at + hlen > b.size()) {
    setError(error, bad);
    return false;
  }
  const QString header = QString::fromLatin1(b.mid(at, hlen));
  static const QRegularExpression reDescr(
      QStringLiteral("'descr'\\s*:\\s*'([<|=]?)(f[48])'"));
  static const QRegularExpression reOrder(
      QStringLiteral("'fortran_order'\\s*:\\s*(True|False)"));
  static const QRegularExpression reShape(
      QStringLiteral("'shape'\\s*:\\s*\\(\\s*(\\d+)\\s*,\\s*(\\d+)\\s*,?\\s*\\)"));
  const auto md = reDescr.match(header), mo = reOrder.match(header),
             ms = reShape.match(header);
  if (!md.hasMatch() || !mo.hasMatch() || !ms.hasMatch()) {
    setError(error, bad);
    return false;
  }
  const bool f8 = md.captured(2) == QLatin1String("f8");
  const bool fortran = mo.captured(1) == QLatin1String("True");
  const qint64 r = ms.captured(1).toLongLong(), c = ms.captured(2).toLongLong();
  const qint64 size = f8 ? 8 : 4;
  if (r < 0 || c < 0 || r > (1 << 20) || c > (1 << 20) ||
      b.size() - (at + hlen) < r * c * size) {
    setError(error, bad);
    return false;
  }
  grid->assign(size_t(r * c), 0.0);
  const char *p = b.constData() + at + hlen;
  for (qint64 k = 0; k < r * c; ++k) {
    double v;
    if (f8) {
      const quint64 bits = qFromLittleEndian<quint64>(p + k * 8);
      std::memcpy(&v, &bits, 8);
    } else {
      const quint32 bits = qFromLittleEndian<quint32>(p + k * 4);
      float fv;
      std::memcpy(&fv, &bits, 4);
      v = fv;
    }
    // Fortran order stores columns first.
    const qint64 i = fortran ? (k % r) * c + k / r : k;
    (*grid)[size_t(i)] = v;
  }
  *rows = int(r);
  *cols = int(c);
  return true;
}

bool writeSummary(const QString &path, const Result &r, QString *error) {
  QString s = QStringLiteral(
      "window,start,end,events,filled_cells,cell_max,status,scale_top,error\n");
  for (const Window &w : r.windows) {
    QStringList f;
    f << QString::number(w.number) << w.start.toString(Qt::ISODate)
      << w.end.toString(Qt::ISODate) << QString::number(w.events)
      << QString::number(w.filledCells) << QString::number(w.cellMax)
      << statusName(w.status) << number(r.scaleTop(w)) << csvField(w.error);
    s += f.join(QLatin1Char(',')) + QLatin1Char('\n');
  }
  return save(path, s.toUtf8(), error);
}

bool writeHotspots(const QString &path, const Result &r, QString *error) {
  QString s = QStringLiteral("window,rank,lat,lon,count\n");
  for (const Window &w : r.windows)
    for (size_t k = 0; k < w.hotspots.size(); ++k) {
      const Hotspot &h = w.hotspots[k];
      s += QStringLiteral("%1,%2,%3,%4,%5\n")
               .arg(w.number)
               .arg(qsizetype(k) + 1)
               .arg(number(h.lat), number(h.lon))
               .arg(h.count);
    }
  return save(path, s.toUtf8(), error);
}

bool writeAll(const QString &dir, const Result &r, QStringList *written,
              QString *error) {
  const QDir d(dir);
  if (!d.mkpath(QStringLiteral("maps_data"))) {
    setError(error, Text::tr("Cannot make the folder %1.")
                        .arg(QDir::toNativeSeparators(
                            d.filePath(QStringLiteral("maps_data")))));
    return false;
  }
  QStringList files;
  for (const Window &w : r.windows) {
    if (w.status != Window::Status::Ok)
      continue;
    const QString p =
        d.filePath(QStringLiteral("maps_data/") + npyName(w.number));
    if (!writeNpy(p, w.grid, kN, kN, error))
      return false;
    files << p;
  }
  const QString summary = d.filePath(QStringLiteral("windows.csv"));
  if (!writeSummary(summary, r, error))
    return false;
  files << summary;
  const QString hot = d.filePath(QStringLiteral("hotspots.csv"));
  if (!writeHotspots(hot, r, error))
    return false;
  files << hot;
  if (written)
    *written = files;
  return true;
}

} // namespace skg::density
