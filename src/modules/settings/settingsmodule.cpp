#include "modules/settings/settingsmodule.h"

#include "core/defaults.h"
#include "core/ui.h"

#include "core/theme.h"

#include "api/backend.h"
#include "api/settingsservice.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include "core/i18n.h"
#include "studyui/geomap.h"
#include "study/waveindex.h"

namespace skg {

namespace {

// One group box per tool: where it is configured, where the settings
// service finds it, and the version it gave.
class ToolBox : public QGroupBox {
  Q_DECLARE_TR_FUNCTIONS(skg::ToolBox)
public:
  ToolBox(api::SettingsService *service, const QJsonObject &tool,
          QWidget *parent)
      : QGroupBox(parent), service_(service),
        id_(tool.value(QStringLiteral("id")).toString()),
        name_(tool.value(QStringLiteral("displayName")).toString()) {
    exe_ = new QLineEdit(this);
    exe_->setText(tool.value(QStringLiteral("executable")).toString());
    exeBrowse_ = new QPushButton(this);
    dir_ = new QLineEdit(this);
    dir_->setText(tool.value(QStringLiteral("projectDir")).toString());
    dirBrowse_ = new QPushButton(this);
    probe_ = new QPushButton(this);
    status_ = new QLabel(this);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    status_->setWordWrap(true);
    home_ = new QLabel(this);
    home_->setText(QStringLiteral("<a href=\"%1\">%1</a>")
                       .arg(tool.value(QStringLiteral("homepage")).toString()));
    home_->setOpenExternalLinks(true);

    auto *exeRow = new QHBoxLayout;
    exeRow->addWidget(exe_, 1);
    exeRow->addWidget(exeBrowse_);
    auto *dirRow = new QHBoxLayout;
    dirRow->addWidget(dir_, 1);
    dirRow->addWidget(dirBrowse_);
    auto *statusRow = new QHBoxLayout;
    statusRow->addWidget(status_, 1);
    statusRow->addWidget(probe_);

    exeLabel_ = new QLabel(this);
    dirLabel_ = new QLabel(this);
    statusLabel_ = new QLabel(this);
    auto *form = new QFormLayout(this);
    form->addRow(QString(), home_);
    form->addRow(exeLabel_, exeRow);
    form->addRow(dirLabel_, dirRow);
    form->addRow(statusLabel_, statusRow);

    connect(exe_, &QLineEdit::editingFinished, this, [this] {
      service_->setTool(id_, exe_->text(), std::nullopt, nullptr);
    });
    connect(dir_, &QLineEdit::editingFinished, this, [this] {
      service_->setTool(id_, std::nullopt, dir_->text(), nullptr);
    });
    connect(exeBrowse_, &QPushButton::clicked, this, [this] {
      const QString f = QFileDialog::getOpenFileName(
          this, tr("Executable of %1").arg(id_), exe_->text());
      if (!f.isEmpty()) {
        exe_->setText(f);
        service_->setTool(id_, f, std::nullopt, nullptr);
      }
    });
    connect(dirBrowse_, &QPushButton::clicked, this, [this] {
      const QString d = QFileDialog::getExistingDirectory(
          this, tr("Project directory of %1").arg(id_), dir_->text());
      if (!d.isEmpty()) {
        dir_->setText(d);
        service_->setTool(id_, std::nullopt, d, nullptr);
      }
    });
    connect(probe_, &QPushButton::clicked, this, [this] {
      probe_->setEnabled(false);
      status_->setText(tr("asking %1 for its version...").arg(id_));
      service_->probeTool(id_, nullptr);
      probe_->setEnabled(true);
      refresh();
    });
    connect(service_, &api::SettingsService::toolChanged, this,
            [this](const QString &id) {
              if (id == id_)
                refresh();
            });
    retranslate();
    refresh();
  }

protected:
  void changeEvent(QEvent *e) override {
    if (e->type() == QEvent::LanguageChange) {
      retranslate();
      refresh();
    }
    QGroupBox::changeEvent(e);
  }

private:
  void retranslate() {
    setTitle(id_ + QStringLiteral("  -  ") + name_);
    exeBrowse_->setText(QStringLiteral("…"));
    dirBrowse_->setText(QStringLiteral("…"));
    probe_->setText(tr("Check"));
    exe_->setPlaceholderText(tr("executable (optional; found on PATH or in "
                                "the project's .venv otherwise)"));
    dir_->setPlaceholderText(
        tr("project directory (the checkout with pyproject.toml)"));
    exeLabel_->setText(tr("Executable"));
    dirLabel_->setText(tr("Project"));
    statusLabel_->setText(tr("Status"));
    ui::setHelp({exe_, exeBrowse_},
                tr("Optional: the tool's command-line executable, for "
                   "running the original tool beside the application. "
                   "Empty looks on the PATH and in the project's .venv. "
                   "Nothing in the other pages needs it."));
    ui::setHelp({dir_, dirBrowse_},
                tr("Optional: the tool's project directory, a checkout "
                   "with its pyproject.toml. Its .venv is searched for the "
                   "executable."));
    probe_->setToolTip(ui::helpText(
        tr("Asks the tool for its version to see whether it can be "
           "run.")));
  }

