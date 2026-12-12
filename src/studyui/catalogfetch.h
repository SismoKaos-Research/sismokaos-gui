// Downloading an earthquake catalog from an FDSN event service: the dialog
// that asks for the period, the area, the smallest magnitude and the
// service, and the job that runs the request. With a study open the file
// goes into the study folder and becomes the study's catalog; without one
// it goes into a folder the caller names and the caller is told its path.
// The Catalog step and the Cases page both offer it.
#pragma once

#include <QDialog>

#include <functional>
#include <memory>

#include "core/module.h"
#include "study/catalogs.h"
#include "study/study.h"
#include "tdvms/http.h"

class QComboBox;
class QDateEdit;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace skg {

class Job;

// "Get the catalog": the period and the area the cases need, the smallest
// magnitude and the service. Accepting only returns the request; the caller
// runs it (startCatalogFetch). `forStudy` false: the texts speak of a folder
// of the user's choice, not of the study (pass a default Study).
class CatalogFetchDialog : public QDialog {
  Q_OBJECT
public:
  CatalogFetchDialog(const study::Study &study, QWidget *parent = nullptr,
                     bool forStudy = true);
  study::CatalogQuery query() const;
  QString serviceId() const;

private:
  void updateState();

  QComboBox *service_;
  QLineEdit *url_;
  QDateEdit *from_, *to_;
  QDoubleSpinBox *minLat_, *maxLat_, *minLon_, *maxLon_, *minMag_;
  QLabel *note_, *problem_;
  QPushButton *ok_;
};

// Runs the request as a job with progress and Stop. With `outDir` empty a
// study must be open: the file goes into its folder and, when the download
// ends well, becomes its catalog (times in UTC). With `outDir` the file goes
// there and no study is touched. `done` is called on the GUI thread with
// what to tell the user, whether it worked, and the file written (empty
// when none was).
using HttpFactory = std::function<std::unique_ptr<tdvms::Http>()>;
Job *startCatalogFetch(
    AppContext ctx, const study::CatalogQuery &query, const QString &serviceId,
    const std::function<void(bool ok, const QString &text,
                             const QString &path)> &done = {},
    HttpFactory http = {}, const QString &outDir = {});

} // namespace skg
