// Runs experiments on a worker thread so the window stays responsive:
// whole runs (every sweep point), stepping from pause to pause, the
// convergence check, and a watched anneal that samples the state as it
// goes. One job runs at a time; Cancel() stops it at the next compiled
// step. Every signal is emitted on the GUI thread.
#ifndef NEQSIM_GUI_RUN_CONTROLLER_H_
#define NEQSIM_GUI_RUN_CONTROLLER_H_

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <QObject>
#include <QString>

#include "app/builder.h"
#include "app/experiment.h"
#include "app/run_record.h"
#include "app/runner.h"
#include "simulator_backend/qubit.h"

namespace neqsim::gui {

// The state at a pause while stepping.
struct StepSnapshot {
  quantum::QuantumState state;
  int next_operation = 0;  // Operations before this index have run.
  int pause_number = 0;    // 1 for the first pause.
  QString pause_label;
  std::vector<quantum::MeasurementResult> results;  // Recorded so far.
  bool finished = false;
  std::shared_ptr<const BuiltExperiment> built;
};

// One sample of a watched anneal.
struct AnnealSample {
  double s = 0.0;  // Fraction of the anneal done.
  double driver_strength = 0.0;
  double problem_strength = 0.0;
  double expected_energy = 0.0;      // <H_P>.
  double ground_probability = 0.0;   // P(an optimal assignment).
  // |<ground state of H(s)|psi>|^2 and the gap of H(s); NaN if the problem
  // is too large to diagonalize while watching (more than 12 spins).
  double instantaneous_overlap = 0.0;
  double gap = 0.0;
};

struct RunRequest {
  Experiment experiment;
  RunOptions options;
  std::string experiment_path;  // For the record.
  std::string experiment_text;
  std::string runs_directory;   // Empty: no record is written.
  std::string rerun_of;         // Record folder, for reruns.
};

class RunController : public QObject {
  Q_OBJECT

 public:
  explicit RunController(QObject* parent = nullptr);
  ~RunController() override;

  bool busy() const { return busy_; }
  bool stepping() const { return stepping_built_ != nullptr; }

  void StartRun(RunRequest request);
  // Builds the first sweep point and shows its initial state. With
  // `target_operation` > 0, runs straight on until every operation before
  // that one has run (the green bar dragged there), stepping on from there.
  void StartStepping(const Experiment& experiment, const BuildOptions& options,
                     int target_operation = 0);
  // Runs to the next pause (or the end) of the stepped experiment.
  void StepToNextPause();
  void StopStepping();
  void StartConvergence(const Experiment& experiment, const RunOptions& options);
  // Runs the first sweep point's anneal, pausing `samples` times to record
  // energies and overlaps.
  void StartWatchedAnneal(const Experiment& experiment, const BuildOptions& options,
                          int samples);
  void Cancel();

 Q_SIGNALS:
  void BusyChanged(bool busy);
  // Sweep point (0-based) of `points`; compiled step of `steps`.
  void Progress(qint64 point, qint64 points, qint64 step, qint64 steps);
  void RunFinished(std::shared_ptr<neqsim::ExperimentResults> results,
                   QString record_directory);
  void Paused(std::shared_ptr<neqsim::gui::StepSnapshot> snapshot);
  void ConvergenceFinished(std::shared_ptr<neqsim::ConvergenceReport> report);
  void AnnealSampled(neqsim::gui::AnnealSample sample);
  void WatchedAnnealFinished(bool cancelled);
  void Failed(QString message, neqsim::SourceLocation location);

 private:
  // Runs `job` on the worker thread; `job` returns the function to run
  // back on the GUI thread when it is done.
  void Launch(std::function<std::function<void()>()> job);
  void PostProgress(std::size_t point, std::size_t points, std::size_t step,
                    std::size_t steps);
  std::function<void()> FailureHandler(const std::string& message,
                                       SourceLocation location);
  std::function<void()> StepJob();

  std::thread worker_;
  std::atomic<bool> cancel_{false};
  bool busy_ = false;
  std::chrono::steady_clock::time_point last_progress_;

  // The experiment being stepped through.
  std::shared_ptr<BuiltExperiment> stepping_built_;
  RunDiagnostics stepping_diagnostics_;
  int stepping_pause_number_ = 0;
  // Each pause's label, in order (including one added at a dragged-to
  // point), and where the last step stopped.
  std::vector<QString> stepping_labels_;
  int last_next_operation_ = 0;
  bool last_step_ended_ = false;  // Finished or cancelled.
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_RUN_CONTROLLER_H_