  void refresh() {
    const QJsonObject st = service_->tool(id_);
    const auto text_ = [&st](const char *key) {
      return st.value(QLatin1String(key)).toString();
    };
    const bool found = st.value(QStringLiteral("found")).toBool();
    QString text;
    if (!found) {
      text = QStringLiteral("<b>%1</b>").arg(text_("sourceText"));
      if (!text_("executable").isEmpty())
        text += QStringLiteral("<br>") +
                tr("the configured path is not an executable file");
    } else {
      text = QStringLiteral("<b>%1</b>: %2")
                 .arg(text_("sourceText"), text_("program"));
      const QStringList prefix =
          api::stringsFromJson(st.value(QStringLiteral("prefixArgs")));
      if (!prefix.isEmpty())
        text += ' ' + prefix.join(' ');
      if (!text_("version").isEmpty())
        text += QStringLiteral("<br>") + text_("version").toHtmlEscaped();
    }
    status_->setText(text);
    probe_->setEnabled(found);
  }

  api::SettingsService *service_;
  QString id_;
  QString name_;
  QLabel *exeLabel_;
  QLabel *dirLabel_;
  QLabel *statusLabel_;
  QLineEdit *exe_;
  QPushButton *exeBrowse_;
  QLineEdit *dir_;
  QPushButton *dirBrowse_;
  QPushButton *probe_;
  QLabel *status_;
  QLabel *home_;
};

class SettingsWidget : public QWidget {
  // Without this the texts would be looked up as QWidget's and stay English.
  Q_DECLARE_TR_FUNCTIONS(skg::SettingsWidget)
public:
  SettingsWidget(AppContext &ctx, Theme *theme, QWidget *parent)
      : QWidget(parent), theme_(theme), service_(&ctx.api->settings()),
        settings_(ctx.settings) {
    lang_ = new QComboBox(this);
    for (const QString &code : I18n::available())
      lang_->addItem(QLocale(code).nativeLanguageName(), code);
    lang_->setCurrentIndex(lang_->findData(service_->language()));
    connect(lang_, &QComboBox::currentIndexChanged, this, [this](int i) {
      if (i >= 0)
        service_->setLanguage(lang_->itemData(i).toString(), nullptr);
    });

    langBox_ = new QGroupBox(this);
    auto *langLayout = new QHBoxLayout(langBox_);
    langLabel_ = new QLabel(langBox_);
    langLayout->addWidget(langLabel_);
    langLayout->addWidget(lang_, 1);
    themeLabel_ = new QLabel(langBox_);
    themeCombo_ = new QComboBox(this);
    // The service keeps the look's name; the window's theme applies it.
    for (Theme::Mode m :
         {Theme::Mode::System, Theme::Mode::Light, Theme::Mode::Dark})
      themeCombo_->addItem(QString(), int(m));
    themeCombo_->setCurrentIndex(themeCombo_->findData(int(theme_->mode())));
    connect(themeCombo_, &QComboBox::currentIndexChanged, this, [this](int i) {
      if (i >= 0)
        change(&api::SettingsPatch::look,
               api::SettingsService::looks().value(
                   themeCombo_->itemData(i).toInt()));
    });
    connect(service_, &api::SettingsService::lookChanged, this,
            [this](const QString &look) {
              theme_->setMode(Theme::Mode(std::max(
                  0, int(api::SettingsService::looks().indexOf(look)))));
            });
    connect(theme_, &Theme::changed, this, [this] {
      const QSignalBlocker block(themeCombo_);
      themeCombo_->setCurrentIndex(themeCombo_->findData(int(theme_->mode())));
    });
    connect(service_, &api::SettingsService::languageChanged, this,
            [this](const QString &code) {
              const QSignalBlocker block(lang_);
              lang_->setCurrentIndex(lang_->findData(code));
            });
    langLayout->addSpacing(16);
    langLayout->addWidget(themeLabel_);
    langLayout->addWidget(themeCombo_, 1);

    // Scanning waveform folders: how many files at once, and the results
    // kept between studies.
    scanBox_ = new QGroupBox(this);
    workersLabel_ = new QLabel(scanBox_);
    workers_ = new QSpinBox(scanBox_);
    workers_->setObjectName(QStringLiteral("scanWorkers"));
    workers_->setRange(0, api::SettingsService::kScanWorkersMax);
    workers_->setValue(service_->scanWorkers());
    connect(workers_, &QSpinBox::valueChanged, this,
            [this](int n) { change(&api::SettingsPatch::scanWorkers, n); });
    cacheLabel_ = new QLabel(scanBox_);
    cacheLabel_->setObjectName(QStringLiteral("scanCacheUsage"));
    cacheLabel_->setWordWrap(true);
    clearCache_ = new QPushButton(scanBox_);
    clearCache_->setObjectName(QStringLiteral("clearScanCache"));
    connect(clearCache_, &QPushButton::clicked, this, [this] {
      if (service_->scanCache().kept)
        cacheProblem_ = !service_->clearScanCache();
      showCacheUsage();
    });
    auto *scanLayout = new QHBoxLayout(scanBox_);
    scanLayout->addWidget(workersLabel_);
    scanLayout->addWidget(workers_);
    scanLayout->addSpacing(16);
    scanLayout->addWidget(cacheLabel_, 1);
    scanLayout->addWidget(clearCache_);

    // Study runs: how many cells of the Runs page run at the same time.
    runsBox_ = new QGroupBox(this);
    atOnceLabel_ = new QLabel(runsBox_);
    atOnce_ = new QSpinBox(runsBox_);
    atOnce_->setObjectName(QStringLiteral("runsAtOnce"));
    atOnce_->setRange(api::SettingsService::kAtOnceMin,
                      api::SettingsService::kAtOnceMax);
    atOnce_->setValue(service_->runsAtOnce());
    connect(atOnce_, &QSpinBox::valueChanged, this,
            [this](int n) { change(&api::SettingsPatch::runsAtOnce, n); });
    auto *runsLayout = new QHBoxLayout(runsBox_);
    runsLayout->addWidget(atOnceLabel_);
    runsLayout->addWidget(atOnce_);
    runsLayout->addStretch(1);
    // Long jobs: being told when they end, and keeping the computer awake.
    jobsBox_ = new QGroupBox(this);
    notify_ = new QCheckBox(jobsBox_);
    notify_->setObjectName(QStringLiteral("notifyJobs"));
    notify_->setChecked(service_->notify());
    notifyAfter_ = new QSpinBox(jobsBox_);
    notifyAfter_->setObjectName(QStringLiteral("notifyAfter"));
    notifyAfter_->setRange(0, api::SettingsService::kNotifyAfterMax);
    notifyAfter_->setSingleStep(30);
    notifyAfter_->setValue(service_->notifyAfter());
    notifyAfter_->setEnabled(notify_->isChecked());
    notifyAfterLabel_ = new QLabel(jobsBox_);
    notifyAfterLabel_->setBuddy(notifyAfter_);
    keepAwake_ = new QCheckBox(jobsBox_);
    keepAwake_->setObjectName(QStringLiteral("keepAwake"));
    keepAwake_->setChecked(service_->keepAwake());
    connect(notify_, &QCheckBox::toggled, this, [this](bool on) {
      change(&api::SettingsPatch::notify, on);
      notifyAfter_->setEnabled(on);
    });
    connect(notifyAfter_, &QSpinBox::valueChanged, this,
            [this](int s) { change(&api::SettingsPatch::notifyAfter, s); });
    connect(keepAwake_, &QCheckBox::toggled, this,
            [this](bool on) { change(&api::SettingsPatch::keepAwake, on); });
    auto *jobsLayout = new QHBoxLayout(jobsBox_);
    jobsLayout->addWidget(notify_);
    jobsLayout->addWidget(notifyAfterLabel_);
    jobsLayout->addWidget(notifyAfter_);
    jobsLayout->addSpacing(16);
    jobsLayout->addWidget(keepAwake_);
    jobsLayout->addStretch(1);

    // The Map page's fault layer: the user's own copy of the MTA map.
    mapBox_ = new QGroupBox(this);
    mtaLabel_ = new QLabel(mapBox_);
    mta_ = new QLineEdit(mapBox_);
    mta_->setObjectName(QStringLiteral("mtaFaultsFile"));
    mta_->setClearButtonEnabled(true);
    mta_->setText(service_->mtaFaultsFile());
    mtaBrowse_ = new QPushButton(QStringLiteral("…"), mapBox_);
    mtaBrowse_->setObjectName(QStringLiteral("mtaFaultsBrowse"));
    mtaStatus_ = new QLabel(mapBox_);
    mtaStatus_->setObjectName(QStringLiteral("mtaFaultsStatus"));
    mtaStatus_->setWordWrap(true);
    mtaStatus_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    connect(mta_, &QLineEdit::editingFinished, this,
            [this] { setMtaFile(mta_->text()); });
    connect(mtaBrowse_, &QPushButton::clicked, this, [this] {
      const QString path = ui::pickFile(
          this, settings_, QStringLiteral("settings/mtaFaults"),
          tr("MTA Active Fault Map (GeoJSON)"),
          tr("GeoJSON (*.geojson *.json);;All files (*)"));
      if (!path.isEmpty())
        setMtaFile(path);
    });
    auto *mapLayout = new QVBoxLayout(mapBox_);
    auto *mtaRow = new QHBoxLayout;
    mtaRow->addWidget(mtaLabel_);
    mtaRow->addWidget(mta_, 1);
    mtaRow->addWidget(mtaBrowse_);
    mtaLabel_->setBuddy(mta_);
    mapLayout->addLayout(mtaRow);
    mapLayout->addWidget(mtaStatus_);

    // Where the original command-line tools are: nothing in the other pages
    // needs it, so it stays folded away.
    advancedToggle_ = new QToolButton(this);
    advancedToggle_->setObjectName(QStringLiteral("advancedToggle"));
    advancedToggle_->setCheckable(true);
    advancedToggle_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    advancedToggle_->setArrowType(Qt::RightArrow);
    advancedToggle_->setAutoRaise(true);
    advanced_ = new QWidget(this);
    advanced_->setObjectName(QStringLiteral("advancedSettings"));
    auto *advancedLayout = new QVBoxLayout(advanced_);
    advancedLayout->setContentsMargins(0, 0, 0, 0);
    for (const QJsonValue &tool : service_->toolList())
      advancedLayout->addWidget(
          new ToolBox(service_, tool.toObject(), advanced_));
    advanced_->setVisible(false);
    connect(advancedToggle_, &QToolButton::toggled, this, [this](bool on) {
      advanced_->setVisible(on);
      advancedToggle_->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
    });

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(langBox_);
    layout->addWidget(runsBox_);
    layout->addWidget(jobsBox_);
    layout->addWidget(scanBox_);
    layout->addWidget(mapBox_);
    layout->addWidget(advancedToggle_);
    layout->addWidget(advanced_);
    layout->addStretch(1);
    retranslate();
  }

protected:
  void changeEvent(QEvent *e) override {
    if (e->type() == QEvent::LanguageChange)
      retranslate();
    QWidget::changeEvent(e);
  }
  // The cache grows while scans run on other pages.
  void showEvent(QShowEvent *e) override {
    showCacheUsage();
    showMtaStatus();
    QWidget::showEvent(e);
  }

private:
  // One setting changed through the service.
  template <typename T, typename V>
  void change(std::optional<T> api::SettingsPatch::*field, const V &value) {
    api::SettingsPatch patch;
    patch.*field = value;
    service_->set(patch, nullptr);
  }

