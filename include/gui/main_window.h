// The main window of neQsim Studio: the experiment file on the left, kept
// in sync with the circuit diagram, annealing view, state, results and
// run records on the right; the cost of a run in the status bar before it
// starts, and its diagnostics after.
#ifndef NEQSIM_GUI_MAIN_WINDOW_H_
#define NEQSIM_GUI_MAIN_WINDOW_H_

#include <memory>
#include <optional>

#include <QFutureWatcher>
#include <QMainWindow>
#include <QPointer>
#include <QString>
#include <QTimer>

#include "app/runner.h"
#include "gui/preview.h"
#include "gui/run_controller.h"

class QAction;
class QCheckBox;
class QHBoxLayout;
class QSpinBox;
class QLabel;
class QScrollArea;
class QSplitter;
class QProgressBar;
class QTabWidget;
class QToolButton;

namespace neqsim::gui {

class AnnealingView;
class CircuitView;
class CodeEditor;
class CompareView;
class Inspector;
class ProjectPanel;
class ResultsView;
class StateView;
class ReferenceWindow;
class Tour;
class UpdateChecker;

class MainWindow : public QMainWindow {
  Q_OBJECT

 public:
  explicit MainWindow(QWidget* parent = nullptr);

  // Opens a file. A gallery example opens as the user's own copy in
  // Documents/neQsim/Examples (see ExampleWorkingCopy); `as_copy` opens
  // any other file as an untitled copy (a run record's program).
  bool OpenFile(const QString& path, bool as_copy = false);
  void NewFile();

  // For the command line: run once the preview is ready, then call
  // `done` (used to take screenshots for the documentation).
  void RunWhenReady(std::function<void()> done);
  void ShowTab(const QString& name);
  // Closes without asking to save (the command line's screenshot mode).
  void CloseWithoutSaving();

  // Scripted actions for the command line (testing and documentation
  // figures): "step", "spectrum", "watch", "select:<n>", "delete:<n>",
  // "schedule:<A>|<B>", "print-text",
  // "expand" (custom gates), "fold" (loops), "tour" (start it), "tour-next",
  // "start-page", "qubo" (open those dialogs),
  // "reference:<page or search words>", and, to act as a user would:
  // "open:<file>", "new", "tab:<name>", "subtab:<name>", "text:<program>"
  // (\n for new lines), "append:<text>", "undo", "run", "stop",
  // "run-to-end", "convergence", "resize:<w>x<h>", "sort:<table>:<column>",
  // "drop-bar:<fraction of the diagram's width>",
  // "close-dialog", "shot:<image>" (a screenshot mid-session).
  void PerformAction(const QString& action);

  // At startup with no file to open: the guided tour on first launch,
  // afterwards the start page (unless turned off).
  void ShowAtStartup();
  // The start page: new program, from a QUBO, folders, recent files.
  void ShowStartPage();
  void NewFromQubo();
  void NewFolder();
  void OpenFolderDialog();
  // Lists `folder` in the Project panel; new programs are saved there.
  void OpenFolder(const QString& folder);
  // Starts the guided tour (Help > Guided tour).
  void StartTour();
  // Opens the reference manual at `page` ("anneal(5)"), or, when empty, at
  // the page for what has focus: the word under the editor's cursor, or
  // the current tab.
  void ShowReference(const QString& page = QString());

 protected:
  void closeEvent(QCloseEvent* event) override;

 private:
  void BuildActions();
  void BuildLayout();
  void ConnectSignals();

  // The document.
  bool Save();
  bool SaveAs();
  bool MaybeSave();
  void SetDocument(const QString& text, const QString& path, const QString& base_directory,
                   const QString& title);
  void UpdateTitle();
  QString BaseDirectory() const;
  QString RunsDirectory() const;
  void AddRecentFile(const QString& path);
  void AddRecentFolder(const QString& path);
  void UpdateRecentMenu();

  // The live preview.
  void SchedulePreview();
  void StartPreview();
  void PreviewFinished();
  void ApplyPreview(const Preview& preview);
  // Shows only the tabs and tools that `built` has use for.
  void ApplyContext(const std::shared_ptr<const BuiltExperiment>& built);

