// The project panel: the example gallery, the experiments in the open
// file's folder, and the runs recorded for them.
#ifndef NEQSIM_GUI_PROJECT_PANEL_H_
#define NEQSIM_GUI_PROJECT_PANEL_H_

#include <QString>
#include <QTreeWidget>

namespace neqsim::gui {

// Where the example gallery is: next to an installed executable, or in
// the source tree during development. Empty if not found.
QString ExamplesDirectory();

class ProjectPanel : public QTreeWidget {
  Q_OBJECT

 public:
  explicit ProjectPanel(QWidget* parent = nullptr);

  // Lists the folder of `file_path` (may be empty for an unsaved file).
  void SetCurrentFile(const QString& file_path);
  void Refresh();

 Q_SIGNALS:
  void OpenFileRequested(const QString& path, bool read_only_example);
  void RecordActivated(const QString& record_directory);

 private:
  QString current_file_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_PROJECT_PANEL_H_