  void showCacheUsage() {
    const api::SettingsScanCache u = service_->scanCache();
    const QString dir = u.dir;
    clearCache_->setEnabled(u.kept);
    if (!u.kept) {
      cacheLabel_->setText(tr("Scan results are not kept between studies in "
                              "this session."));
      return;
    }
    QString text =
        tr("Scan results kept for %n waveform file(s)", nullptr, int(u.files)) +
        QStringLiteral(" · ") +
        tr("%1 MB").arg(double(u.bytes) / 1048576.0, 0, 'f', 1);
    if (cacheProblem_)
      text = tr("⚠ Some of it could not be removed.") + QLatin1Char(' ') + text;
    cacheLabel_->setText(text);
    // Where they are is for the curious: a long path would widen the page.
    cacheLabel_->setToolTip(ui::helpText(
        cacheHelp() + QLatin1Char(' ') +
        tr("The results are in %1.").arg(QDir::toNativeSeparators(dir))));
    clearCache_->setEnabled(u.files > 0 || u.bytes > 0);
  }

  QString cacheHelp() const {
    return tr("The exact coverage of every waveform file that was scanned is "
              "kept for this user, so a second study on the same data, or the "
              "same folder added again or moved to another drive, does not "
              "read the files again. This removes those results; the studies' "
              "own indexes are not touched, and nothing of your data is "
              "deleted. The files are simply read again when needed.");
  }

