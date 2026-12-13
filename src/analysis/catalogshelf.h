// The catalogs the user has added: files downloaded from an agency (AFAD,
// Boğaziçi KOERI, or anything else loadEvents() reads) poured into one
// catalog per agency, kept in the application's data folder, so an analysis
// can run on them directly and a later download only adds what is new.
//
// Adding a file reads it, keeps of its events those the agency's catalog
// does not hold yet (see newEvents()), saves the previous catalog beside it as
// <id>.previous.csv and writes the merged catalog in the AFAD layout
// (writeAfadCsv), which every step reads. A small index (index.json) keeps
// the counts and spans, so listing the catalogs reads no events.
#pragma once

#include <QString>

#include <functional>
#include <optional>
#include <vector>

#include "analysis/events.h"

namespace skg::analysis {

struct ShelfEntry {
  QString id;   // "afad", "koeri", or "file_<name>" for another layout
  QString name; // "AFAD", "Boğaziçi (KOERI)", or the first file's name
  QString path; // the merged catalog (AFAD layout, UTC)
  int count = 0;
  double first = 0, last = 0; // UTC seconds of the oldest and newest event
  double minMag = 0, maxMag = 0;
};

struct ShelfAdded {
  ShelfEntry entry;  // the catalog after the addition
  int read = 0;      // readable events in the file
  int added = 0;     // new to the catalog
  int already = 0;   // the catalog held them already
  int blasts = 0;    // KOERI's suspected quarry blasts, left out
  double fileFirst = 0, fileLast = 0; // the file's span
  QString backup;    // the catalog before the addition; empty for a new one
};

// The catalog a file would be poured into, as far as the file tells.
struct ShelfTarget {
  QString id, name; // as ShelfEntry
  CatalogLayout layout = CatalogLayout::Other;
};

struct ShelfAddOptions {
  // The file's times are UTC plus this (an AFAD export saved in Turkey
  // time: 3); the shelf's catalogs are UTC. Without it the same earthquake
  // of a UTC file matches none here and is held twice, three hours apart.
  double utcOffsetHours = 0;
  // The catalog to add to ("afad", "koeri", or one of the file's own);
  // empty: CatalogShelf::targetFor(file).id.
  QString id;
};

class CatalogShelf {
public:
  // `dir` empty: defaultDir().
  explicit CatalogShelf(QString dir = QString());
  // <application data>/catalogs.
  static QString defaultDir();
  QString dir() const { return dir_; }

  // Oldest added first. Empty when nothing was added.
  std::vector<ShelfEntry> entries() const;
  std::optional<ShelfEntry> entry(const QString &id) const;

  // Adds `file` to the catalog of its agency. Throws std::runtime_error
  // (unreadable file, no events, a catalog that cannot be written). `stop`
  // returning true stops before anything is written; once the writing has
  // begun it is not asked again, so a call that returns has added the file.
  ShelfAdded add(const QString &file, const std::function<bool()> &stop = {},
                 const ShelfAddOptions &options = {}) const;

  // The catalog `file` belongs to, from its header and first rows: KOERI's
  // layout is KOERI's; the AFAD layout (every AFAD column) is AFAD's unless
  // its ids are KOERI's (a KOERI catalog this application saved, which it
  // writes in the AFAD layout); anything else is a catalog of its own. The
  // layout cannot tell every agency (the catalog download writes the AFAD
  // layout for any service), so a front end shows this as a suggestion the
  // user confirms. Throws when the file cannot be read.
  static ShelfTarget targetFor(const QString &file);
  // Takes a catalog off the shelf: its file, backup and index entry.
  bool remove(const QString &id, QString *error = nullptr) const;

  // The id and name a file's catalog has (from its header and name).
  static QString idFor(CatalogLayout layout, const QString &file);
  static QString nameFor(const QString &id, const QString &file);

private:
  QString indexPath() const;
  void writeIndex(const std::vector<ShelfEntry> &entries) const;

  QString dir_;
};

// The events of `incoming` that `held` (both oldest first) does not hold:
// the same id at a place within 20 km (KOERI's ids are the origin second,
// which two distant earthquakes can share), or a time within `seconds` and
// a place within `km`. An event listed twice in `incoming` is taken once.
std::vector<Event> newEvents(const std::vector<Event> &held,
                             const std::vector<Event> &incoming,
                             double seconds = 1.0, double km = 10.0);

} // namespace skg::analysis
