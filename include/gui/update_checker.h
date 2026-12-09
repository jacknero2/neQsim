// Checks for a newer neQsim Studio: asks GitHub for the latest release of
// the project and, when it is newer, offers its release notes and the
// installer that suits this computer. At startup (at most once a day,
// unless turned off) and from Help > Check for updates. Nothing is sent
// but the request itself.
#ifndef NEQSIM_GUI_UPDATE_CHECKER_H_
#define NEQSIM_GUI_UPDATE_CHECKER_H_

#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;
class QWidget;

namespace neqsim::gui {

class UpdateChecker : public QObject {
  Q_OBJECT

 public:
  explicit UpdateChecker(QWidget* window);

  // Whether this build knows where releases are published.
  static bool Available();
  // Whether to check at startup (QSettings "updates/check", default true).
  static bool CheckAtStartup();

  // A quiet check: says something only if a newer version is out and was
  // not skipped; at most once a day.
  void CheckInBackground();
  // Help > Check for updates: always reports, including "up to date" and
  // errors.
  void CheckNow();

 private:
  void Check(bool interactive);
  void Finished(QNetworkReply* reply, bool interactive);

  QWidget* window_;
  QNetworkAccessManager* network_;
  bool busy_ = false;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_UPDATE_CHECKER_H_