  // Keeps the path (empty: none) and says whether the file can be drawn.
  void setMtaFile(const QString &path) {
    const QString p = path.trimmed();
    if (mta_->text() != p)
      mta_->setText(p);
    change(&api::SettingsPatch::mtaFaultsFile, p);
    showMtaStatus();
  }

  void showMtaStatus() {
    const QString p = mta_->text().trimmed();
    if (p.isEmpty()) {
      mtaStatus_->setText(tr("No file chosen: the Map shows the EFSM20 fault "
                             "sources shipped with the application."));
      return;
    }
    QString error;
    const auto set = loadMtaFaults(p, &error);
    if (!set) {
      mtaStatus_->setText(tr("⚠ This file cannot be used, so the Map shows "
                             "the EFSM20 faults: %1")
                              .arg(error));
      return;
    }
    mtaStatus_->setText(
        tr("%n fault piece(s) read; the Map draws them instead of the EFSM20 "
           "faults.",
           nullptr, int(set->faults.size())));
  }

  void retranslate() {
    runsBox_->setTitle(tr("Study runs"));
    atOnceLabel_->setText(tr("Runs at the same time"));
    ui::setHelp({atOnceLabel_, atOnce_},
                tr("How many cells of the Runs page run at the same time; "
                   "the others wait in the queue and show Queued. Default "
                   "%1. A feature extraction uses several processor cores "
                   "and unpacks its waveform files, so more at once is not "
                   "always faster: raise it on a machine with many cores "
                   "and a fast disk, lower it if the computer gets "
                   "sluggish. It takes effect when the next cell starts.")
                    .arg(defaults::kRunsAtOnce));
    jobsBox_->setTitle(tr("Long jobs"));
    notify_->setText(tr("Tell me when jobs end"));
    notifyAfterLabel_->setText(tr("after at least"));
    notifyAfter_->setSuffix(tr(" s"));
    keepAwake_->setText(tr("Keep the computer awake while jobs run"));
    ui::setHelp(notify_,
                tr("Shows a desktop notification, and makes the taskbar or "
                   "dock entry ask for attention, when a long job or the "
                   "last of several ends or fails while this window is not "
                   "in front. Clicking the notification brings the window "
                   "back on that job. On a desktop without a notification "
                   "area only the taskbar entry reacts."));
    ui::setHelp({notifyAfterLabel_, notifyAfter_},
                tr("Only work that took at least this long is announced, in "
                   "seconds; shorter jobs end while you are still looking. "
                   "Default 60. With 0 every job is announced."));
    const QString how = api::SettingsService::keepAwakeMechanism();
    keepAwake_->setEnabled(!how.isEmpty());
    ui::setHelp(keepAwake_,
                how.isEmpty()
                    ? tr("Not available on this system: it has no "
                         "systemd-inhibit command, which is how the "
                         "application would ask for it.")
                    : tr("Stops the computer from going to sleep on its own "
                         "while a job runs, so that a run over night is not "
                         "suspended half way. The screen may still switch "
                         "off, and closing a laptop's lid still suspends it. "
                         "It takes effect with the next job. Off by "
                         "default."));
    advancedToggle_->setText(tr("Advanced: the original command-line tools"));
    advancedToggle_->setToolTip(ui::helpText(
        tr("Where the original Python tools are found, for running them "
           "beside the application. Nothing in the other pages needs "
           "them.")));
    mapBox_->setTitle(tr("Map"));
    mtaLabel_->setText(tr("MTA active faults file"));
    ui::setHelp(
        {mta_, mtaBrowse_},
        tr("Your copy of the MTA Active Fault Map of Turkey (MTA Diri Fay "
           "Haritası, 2013) as GeoJSON, in the format Analiz Merkezi's "
           "tools write (fault lines with the properties ad, segment, sinif, "
           "aktivite, kayma, …). The Map page then draws these faults by "
           "activity and shows a fault's information on a click. The map is "
           "not shipped with the application because the terms of its use "
           "are not clear; it is read from this file and never copied. "
           "Empty: the EFSM20 fault sources shipped with the application "
           "are drawn."));
    // Reading the file takes a moment: not before the page is seen.
    if (isVisible())
      showMtaStatus();
    scanBox_->setTitle(tr("Waveform scan"));
    workersLabel_->setText(tr("Files read at once"));
    workers_->setSpecialValueText(
        tr("Automatic (%1)").arg(study::defaultScanWorkers()));
    clearCache_->setText(tr("Clear scan cache"));
    ui::setHelp({workersLabel_, workers_},
                tr("How many waveform files the exact coverage scan reads at "
                   "the same time. Automatic leaves two processor cores free "
                   "and uses at most six, since beyond that the disk is "
                   "usually the limit. Lower it if the computer gets "
                   "sluggish during a scan; on a slow external drive a "
                   "higher number rarely helps. It takes effect with the "
                   "next scan."));
    clearCache_->setToolTip(ui::helpText(cacheHelp()));
    cacheLabel_->setToolTip(clearCache_->toolTip());
    showCacheUsage();
    langBox_->setTitle(tr("Interface"));
    langLabel_->setText(tr("Language"));
    themeLabel_->setText(tr("Theme"));
    themeCombo_->setItemText(0, tr("Follow the system"));
    themeCombo_->setItemText(1, tr("Light"));
    themeCombo_->setItemText(2, tr("Dark"));
    ui::setHelp({langLabel_, lang_},
                tr("The language of the application. It changes at "
                   "once."));
    ui::setHelp({themeLabel_, themeCombo_},
                tr("Light or dark colours, or whichever the system is set "
                   "to."));
  }

