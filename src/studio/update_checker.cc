#include "gui/update_checker.h"

#include <string>
#include <vector>

#include <QCheckBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QSettings>
#include <QSysInfo>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include "app/build_info.h"
#include "app/updates.h"

namespace neqsim::gui {

namespace {

// "owner/name" of the GitHub repository whose releases are checked; set
// by CMake (NEQSIM_UPDATE_REPOSITORY). Empty turns the check off.
#ifndef NEQSIM_UPDATE_REPOSITORY
#define NEQSIM_UPDATE_REPOSITORY ""
#endif
constexpr char kRepository[] = NEQSIM_UPDATE_REPOSITORY;
constexpr qint64 kSecondsBetweenChecks = 24 * 60 * 60;

const QString kCheckKey = QStringLiteral("updates/check");
const QString kLastCheckKey = QStringLiteral("updates/last_check");
const QString kSkippedKey = QStringLiteral("updates/skipped");

Platform ThisPlatform() {
  Platform platform;
#if defined(Q_OS_WIN)
  platform.system = "windows";
#elif defined(Q_OS_MACOS)
  platform.system = "macos";
#else
  platform.system = "linux";
#endif
  const QString architecture = QSysInfo::currentCpuArchitecture();
  platform.architecture = architecture == QStringLiteral("arm64") ? "arm64" : architecture.toStdString();
  QFile os_release(QStringLiteral("/etc/os-release"));
  if (os_release.open(QIODevice::ReadOnly | QIODevice::Text)) {
    for (const QByteArray& line : os_release.readAll().split('\n')) {
      if (line.startsWith("VERSION_CODENAME=")) {
        platform.linux_codename = QString::fromUtf8(line.mid(17)).remove('"').trimmed().toStdString();
      }
    }
  }
  platform.app_image = qEnvironmentVariableIsSet("APPIMAGE");
  return platform;
}

QWidget* StartupCheckBox(QWidget* parent) {
  auto* box = new QCheckBox(QStringLiteral("Check for updates when neQsim Studio starts"), parent);
  box->setChecked(UpdateChecker::CheckAtStartup());
  QObject::connect(box, &QCheckBox::toggled, [](bool checked) { QSettings().setValue(kCheckKey, checked); });
  return box;
}

}  // namespace

UpdateChecker::UpdateChecker(QWidget* window)
    : QObject(window), window_(window), network_(new QNetworkAccessManager(this)) {}

bool UpdateChecker::Available() { return kRepository[0] != '\0'; }

bool UpdateChecker::CheckAtStartup() { return QSettings().value(kCheckKey, true).toBool(); }

void UpdateChecker::CheckInBackground() {
  if (!Available() || !CheckAtStartup()) return;
  const qint64 last = QSettings().value(kLastCheckKey, 0).toLongLong();
  if (QDateTime::currentSecsSinceEpoch() - last < kSecondsBetweenChecks) return;
  Check(false);
}

void UpdateChecker::CheckNow() { Check(true); }

void UpdateChecker::Check(bool interactive) {
  if (busy_) return;
  if (!Available()) {
    if (interactive) {
      QMessageBox::information(window_, QStringLiteral("Check for updates"),
                               QStringLiteral("This build was made without an update source."));
    }
    return;
  }
  busy_ = true;
  QNetworkRequest request(
      QUrl(QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(QString::fromLatin1(kRepository))));
  // A generic client name: nothing about the user or this computer.
  request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("neQsim-Studio"));
  request.setRawHeader("Accept", "application/vnd.github+json");
  request.setTransferTimeout(15000);
  QNetworkReply* reply = network_->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply, interactive] { Finished(reply, interactive); });
}

void UpdateChecker::Finished(QNetworkReply* reply, bool interactive) {
  reply->deleteLater();
  busy_ = false;
  const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if (reply->error() != QNetworkReply::NoError) {
    if (interactive) {
      QMessageBox::warning(window_, QStringLiteral("Check for updates"),
                           status == 404 ? QStringLiteral("No release has been published yet.")
                                         : QStringLiteral("Could not reach GitHub: %1").arg(reply->errorString()));
    }
    return;
  }
  QSettings().setValue(kLastCheckKey, QDateTime::currentSecsSinceEpoch());
  const QJsonObject release = QJsonDocument::fromJson(reply->readAll()).object();
  const QString tag = release.value(QStringLiteral("tag_name")).toString();
  const QString current = QString::fromStdString(CurrentBuildInfo().version);
  if (tag.isEmpty() || CompareVersions(tag.toStdString(), current.toStdString()) <= 0) {
    if (interactive) {
      QMessageBox::information(window_, QStringLiteral("Check for updates"),
                               QStringLiteral("neQsim Studio %1 is the latest version.").arg(current));
    }
    return;
  }
  if (!interactive && QSettings().value(kSkippedKey).toString() == tag) return;

  std::vector<std::string> names;
  std::vector<QString> urls;
  for (const QJsonValue& asset : release.value(QStringLiteral("assets")).toArray()) {
    names.push_back(asset.toObject().value(QStringLiteral("name")).toString().toStdString());
    urls.push_back(asset.toObject().value(QStringLiteral("browser_download_url")).toString());
  }
  const int installer = ChooseInstaller(names, ThisPlatform());
  const QString page = release.value(QStringLiteral("html_url")).toString();

  QDialog dialog(window_);
  dialog.setWindowTitle(QStringLiteral("Update available"));
  dialog.resize(560, 460);
  auto* layout = new QVBoxLayout(&dialog);
  auto* heading = new QLabel(QStringLiteral("<b>neQsim Studio %1 is available.</b> You have %2.")
                                 .arg(tag.startsWith('v') ? tag.mid(1) : tag, current),
                             &dialog);
  layout->addWidget(heading);
  auto* notes = new QTextBrowser(&dialog);
  notes->setOpenExternalLinks(true);
  const QString body = release.value(QStringLiteral("body")).toString();
  notes->setMarkdown(body.isEmpty() ? QStringLiteral("*No release notes.*") : body);
  layout->addWidget(notes, 1);
  auto* how = new QLabel(installer >= 0
                             ? QStringLiteral("Download opens %1 in your browser; open it to install "
                                              "the new version over this one.")
                                   .arg(QString::fromStdString(names[static_cast<std::size_t>(installer)]))
                             : QStringLiteral("There is no installer for this computer in the release; "
                                              "the release page lists what there is."),
                         &dialog);
  how->setWordWrap(true);
  layout->addWidget(how);
  layout->addWidget(StartupCheckBox(&dialog));
  auto* buttons = new QDialogButtonBox(&dialog);
  QPushButton* download = buttons->addButton(installer >= 0 ? QStringLiteral("Download")
                                                            : QStringLiteral("Open release page"),
                                             QDialogButtonBox::AcceptRole);
  QPushButton* skip = buttons->addButton(QStringLiteral("Skip this version"), QDialogButtonBox::DestructiveRole);
  buttons->addButton(QStringLiteral("Later"), QDialogButtonBox::RejectRole);
  download->setDefault(true);
  connect(download, &QPushButton::clicked, &dialog, [&] {
    QDesktopServices::openUrl(QUrl(installer >= 0 ? urls[static_cast<std::size_t>(installer)] : page));
    dialog.accept();
  });
  connect(skip, &QPushButton::clicked, &dialog, [&] {
    QSettings().setValue(kSkippedKey, tag);
    dialog.reject();
  });
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);
  dialog.exec();
}

}  // namespace neqsim::gui
