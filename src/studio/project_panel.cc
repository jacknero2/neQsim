#include "gui/project_panel.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QStandardPaths>

namespace neqsim::gui {

namespace {

enum ItemRole { kPathRole = Qt::UserRole, kKindRole };
enum ItemKind { kExample = 1, kExperiment, kRecord };

// The first line of a file's leading comment, as a description.
QString Description(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
  while (!file.atEnd()) {
    const QString line = QString::fromUtf8(file.readLine()).trimmed();
    if (line.startsWith('#')) return line.mid(1).trimmed();
    if (line.startsWith(QStringLiteral("//"))) return line.mid(2).trimmed();
  }
  return QString();
}

}  // namespace

QString ExamplesDirectory() {
  const QString application = QCoreApplication::applicationDirPath();
  const QStringList candidates = {
      application + "/../share/neqsim/examples",  // Linux and other installs.
      application + "/../Resources/examples",     // macOS application bundle.
      application + "/examples",                  // Windows.
#ifdef NEQSIM_SOURCE_EXAMPLES
      QStringLiteral(NEQSIM_SOURCE_EXAMPLES),     // Development build.
#endif
  };
  for (const QString& candidate : candidates) {
    if (QDir(candidate).exists()) return QDir(candidate).canonicalPath();
  }
  return QString();
}

QString ExampleWorkingCopy(const QString& gallery_path) {
  const QString documents =
      QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  if (documents.isEmpty()) return QString();
  const QString folder = documents + QStringLiteral("/neQsim/Examples");
  if (!QDir().mkpath(folder)) return QString();
  // Every file of the gallery, so examples that read data files (edge
  // lists, matrices) find them next to them.
  const QDir gallery = QFileInfo(gallery_path).absoluteDir();
  for (const QFileInfo& file : gallery.entryInfoList(QDir::Files)) {
    const QString destination = folder + QStringLiteral("/") + file.fileName();
    if (QFileInfo::exists(destination)) continue;
    if (!QFile::copy(file.absoluteFilePath(), destination)) continue;
    // Installed galleries are read-only; the copies must not be.
    QFile::setPermissions(destination, QFile::permissions(destination) |
                                           QFileDevice::WriteOwner | QFileDevice::ReadOwner);
  }
  const QString copy = folder + QStringLiteral("/") + QFileInfo(gallery_path).fileName();
  return QFileInfo::exists(copy) ? copy : QString();
}

ProjectPanel::ProjectPanel(QWidget* parent) : QTreeWidget(parent) {
  setHeaderHidden(true);
  setColumnCount(1);
  setMinimumWidth(170);
  connect(this, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
    const QString path = item->data(0, kPathRole).toString();
    switch (item->data(0, kKindRole).toInt()) {
      case kExample: Q_EMIT OpenFileRequested(path, true); break;
      case kExperiment: Q_EMIT OpenFileRequested(path, false); break;
      case kRecord: Q_EMIT RecordActivated(path); break;
      default: break;
    }
  });
  Refresh();
}

void ProjectPanel::SetCurrentFile(const QString& file_path) {
  current_file_ = file_path;
  Refresh();
}

void ProjectPanel::SetFolder(const QString& folder) {
  folder_ = folder;
  Refresh();
}

void ProjectPanel::Refresh() {
  clear();
  const QStringList filters = {QStringLiteral("*.nqs"), QStringLiteral("*.qasm")};

  auto* examples = new QTreeWidgetItem(this, {QStringLiteral("Examples")});
  const QString examples_directory = ExamplesDirectory();
  for (const QFileInfo& file : QDir(examples_directory).entryInfoList(filters, QDir::Files, QDir::Name)) {
    auto* item = new QTreeWidgetItem(
        examples, {file.suffix() == QStringLiteral("nqs") ? file.completeBaseName() : file.fileName()});
    item->setData(0, kPathRole, file.absoluteFilePath());
    item->setData(0, kKindRole, kExample);
    item->setToolTip(0, Description(file.absoluteFilePath()));
  }
  examples->setExpanded(true);

  if (current_file_.isEmpty() && folder_.isEmpty()) return;
  const QFileInfo current(current_file_);
  const QDir folder = folder_.isEmpty() ? current.absoluteDir() : QDir(folder_);
  if (folder.canonicalPath() == QDir(examples_directory).canonicalPath()) return;

  auto* experiments = new QTreeWidgetItem(this, {folder.dirName() + "/"});
  experiments->setToolTip(0, QDir::toNativeSeparators(folder.absolutePath()));
  for (const QFileInfo& file : folder.entryInfoList(filters, QDir::Files, QDir::Name)) {
    auto* item = new QTreeWidgetItem(experiments, {file.fileName()});
    item->setData(0, kPathRole, file.absoluteFilePath());
    item->setData(0, kKindRole, kExperiment);
    item->setToolTip(0, Description(file.absoluteFilePath()));
    if (file.absoluteFilePath() == current.absoluteFilePath()) {
      QFont font = item->font(0);
      font.setBold(true);
      item->setFont(0, font);
    }
  }
  experiments->setExpanded(true);

  const QDir runs(folder.absoluteFilePath(QStringLiteral("runs")));
  if (runs.exists()) {
    auto* records = new QTreeWidgetItem(this, {QStringLiteral("Runs")});
    QFileInfoList entries = runs.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
    for (const QFileInfo& entry : entries) {
      if (!QFileInfo::exists(entry.absoluteFilePath() + "/record.json")) continue;
      auto* item = new QTreeWidgetItem(records, {entry.fileName()});
      item->setData(0, kPathRole, entry.absoluteFilePath());
      item->setData(0, kKindRole, kRecord);
    }
    records->setExpanded(true);
  }
}

}  // namespace neqsim::gui