  // Keeping the file and the views in sync.
  void EditorCursorMoved(SourceLocation location);
  void OperationSelected(int operation);
  void DeleteOperation(int operation);
  void ApplyScheduleEdit(const QString& driver, const QString& problem);
  // Start and end positions of the whole statement that starts at `position`.
  std::pair<int, int> StatementExtent(int position) const;
  std::vector<QString> QubitNames() const;

  // Running.
  bool CheckRunnable(bool ask_for_long_runs);
  // If the file is still being read, keeps `action` to do once it is and
  // returns true; otherwise returns false (go ahead now).
  bool WaitForPreview(std::function<void()> action);
  // Runs a quick program (under 2 s) in the background whenever its text
  // changes, so every view shows results; not recorded, no tab switch.
  void MaybeRunAutomatically();
  // During an automatic run: keeps `action` for right after it and
  // returns true.
  bool AfterAutomaticRun(std::function<void()> action);
  void Run();
  void Step();
  // Starts stepping afresh and runs until every operation before
  // `operation` has run (the green bar dragged there).
  void StepTo(int operation);
  void Stop();
  void CheckConvergence();
  void WatchAnneal(int samples);
  void Rerun(const QString& record_directory);
  void RunFinished(std::shared_ptr<ExperimentResults> results, const QString& record);
  void ShowPause(std::shared_ptr<StepSnapshot> snapshot);
  void RunFailed(const QString& message, SourceLocation location);
  void UpdateRunActions();
  QString Provenance() const;
  // The state at a pause, in the panel under the diagram and the State tab.
  // `continue_trail`: a later stop of the same stepped run, so the Bloch
  // view keeps the earlier vectors as a path.
  void ShowSteppedState(const quantum::QuantumState& state, const QString& caption,
                        bool continue_trail);
  void HideSteppedState();

  // Exports and help.
  void ExportQasm();
  void ExportExpanded();
  void ExportDiagram();

  // Document state.
  QString file_path_;       // Empty for an untitled file.
  QString base_directory_;  // For relative paths in an untitled file.
  QString title_;           // Window title of an untitled file.

  // Preview state.
  QTimer preview_timer_;
  QFutureWatcher<Preview>* preview_watcher_;
  int preview_generation_ = 0;
  bool preview_pending_ = false;
  std::optional<Preview> preview_;
  // The last build without errors, shown (marked as stale) while the file
  // has errors, so the diagram does not vanish at every half-typed line.
  std::shared_ptr<const BuiltExperiment> last_good_built_;
  std::function<void()> run_when_ready_;
  std::function<void()> waiting_action_;  // Run, Step or a check, once the file is read.
  bool automatic_run_ = false;              // The run going is an automatic one.
  std::function<void()> after_automatic_run_;
  QString automatic_run_text_;              // The text last run automatically.
  bool showing_results_of_stepping_ = false;
  QString rerun_original_;

  RunController* controller_;

  // Widgets.
  CodeEditor* editor_;
  QTabWidget* tabs_;
  QCheckBox* expand_box_;
  QCheckBox* fold_box_;
  QSpinBox* anneal_stops_;  // Stops per anneal while stepping.
  QAction* anneal_stops_action_ = nullptr;  // Shown only for programs with an anneal.
  bool was_in_anneal_ = false;              // The last stop was inside an anneal.
  QScrollArea* diagram_scroll_;
  QSplitter* circuit_splitter_;
  QWidget* stepping_panel_;   // Under the diagram while stepping.
  QHBoxLayout* stepping_bar_;  // Its controls: next pause, run to the end, stop.
  StateView* stepped_state_;  // Its state at each stop.
  CircuitView* circuit_;
  Inspector* inspector_;
  AnnealingView* annealing_;
  StateView* state_;
  ResultsView* results_;
  CompareView* compare_;
  ProjectPanel* project_;
  QLabel* problems_label_;
  QLabel* estimate_label_;
  QLabel* run_label_;
  QProgressBar* progress_;
  QToolButton* stop_button_;

  // Actions.
  QAction* run_action_;
  QAction* step_action_;
  QAction* stop_action_;
  QAction* run_to_end_action_;
  QAction* convergence_action_;
  QAction* automatic_action_ = nullptr;
  QAction* expand_action_;
  QAction* fold_action_;
  QMenu* recent_menu_;

  QPointer<Tour> tour_;
  UpdateChecker* updates_;
  QPointer<ReferenceWindow> reference_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_MAIN_WINDOW_H_
