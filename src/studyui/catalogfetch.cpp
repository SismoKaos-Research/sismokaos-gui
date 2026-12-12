#include "studyui/catalogfetch.h"

#include <QComboBox>
#include <QDateEdit>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimeZone>
#include <QVBoxLayout>

#include "api/backend.h"
#include "api/casesservice.h"
#include "core/ui.h"
#include "jobs/job.h"
#include "study/store.h"

namespace skg {

using study::Study;

// ---- CatalogFetchDialog ----

CatalogFetchDialog::CatalogFetchDialog(const Study &study, QWidget *parent,
                                       bool forStudy)
    : QDialog(parent) {
  setWindowTitle(forStudy ? tr("Get the catalog for this study")
                          : tr("Download an earthquake catalog"));
  // What the cases need, as the service proposes it.
  const study::CatalogQuery q = api::CasesService::proposedFetchFor(study);

  note_ = new QLabel(
      (forStudy
           ? tr("Downloads the earthquakes around the cases of this study "
                "from an FDSN event service into the study folder, with a "
                "record of the request, and makes the file the study's "
                "catalog.")
           : tr("Downloads the earthquakes of a period and an area from an "
                "FDSN event service into a folder you choose next, with a "
                "record of the request, and reads the file here.")) +
          QStringLiteral("\n\n") +
      tr("How far down in magnitude a service goes differs. Outside the "
         "United States USGS lists mostly the larger earthquakes (roughly "
         "magnitude 4 and above), which is too few events for b-values; "
         "what the download holds is reported when it ends. AFAD's own "
         "catalog goes much lower, but its public web service only returns "
         "the latest 1000 earthquakes: export the period from AFAD's "
         "website (deprem.afad.gov.tr) and choose the file with “Use my own "
         "file…” instead."),
      this);
  note_->setObjectName(QStringLiteral("fieldLabel"));
  note_->setWordWrap(true);

  service_ = new QComboBox(this);
  service_->setObjectName(QStringLiteral("fetchService"));
  for (const study::EventService &s : study::eventServices())
    service_->addItem(s.name, s.id);
  service_->addItem(tr("Another FDSN event service…"), QString());
  url_ = new QLineEdit(this);
  url_->setObjectName(QStringLiteral("fetchUrl"));
  url_->setPlaceholderText(
      QStringLiteral("https://…/fdsnws/event/1/query"));
  from_ = new QDateEdit(q.from.date(), this);
  from_->setObjectName(QStringLiteral("fetchFrom"));
  to_ = new QDateEdit(q.to.date(), this);
  to_->setObjectName(QStringLiteral("fetchTo"));
  for (QDateEdit *d : {from_, to_}) {
    d->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    d->setCalendarPopup(true);
  }
  auto box = [this](double lo, double hi, double v, const QString &name) {
    auto *s = new QDoubleSpinBox(this);
    s->setObjectName(name);
    s->setRange(lo, hi);
    s->setDecimals(1);
    s->setSingleStep(0.5);
    s->setValue(v);
    s->setSuffix(QStringLiteral("°"));
    return s;
  };
  minLat_ = box(-90, 90, q.minLat, QStringLiteral("fetchMinLat"));
  maxLat_ = box(-90, 90, q.maxLat, QStringLiteral("fetchMaxLat"));
  minLon_ = box(-180, 180, q.minLon, QStringLiteral("fetchMinLon"));
  maxLon_ = box(-180, 180, q.maxLon, QStringLiteral("fetchMaxLon"));
  minMag_ = new QDoubleSpinBox(this);
  minMag_->setObjectName(QStringLiteral("fetchMinMag"));
  minMag_->setRange(0.0, 9.0);
  minMag_->setDecimals(1);
  minMag_->setSingleStep(0.5);
  minMag_->setValue(q.minMagnitude);
  minMag_->setPrefix(QStringLiteral("M ≥ "));

  auto *period = new QHBoxLayout;
  period->addWidget(from_);
  period->addWidget(new QLabel(QStringLiteral("–"), this));
  period->addWidget(to_);
  period->addStretch(1);
  auto *lat = new QHBoxLayout;
  lat->addWidget(minLat_);
  lat->addWidget(new QLabel(QStringLiteral("–"), this));
  lat->addWidget(maxLat_);
  lat->addStretch(1);
  auto *lon = new QHBoxLayout;
  lon->addWidget(minLon_);
  lon->addWidget(new QLabel(QStringLiteral("–"), this));
  lon->addWidget(maxLon_);
  lon->addStretch(1);
  auto *form = new QFormLayout;
  form->addRow(tr("Service"), service_);
  form->addRow(tr("Address"), url_);
  form->addRow(tr("Period (UTC)"), period);
  form->addRow(tr("Latitude"), lat);
  form->addRow(tr("Longitude"), lon);
  form->addRow(tr("Smallest magnitude"), minMag_);

  problem_ = new QLabel(this);
  problem_->setObjectName(QStringLiteral("caseWarning"));
  problem_->setWordWrap(true);
  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  ok_ = buttons->button(QDialogButtonBox::Ok);
  ok_->setText(tr("Download"));
  ui::setPrimary(ok_);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  auto *layout = new QVBoxLayout(this);
  layout->addWidget(note_);
  layout->addLayout(form);
  layout->addWidget(problem_);
  layout->addWidget(buttons);
  resize(640, 520);
  ui::polishPage(this);

  ui::setHelp(service_,
              tr("Where the earthquakes are asked from. USGS needs no "
                 "account and its data are in the public domain. Another "
                 "service can be given by its address; check its terms of "
                 "use first."));
  ui::setHelp(url_, tr("The query address of an FDSN event service "
                       "(…/fdsnws/event/1/query). It must answer in the FDSN "
                       "text format without an account."));
  ui::setHelp({from_, to_},
              tr("The period to download, in UTC. Proposed from the cases: "
                 "the earliest span start, minus the longest Indicators "
                 "window, to the last earthquake."));
  ui::setHelp({minLat_, maxLat_},
              tr("South and north edge of the area. Proposed from the "
                 "cases' zones with a margin."));
  ui::setHelp({minLon_, maxLon_},
              tr("West and east edge of the area. Proposed from the cases' "
                 "zones with a margin."));
  ui::setHelp(minMag_,
              tr("Earthquakes below this magnitude are not downloaded. A "
                 "low value gives the analyses more events; the service may "
                 "not have them. Default 1.0."));

  connect(service_, &QComboBox::currentIndexChanged, this,
          &CatalogFetchDialog::updateState);
  connect(url_, &QLineEdit::textChanged, this,
          &CatalogFetchDialog::updateState);
  for (QDateEdit *d : {from_, to_})
    connect(d, &QDateEdit::dateChanged, this,
            &CatalogFetchDialog::updateState);
  for (QDoubleSpinBox *s : {minLat_, maxLat_, minLon_, maxLon_})
    connect(s, &QDoubleSpinBox::valueChanged, this,
            &CatalogFetchDialog::updateState);
  updateState();
}

QString CatalogFetchDialog::serviceId() const {
  const QString id = service_->currentData().toString();
  return id.isEmpty() ? QStringLiteral("fdsn") : id;
}

study::CatalogQuery CatalogFetchDialog::query() const {
  study::CatalogQuery q;
  const QString id = service_->currentData().toString();
  if (id.isEmpty()) {
    q.serviceUrl = url_->text().trimmed();
  } else {
    for (const study::EventService &s : study::eventServices())
      if (s.id == id)
        q.serviceUrl = s.url;
  }
  q.from = QDateTime(from_->date(), QTime(0, 0), QTimeZone::UTC);
  q.to = QDateTime(to_->date(), QTime(0, 0), QTimeZone::UTC);
  q.minLat = minLat_->value();
  q.maxLat = maxLat_->value();
  q.minLon = minLon_->value();
  q.maxLon = maxLon_->value();
  q.minMagnitude = minMag_->value();
  return q;
}

void CatalogFetchDialog::updateState() {
  const bool custom = service_->currentData().toString().isEmpty();
  url_->setEnabled(custom);
  const QString why = api::CasesService::fetchProblem(query(), custom);
  problem_->setText(why.isEmpty() ? QString() : QStringLiteral("⚠ ") + why);
  ok_->setEnabled(why.isEmpty());
}

// ---- running a download ----

Job *startCatalogFetch(AppContext ctx, const study::CatalogQuery &query,
                       const QString &serviceId,
                       const std::function<void(bool, const QString &,
                                                const QString &)> &done,
                       HttpFactory http, const QString &outDir) {
  if (!ctx.api)
    return nullptr;
  if (outDir.isEmpty() && (!ctx.study || !ctx.study->isOpen()))
    return nullptr;
  api::Error e;
  Job *job = ctx.api->cases().fetchCatalog(query, serviceId, &e, http, outDir);
  if (!job || !done)
    return job;
  const quint64 id = job->id();
  auto *once = new QObject(job);
  QObject::connect(
      &ctx.api->cases(), &api::CasesService::catalogFetchEnded, once,
      [id, done, once](quint64 ended, bool ok, const QString &text,
                       const QString &path) {
        if (ended != id)
          return;
        done(ok, text, path);
        once->deleteLater();
      });
  return job;
}

} // namespace skg
