#include "gui/run_controller.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>

#include <QMetaObject>

#include "app/analysis.h"
#include "app/estimate.h"
#include "app/lexer.h"
#include "simulator_backend/common.h"
#include "simulator_backend/kernels.h"

namespace neqsim::gui {

namespace {

using Clock = std::chrono::steady_clock;

double SecondsSince(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

}  // namespace

RunController::RunController(QObject* parent) : QObject(parent) {}

RunController::~RunController() {
  cancel_ = true;
  if (worker_.joinable()) worker_.join();
}

void RunController::Cancel() { cancel_ = true; }

std::function<void()> RunController::FailureHandler(const std::string& message,
                                                    SourceLocation location) {
  const QString text = QString::fromStdString(message);
  return [this, text, location] { Q_EMIT Failed(text, location); };
}

void RunController::Launch(std::function<std::function<void()>()> job) {
  if (busy_) return;
  if (worker_.joinable()) worker_.join();
  cancel_ = false;
  busy_ = true;
  Q_EMIT BusyChanged(true);
  worker_ = std::thread([this, job = std::move(job)] {
    std::function<void()> finish;
    try {
      finish = job();
    } catch (const ParseError& error) {
      finish = FailureHandler(error.what(), error.location());
    } catch (const quantum::Error& error) {
      finish = FailureHandler(error.message() + " (" + error.location() + ")",
                              SourceLocation{0, 0});
    } catch (const std::exception& error) {
      finish = FailureHandler(error.what(), SourceLocation{0, 0});
    }
    QMetaObject::invokeMethod(
        this,
        [this, finish] {
          if (worker_.joinable()) worker_.join();
          busy_ = false;
          if (finish) finish();
          Q_EMIT BusyChanged(false);
        },
        Qt::QueuedConnection);
  });
}

void RunController::PostProgress(std::size_t point, std::size_t points,
                                 std::size_t step, std::size_t steps) {
  // At most about 30 updates a second, plus the last step of each point.
  const Clock::time_point now = Clock::now();
  if (step != steps && now - last_progress_ < std::chrono::milliseconds(33)) return;
  last_progress_ = now;
  QMetaObject::invokeMethod(
      this,
      [this, point, points, step, steps] {
        Q_EMIT Progress(static_cast<qint64>(point), static_cast<qint64>(points),
                        static_cast<qint64>(step), static_cast<qint64>(steps));
      },
      Qt::QueuedConnection);
}

void RunController::StartRun(RunRequest request) {
  StopStepping();
  auto shared_request = std::make_shared<RunRequest>(std::move(request));
  Launch([this, shared_request]() -> std::function<void()> {
    auto results = std::make_shared<ExperimentResults>(RunExperiment(
        shared_request->experiment, shared_request->options,
        [this](std::size_t point, std::size_t points, std::size_t step, std::size_t steps) {
          PostProgress(point, points, step, steps);
        },
        &cancel_));
    QString record;
    if (!shared_request->runs_directory.empty() && !results->points.empty()) {
      RecordContext context;
      context.experiment_path = shared_request->experiment_path;
      context.experiment_text = shared_request->experiment_text;
      if (!shared_request->rerun_of.empty()) {
        context.kind = "rerun";
        context.rerun_of = shared_request->rerun_of;
      }
      record = QString::fromStdString(
          WriteRunRecord(shared_request->runs_directory, context, *results));
    }
    return [this, results, record] { Q_EMIT RunFinished(results, record); };
  });
}

std::function<void()> RunController::StepJob() {
  quantum::QuantumSimulator& simulator = *stepping_built_->simulator;
  simulator.set_cancel_flag(&cancel_);
  simulator.set_progress_callback([this](std::size_t step, std::size_t steps) {
    PostProgress(0, 1, step, steps);
  });
  const Clock::time_point start = Clock::now();
  const quantum::RunStatus status = simulator.RunCircuit();
  stepping_diagnostics_.simulate_seconds += SecondsSince(start);
  simulator.set_progress_callback(nullptr);
  simulator.set_cancel_flag(nullptr);

  auto snapshot = std::make_shared<StepSnapshot>();
  snapshot->state = simulator.state();
  snapshot->results = simulator.measurement_results();
  snapshot->built = stepping_built_;
  last_step_ended_ = status != quantum::RunStatus::kPaused;
  if (status == quantum::RunStatus::kCancelled) {
    // Leave the run where it stopped; stepping again resumes it.
    snapshot->pause_label = QStringLiteral("stopped");
    snapshot->pause_number = stepping_pause_number_;
    snapshot->next_operation = -1;
    return [this, snapshot] { Q_EMIT Paused(snapshot); };
  }
  if (status == quantum::RunStatus::kFinished) {
    snapshot->finished = true;
    snapshot->next_operation = simulator.number_of_operations();
    last_next_operation_ = snapshot->next_operation;
    auto results = std::make_shared<ExperimentResults>();
    results->points.push_back(
        AnalyzeFinishedRun(*stepping_built_, stepping_diagnostics_, true));
    results->total_seconds = stepping_diagnostics_.simulate_seconds;
    return [this, snapshot, results] {
      Q_EMIT Paused(snapshot);
      Q_EMIT RunFinished(results, QString());
    };
  }
  // Paused: the k-th pause follows the k-th operation flagged with one.
  ++stepping_pause_number_;
  snapshot->pause_number = stepping_pause_number_;
  int seen = 0;
  const auto& operations = simulator.operations();
  for (std::size_t i = 0; i < operations.size(); ++i) {
    if (operations[i]->pause_after() && ++seen == stepping_pause_number_) {
      snapshot->next_operation = static_cast<int>(i) + 1;
      break;
    }
  }
  last_next_operation_ = snapshot->next_operation;
  snapshot->pause_label =
      stepping_pause_number_ - 1 < static_cast<int>(stepping_labels_.size())
          ? stepping_labels_[static_cast<std::size_t>(stepping_pause_number_ - 1)]
          : QStringLiteral("pause %1").arg(stepping_pause_number_);
  return [this, snapshot] { Q_EMIT Paused(snapshot); };
}

void RunController::StartStepping(const Experiment& experiment,
                                  const BuildOptions& options, int target_operation) {
  StopStepping();
  Launch([this, experiment, options, target_operation]() -> std::function<void()> {
    const Clock::time_point build_start = Clock::now();
    const std::vector<SweepPoint> points = ExpandSweeps(experiment);
    stepping_built_ = std::make_shared<BuiltExperiment>(
        BuildExperiment(experiment, points.front(), options));
    stepping_diagnostics_ = RunDiagnostics{};
    stepping_diagnostics_.build_seconds = SecondsSince(build_start);
    stepping_pause_number_ = 0;
    ApplyExecutionSettings(*stepping_built_);
    quantum::QuantumSimulator& unstarted = *stepping_built_->simulator;
    const int total = unstarted.number_of_operations();
    const int target = std::clamp(target_operation, 0, total);
    // A stop where the bar was dropped (unless there is one already).
    const bool added_stop = target > 0 && target < total &&
                            !unstarted.operations()[static_cast<std::size_t>(target - 1)]->pause_after();
    if (added_stop) unstarted.PauseAfterOperation(target - 1);
    // Every pause's label, in order, the added stop included.
    stepping_labels_.clear();
    std::size_t next_label = 0;
    for (int i = 0; i < total; ++i) {
      if (!unstarted.operations()[static_cast<std::size_t>(i)]->pause_after()) continue;
      if (added_stop && i == target - 1) {
        stepping_labels_.push_back(QStringLiteral("dragged here"));
      } else {
        const auto& labels = stepping_built_->pause_labels;
        stepping_labels_.push_back(next_label < labels.size()
                                       ? QString::fromStdString(labels[next_label])
                                       : QStringLiteral("pause %1").arg(stepping_labels_.size() + 1));
        ++next_label;
      }
    }
    stepping_diagnostics_.backend =
        quantum::ActiveKernelBackend() == quantum::KernelBackend::kSimd ? "simd" : "scalar";
    stepping_diagnostics_.threads = ActiveThreadCount();
    quantum::QuantumSimulator& simulator = *stepping_built_->simulator;
    const Clock::time_point compile_start = Clock::now();
    const quantum::CompiledCircuit& plan = simulator.CompiledPlan();
    stepping_diagnostics_.compile_seconds = SecondsSince(compile_start);
    stepping_diagnostics_.compiled_steps = plan.steps.size();
    for (const quantum::CompiledStep& step : plan.steps) {
      if (step.type == quantum::CompiledStep::Type::kUnitary ||
          step.type == quantum::CompiledStep::Type::kDiagonal) {
        ++stepping_diagnostics_.block_sizes[static_cast<int>(step.qubits.size())];
      }
    }
    if (target > 0) {
      // Straight on to the dragged-to point, through any pauses before it.
      std::function<void()> shown;
      do {
        shown = StepJob();
      } while (!last_step_ended_ && last_next_operation_ < target);
      return shown;
    }
    // Show the initial state first, before anything has run.
    auto snapshot = std::make_shared<StepSnapshot>();
    snapshot->state = simulator.state();
    snapshot->built = stepping_built_;
    snapshot->pause_label = QStringLiteral("initial state");
    snapshot->next_operation = 0;
    return [this, snapshot] { Q_EMIT Paused(snapshot); };
  });
}

void RunController::StepToNextPause() {
  if (!stepping_built_ || busy_) return;
  Launch([this]() -> std::function<void()> { return StepJob(); });
}

void RunController::StopStepping() {
  if (busy_) return;
  stepping_built_.reset();
  stepping_pause_number_ = 0;
}

void RunController::StartConvergence(const Experiment& experiment,
                                     const RunOptions& options) {
  StopStepping();
  Launch([this, experiment, options]() -> std::function<void()> {
    auto report = std::make_shared<ConvergenceReport>(CheckConvergence(
        experiment, options,
        [this](std::size_t point, std::size_t points, std::size_t step, std::size_t steps) {
          PostProgress(point, points, step, steps);
        },
        &cancel_));
    return [this, report] { Q_EMIT ConvergenceFinished(report); };
  });
}

void RunController::StartWatchedAnneal(const Experiment& experiment,
                                       const BuildOptions& options, int samples) {
  StopStepping();
  Launch([this, experiment, options, samples]() -> std::function<void()> {
    const std::vector<SweepPoint> points = ExpandSweeps(experiment);
    BuiltExperiment built = BuildExperiment(experiment, points.front(), options);
    if (!built.problem || !built.schedule) {
      throw ParseError("This program has no anneal to watch", SourceLocation{1, 1});
    }
    quantum::QuantumSimulator& simulator = *built.simulator;
    const quantum::IsingProblem& problem = *built.problem;
    const quantum::AnnealingSchedule& schedule = *built.schedule;
    if (simulator.number_of_qubits() != problem.number_of_spins()) {
      throw ParseError("Watching an anneal needs one qubit per spin and no other qubits",
                       SourceLocation{1, 1});
    }
    // The anneal's operations, and a pause at the end of evenly spaced
    // Trotter steps.
    int first = -1;
    int last = -1;
    for (std::size_t i = 0; i < built.origins.size(); ++i) {
      if (!built.origins[i].from_anneal) continue;
      if (first < 0) first = static_cast<int>(i);
      last = static_cast<int>(i);
    }
    if (first < 0) throw ParseError("The anneal has no operations", SourceLocation{1, 1});
    const int steps = schedule.number_of_steps;
    const int operations_per_step = (last - first + 1) / std::max(1, steps);
    std::vector<int> sample_steps;
    const int wanted = std::max(2, std::min(samples, steps));
    for (int k = 1; k <= wanted; ++k) {
      const int step = static_cast<int>(std::lround(static_cast<double>(k) * steps / wanted));
      if (sample_steps.empty() || step > sample_steps.back()) sample_steps.push_back(step);
    }
    for (int step : sample_steps) {
      const int operation = first + step * operations_per_step - 1;
      if (operation <= last) simulator.PauseAfterOperation(operation);
    }
    ApplyExecutionSettings(built);
    const quantum::IsingProblem::GroundStates ground = problem.FindGroundStates();
    const bool diagonalize = problem.number_of_spins() <= 12;

    auto sample_at = [&](double s) {
      AnnealSample sample;
      sample.s = s;
      sample.driver_strength = schedule.driver_strength(s);
      sample.problem_strength = schedule.problem_strength(s);
      const quantum::QuantumState& state = simulator.state();
      sample.expected_energy = problem.ExpectedEnergy(state);
      for (std::size_t index : ground.states) {
        sample.ground_probability += state.Probability(index);
      }
      sample.instantaneous_overlap = std::numeric_limits<double>::quiet_NaN();
      sample.gap = std::numeric_limits<double>::quiet_NaN();
      if (diagonalize) {
        const LowSpectrum spectrum =
            IsingLowSpectrum(problem, sample.driver_strength, sample.problem_strength);
        std::complex<double> overlap = 0.0;
        for (std::size_t i = 0; i < spectrum.ground_state.size(); ++i) {
          overlap += std::conj(spectrum.ground_state[i]) * state.Amplitude(i);
        }
        sample.instantaneous_overlap = std::norm(overlap);
        sample.gap = spectrum.Gap();
      }
      QMetaObject::invokeMethod(
          this, [this, sample] { Q_EMIT AnnealSampled(sample); }, Qt::QueuedConnection);
    };

    simulator.set_cancel_flag(&cancel_);
    // Where each stop is, from the compiled plan: the last operation the
    // stop follows gives the fraction of the anneal done. This also covers
    // pauses the file itself asks for (pause_every).
    const int anneal_operations = last - first + 1;
    auto fraction_done = [&]() {
      const std::size_t next = simulator.next_step_index();
      if (next == 0) return 0.0;
      int last_run = -1;
      for (int operation : simulator.CompiledPlan().steps[next - 1].source_operations) {
        last_run = std::max(last_run, operation);
      }
      return std::clamp(static_cast<double>(last_run - first + 1) / anneal_operations, 0.0, 1.0);
    };
    if (first == 0) sample_at(0.0);
    double last_sampled = first == 0 ? 0.0 : -1.0;
    quantum::RunStatus status = quantum::RunStatus::kPaused;
    while (status == quantum::RunStatus::kPaused) {
      status = simulator.RunCircuit();
      if (status != quantum::RunStatus::kPaused) break;
      const double s = fraction_done();
      if (s > last_sampled) {
        sample_at(s);
        last_sampled = s;
      }
    }
    // The anneal's last step ends the circuit when nothing follows it.
    if (status == quantum::RunStatus::kFinished && last_sampled < 1.0 &&
        last + 1 == simulator.number_of_operations()) {
      sample_at(1.0);
    }
    simulator.set_cancel_flag(nullptr);
    const bool cancelled = status == quantum::RunStatus::kCancelled;
    return [this, cancelled] { Q_EMIT WatchedAnnealFinished(cancelled); };
  });
}

}  // namespace neqsim::gui
