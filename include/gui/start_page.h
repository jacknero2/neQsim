// The start page, as in an editor such as VS Code: create a program (blank
// or from a QUBO), create or open a folder, open a file, or pick up a
// recent file, folder or example. Shown at startup (unless turned off)
// and by File > New (Ctrl+N).
#ifndef NEQSIM_GUI_START_PAGE_H_
#define NEQSIM_GUI_START_PAGE_H_

#include <QDialog>
#include <QString>

namespace neqsim::gui {

class StartPage : public QDialog {
  Q_OBJECT

 public:
  enum class Choice {
    kNone,
    kNewProgram,
    kNewFromQubo,
    kNewFolder,
    kOpenFile,
    kOpenFolder,
    kOpenPath,     // A recent file or folder: path().
    kOpenExample,  // path() is the example.
  };

  explicit StartPage(QWidget* parent = nullptr);

  Choice choice() const { return choice_; }
  const QString& path() const { return path_; }

  // Whether the page opens when the application starts (QSettings
  // "start/show", default true).
  static bool ShowAtStartup();

 private:
  void Choose(Choice choice, const QString& path = QString());

  Choice choice_ = Choice::kNone;
  QString path_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_START_PAGE_H_