  Theme *theme_;
  api::SettingsService *service_;
  QSettings *settings_; // only for where the file dialog last was
  QComboBox *lang_;
  QComboBox *themeCombo_;
  QLabel *themeLabel_;
  QGroupBox *langBox_;
  QLabel *langLabel_;
  QGroupBox *runsBox_;
  QLabel *atOnceLabel_;
  QSpinBox *atOnce_;
  QGroupBox *scanBox_;
  QLabel *workersLabel_;
  QSpinBox *workers_;
  QLabel *cacheLabel_;
  QPushButton *clearCache_;
  bool cacheProblem_ = false;
  QGroupBox *jobsBox_;
  QCheckBox *notify_;
  QLabel *notifyAfterLabel_;
  QSpinBox *notifyAfter_;
  QCheckBox *keepAwake_;
  QToolButton *advancedToggle_;
  QWidget *advanced_;
  QGroupBox *mapBox_;
  QLabel *mtaLabel_;
  QLineEdit *mta_;
  QPushButton *mtaBrowse_;
  QLabel *mtaStatus_;
};

} // namespace

SettingsModule::SettingsModule(I18n *i18n, Theme *theme, QObject *parent)
    : Module(parent), theme_(theme) {
  // The language is the process's (api/language.h), switched through the
  // settings service; the window's I18n follows it.
  Q_UNUSED(i18n);
}

QWidget *SettingsModule::createWidget(AppContext &ctx, QWidget *parent) {
  return new SettingsWidget(ctx, theme_, parent);
}

} // namespace skg
