#include "modules/tdvms/mailboxdialog.h"

#include "core/ui.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>

#include "api/tdvmsservice.h"
#include <QVBoxLayout>

namespace skg {

MailboxDialog::MailboxDialog(api::TdvmsService *service, QWidget *parent)
    : QDialog(parent), service_(service) {
  setWindowTitle(tr("Mailbox and defaults"));
  const api::TdvmsMailbox got = service_->mailbox();
  host_ = new QLineEdit(got.host, this);
  host_->setPlaceholderText(QStringLiteral("imap.gmail.com"));
  user_ = new QLineEdit(got.user, this);
  user_->setPlaceholderText(QStringLiteral("you@gmail.com"));
  // The saved password is never read back: an empty field keeps it.
  password_ = new QLineEdit(this);
  password_->setEchoMode(QLineEdit::Password);
  password_->setPlaceholderText(
      got.passwordSet ? tr("saved; leave empty to keep it")
                      : tr("an app password, not the account password"));
  slots_ = new QSpinBox(this);
  slots_->setRange(1, 64);
  slots_->setValue(got.slotCount);
  notify_ = new QLineEdit(got.notify.join(", "), this);
  notify_->setPlaceholderText(tr("https://ntfy.sh/your-topic, desktop"));
  source_ = new QLabel(this);
  source_->setWordWrap(true);
  source_->setText(got.sources.isEmpty() ? tr("No credentials set yet.")
                                         : got.sources.join(QLatin1Char(10)));

  check_ = new QPushButton(tr("Check login"), this);
  connect(check_, &QPushButton::clicked, this, &MailboxDialog::check);

  auto *form = new QFormLayout;
  form->addRow(tr("IMAP host"), host_);
  form->addRow(tr("User"), user_);
  form->addRow(tr("Password"), password_);
  form->addRow(QString(), check_);
  form->addRow(tr("Slots"), slots_);
  form->addRow(tr("Notify"), notify_);
  form->addRow(QString(), source_);

  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
  connect(buttons, &QDialogButtonBox::accepted, this, &MailboxDialog::save);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  auto *layout = new QVBoxLayout(this);
  layout->addLayout(form);
  layout->addWidget(
      new QLabel(tr("Saved to %1 and %2, readable by you only. Environment "
                    "variables of the same names take precedence.")
                     .arg(got.credentialsPath, got.settingsPath),
                 this));
  layout->addWidget(buttons);

  ui::setHelp(host_, tr("The IMAP server of the mailbox the portal's mails "
                        "arrive in, e.g. imap.gmail.com."));
  ui::setHelp(user_, tr("The login name of that mailbox, usually the "
                        "e-mail address."));
  ui::setHelp(password_,
              tr("The mailbox password. For Gmail this must be an app "
                 "password, not the account password. It is stored in a "
                 "file only you can read."));
  check_->setToolTip(ui::helpText(
      tr("Logs in once with these values and reports how many messages "
         "the inbox holds.")));
  ui::setHelp(slots_,
              tr("The default number of requests a campaign keeps open at "
                 "the portal at once; a run can change it."));
  ui::setHelp(notify_,
              tr("Where to send a notice when a run needs attention: an "
                 "ntfy topic URL, or the word desktop for a system "
                 "notification. Several, separated by commas. Empty: no "
                 "notices."));
}

void MailboxDialog::check() {
  // An empty password field is the saved password.
  api::Error e;
  if (!service_->checkMailbox(host_->text(), user_->text(), password_->text(),
                              &e))
    QMessageBox::warning(this, windowTitle(), e.message);
}

void MailboxDialog::save() {
  api::Error e;
  if (!service_->setMailbox(host_->text(), user_->text(), password_->text(),
                            slots_->value(), notify_->text(), &e)) {
    QMessageBox::warning(this, windowTitle(), e.message);
    return;
  }
  accept();
}

} // namespace skg
