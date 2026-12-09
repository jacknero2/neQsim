// The project panel: the example gallery, the programs in the open folder
// (or, with none open, the open file's folder), and the runs recorded for
// them.
#ifndef NEQSIM_GUI_PROJECT_PANEL_H_
#define NEQSIM_GUI_PROJECT_PANEL_H_

#include <QString>
#include <QTreeWidget>

namespace neqsim::gui {

// Where the example gallery is: next to an installed executable, or in
// the source tree during development. Empty if not found.
QString ExamplesDirectory();

// The user's own copy of a gallery example, in Documents/neQsim/Examples,
// so an example opens like any other file (saving, run records, Compare).
// The first call copies the gallery's files there; a copy that already
// exists is never overwritten, so edits are kept. Empty if the folder
// cannot be written.
QString ExampleWorkingCopy(const QString& gallery_path);

class ProjectPanel : public QTreeWidget {
  Q_OBJECT

 public:
  explicit ProjectPanel(QWidget* parent = nullptr);

  // Marks `file_path` as the open file (may be empty for an unsaved
  // file); with no folder open, lists the file's folder.
  void SetCurrentFile(const QString& file_path);
  // Lists `folder` (File > Open folder), whatever file is open; empty
  // goes back to the open file's folder.
  void SetFolder(const QString& folder);
  const QString& folder() const { return folder_; }
  void Refresh();

 Q_SIGNALS:
  void OpenFileRequested(const QString& path, bool read_only_example);
  void RecordActivated(const QString& record_directory);

 private:
  QString current_file_;
  QString folder_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_PROJECT_PANEL_H_
