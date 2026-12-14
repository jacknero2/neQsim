// The Results tab: every sweep point's metrics in a table, a plot of any
// metric against a sweep variable (medians with 95% intervals when the
// experiment computes statistics), measurement counts with Wilson
// intervals, and the numerical diagnostics of each point.
#ifndef NEQSIM_GUI_RESULTS_VIEW_H_
#define NEQSIM_GUI_RESULTS_VIEW_H_

#include <memory>

#include <QString>
#include <QWidget>

#include "app/runner.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QTabWidget;
class QTableWidget;
class QTextBrowser;

namespace neqsim::gui {

class PlotWidget;

class ResultsView : public QWidget {
  Q_OBJECT

 public:
  explicit ResultsView(QWidget* parent = nullptr);

  // Shows `results`. `provenance` (experiment, fingerprint, build) goes
  // into exported files; `record_directory` is where the run was saved.
  void SetResults(std::shared_ptr<const ExperimentResults> results,
                  const QString& provenance, const QString& record_directory);
  std::shared_ptr<const ExperimentResults> results() const { return results_; }

  // Shows the sub-tab named `name` ("Plot", "Counts", ...), if there is one.
  void ShowPage(const QString& name);

  // Starts counting runs from 1 again (a different file was opened).
  void ResetRunCount() { run_number_ = 0; }

 Q_SIGNALS:
  void OpenRecordRequested(const QString& directory);

 private:
  void FillTable();
  void FillChoices();
  void UpdatePlot();
  void ShowPoint(int index);
  void ExportCsv();

  std::shared_ptr<const ExperimentResults> results_;
  QString provenance_;
  QString record_directory_;

  // Runs shown since the file was opened, so every run is visible even
  // when it reproduces the previous numbers exactly.
  int run_number_ = 0;
  QLabel* summary_;
  QTableWidget* table_;
  QTabWidget* tabs_;
  QWidget* plot_page_;
  QComboBox* x_choice_;
  QComboBox* y_choice_;
  QComboBox* group_choice_;
  QCheckBox* logarithmic_;
  PlotWidget* plot_;
  PlotWidget* counts_;
  QTableWidget* measurements_;
  QTextBrowser* diagnostics_;
};

// A metric's display name with its meaning, for tooltips.
QString MetricTooltip(const std::string& metric);

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_RESULTS_VIEW_H_
