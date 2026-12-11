// Mailbox credentials and the run defaults (slots, notifications), saved to
// the same mailbox.env / settings.env the Python tool uses. The password is
// never read back: the field starts empty and says whether one is saved;
// left empty, the saved one stays.
#pragma once

#include <QDialog>

class QLineEdit;
class QSpinBox;
class QLabel;
class QPushButton;

namespace skg {

namespace api {
class TdvmsService;
}

class MailboxDialog : public QDialog {
  Q_OBJECT
public:
  explicit MailboxDialog(api::TdvmsService *service, QWidget *parent = nullptr);

private:
  void check();
  void save();

  api::TdvmsService *service_;
  QLineEdit *host_;
  QLineEdit *user_;
  QLineEdit *password_;
  QSpinBox *slots_;
  QLineEdit *notify_;
  QLabel *source_;
  QPushButton *check_;
};

} // namespace skg
