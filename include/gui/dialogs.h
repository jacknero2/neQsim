// Dialogs: the convergence check's verdict, the self-test, How to cite,
// and About (the exact build).
#ifndef NEQSIM_GUI_DIALOGS_H_
#define NEQSIM_GUI_DIALOGS_H_

#include <QDialog>
#include <QFutureWatcher>

#include "app/runner.h"
#include "app/self_test.h"

class QLabel;
class QTableWidget;

namespace neqsim::gui {

class ConvergenceDialog : public QDialog {
  Q_OBJECT

 public:
  ConvergenceDialog(const ConvergenceReport& report, QWidget* parent = nullptr);
};

class SelfTestDialog : public QDialog {
  Q_OBJECT

 public:
  explicit SelfTestDialog(QWidget* parent = nullptr);

 private:
  QLabel* verdict_;
  QTableWidget* table_;
  QFutureWatcher<std::vector<SelfTestResult>>* watcher_;
};

// A read-only text dialog with a Copy button (citation, build summary).
class TextDialog : public QDialog {
  Q_OBJECT

 public:
  TextDialog(const QString& title, const QString& introduction, const QString& text,
             QWidget* parent = nullptr);
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_DIALOGS_H_
