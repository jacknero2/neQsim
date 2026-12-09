// The Compare tab: the run records saved next to the experiment, and a
// side-by-side comparison of two of them: what differs in the experiment,
// build, seeds and metrics. A record can be rerun exactly (same seeds) to
// check that a result reproduces.
#ifndef NEQSIM_GUI_COMPARE_VIEW_H_
#define NEQSIM_GUI_COMPARE_VIEW_H_

#include <vector>

#include <QString>
#include <QWidget>

#include "app/run_record.h"

class QLabel;
class QPushButton;
class QTableWidget;
class QTextBrowser;

namespace neqsim::gui {

class CompareView : public QWidget {
  Q_OBJECT

 public:
  explicit CompareView(QWidget* parent = nullptr);

  // Lists the records in `runs_directory` (empty: none).
  void SetRunsDirectory(const QString& runs_directory);
  void Refresh();
  // Selects these records (one or two), e.g. a rerun and its original.
  void SelectRecords(const QStringList& directories);

 Q_SIGNALS:
  void RerunRequested(const QString& record_directory);
  void OpenExperimentRequested(const QString& record_directory);

 private:
  void Compare();
  // The record shown in `row` (rows may be sorted).
  const RunRecord& RecordAt(int row) const;

  QString runs_directory_;
  std::vector<RunRecord> records_;
  QLabel* heading_;
  QTableWidget* list_;
  QPushButton* rerun_button_;
  QPushButton* open_button_;
  QTextBrowser* comparison_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_COMPARE_VIEW_H_
