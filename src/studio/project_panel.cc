#include "gui/project_panel.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QLocale>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStyle>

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

// Where the user's own copies of the examples go.
QString ExampleCopiesDirectory() {
  const QString documents =
      QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  return documents.isEmpty() ? QString() : documents + QStringLiteral("/neQsim/Examples");
}

// A run record's folder name ("2026-12-14_10-57-26_grover") split into
// its program ("grover") and a readable time ("Dec 14, 10:57:26").
struct RecordName {
  QString program;
  QString time;
};

RecordName ReadableRecordName(const QString& folder_name) {
  static const QRegularExpression pattern(
      QStringLiteral("^(\\d{4})-(\\d{2})-(\\d{2})_(\\d{2})-(\\d{2})-(\\d{2})_?(.*)$"));
  const QRegularExpressionMatch match = pattern.match(folder_name);
  if (!match.hasMatch()) return {QString(), folder_name};
  const QDateTime when(QDate(match.captured(1).toInt(), match.captured(2).toInt(),
                             match.captured(3).toInt()),
                       QTime(match.captured(4).toInt(), match.captured(5).toInt(),
                             match.captured(6).toInt()));
  const bool today = when.date() == QDate::currentDate();
  const QString time = today ? when.toString(QStringLiteral("HH:mm:ss"))
                             : QLocale().toString(when, QStringLiteral("MMM d, HH:mm"));
  return {match.captured(7), time};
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
  const QString folder = ExampleCopiesDirectory();
  if (folder.isEmpty() || !QDir().mkpath(folder)) return QString();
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
  const QIcon folder_icon = style()->standardIcon(QStyle::SP_DirIcon);
  const QIcon file_icon = style()->standardIcon(QStyle::SP_FileIcon);
  const QFileInfo current(current_file_);
  auto mark_current = [](QTreeWidgetItem* item) {
    QFont font = item->font(0);
    font.setBold(true);
    item->setFont(0, font);
  };

  // The folder listed besides the examples: the open folder, else the
  // open file's.
  QDir folder;
  bool list_folder = !current_file_.isEmpty() || !folder_.isEmpty();
  if (list_folder) folder = folder_.isEmpty() ? current.absoluteDir() : QDir(folder_);
  const QString copies = ExampleCopiesDirectory();
  // The user's copies of the examples are the examples: one list, not two.
  const bool folder_is_examples =
      list_folder && !copies.isEmpty() && folder.canonicalPath() == QDir(copies).canonicalPath();

  auto* examples = new QTreeWidgetItem(this, {QStringLiteral("Examples")});
  examples->setIcon(0, folder_icon);
  examples->setToolTip(0, QStringLiteral("Each example opens as your own copy, in %1, so you can "
                                         "edit, save and run it.")
                              .arg(QDir::toNativeSeparators(copies)));
  const QString examples_directory = ExamplesDirectory();
  for (const QFileInfo& file : QDir(examples_directory).entryInfoList(filters, QDir::Files, QDir::Name)) {
    auto* item = new QTreeWidgetItem(
        examples, {file.suffix() == QStringLiteral("nqs") ? file.completeBaseName() : file.fileName()});
    item->setIcon(0, file_icon);
    item->setData(0, kPathRole, file.absoluteFilePath());
    item->setData(0, kKindRole, kExample);
    item->setToolTip(0, Description(file.absoluteFilePath()));
    if (folder_is_examples && file.fileName() == current.fileName()) mark_current(item);
  }
  examples->setExpanded(true);
  if (!list_folder) return;

  if (!folder_is_examples &&
      folder.canonicalPath() != QDir(examples_directory).canonicalPath()) {
    auto* programs = new QTreeWidgetItem(this, {folder.dirName()});
    programs->setIcon(0, folder_icon);
    programs->setToolTip(0, QDir::toNativeSeparators(folder.absolutePath()));
    for (const QFileInfo& file : folder.entryInfoList(filters, QDir::Files, QDir::Name)) {
      auto* item = new QTreeWidgetItem(programs, {file.fileName()});
      item->setIcon(0, file_icon);
      item->setData(0, kPathRole, file.absoluteFilePath());
      item->setData(0, kKindRole, kExperiment);
      item->setToolTip(0, Description(file.absoluteFilePath()));
      if (file.absoluteFilePath() == current.absoluteFilePath()) mark_current(item);
    }
    programs->setExpanded(true);
  }

  // Runs: the open program's first and open, the folder's others folded.
  const QDir runs(folder.absoluteFilePath(QStringLiteral("runs")));
  if (!runs.exists()) return;
  const QString program = current.completeBaseName();
  QTreeWidgetItem* own = nullptr;
  QTreeWidgetItem* others = nullptr;
  const QFileInfoList entries =
      runs.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
  for (const QFileInfo& entry : entries) {
    if (!QFileInfo::exists(entry.absoluteFilePath() + "/record.json")) continue;
    const RecordName name = ReadableRecordName(entry.fileName());
    const bool mine = !program.isEmpty() && name.program == program;
    QTreeWidgetItem*& group = mine ? own : others;
    if (!group) {
      group = new QTreeWidgetItem(
          this, {mine || program.isEmpty() ? QStringLiteral("Runs") : QStringLiteral("Other runs")});
      group->setIcon(0, folder_icon);
      group->setToolTip(0, mine ? QStringLiteral("Saved runs of %1 (each F5). Double-click one to see "
                                                 "it in Compare.").arg(program)
                                : QStringLiteral("Saved runs of the folder's other programs."));
    }
    const QString label =
        mine || name.program.isEmpty() ? name.time : name.program + QStringLiteral(" · ") + name.time;
    auto* item = new QTreeWidgetItem(group, {label});
    item->setData(0, kPathRole, entry.absoluteFilePath());
    item->setData(0, kKindRole, kRecord);
    item->setToolTip(0, QStringLiteral("%1\nDouble-click to see it in Compare.")
                            .arg(QDir::toNativeSeparators(entry.absoluteFilePath())));
  }
  if (own) {
    // Before the other runs, whatever order they were made in.
    if (others && indexOfTopLevelItem(others) < indexOfTopLevelItem(own)) {
      takeTopLevelItem(indexOfTopLevelItem(own));
      insertTopLevelItem(indexOfTopLevelItem(others), own);
    }
    own->setExpanded(true);
  }
  if (others) others->setExpanded(!own);
}

}  // namespace neqsim::gui
