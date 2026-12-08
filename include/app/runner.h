// Runs experiments and collects everything a researcher reports: results
// per sweep point, numerical diagnostics, statistics over instance sets,
// and the convergence check.

#ifndef NEQSIM_APP_RUNNER_H_
#define NEQSIM_APP_RUNNER_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/builder.h"
#include "app/experiment.h"
#include "simulator_backend/annealing.h"
#include "simulator_backend/observable.h"
#include "simulator_backend/qubit.h"

namespace neqsim {

// How a run went numerically and what it cost.
struct RunDiagnostics {
  int qubits = 0;
  std::size_t operations = 0;
  std::size_t compiled_steps = 0;
  std::map<int, int> block_sizes;  // Qubits per fused block -> count.
  double norm_drift = 0.0;         // | ||psi|| - 1 | at the end.
  double build_seconds = 0.0;
  double compile_seconds = 0.0;
  double simulate_seconds = 0.0;
  double analysis_seconds = 0.0;
  std::string backend;  // "simd" or "scalar".
  int threads = 1;
  std::uint64_t seed = 0;
};

// Annealing outcome with the derived metrics.
struct AnnealMetrics {
  quantum::AnnealingResult result;
  double maximum_energy = 0.0;
  double approximation_ratio = 0.0;
  double anneal_time = 0.0;
  int steps = 0;
  double tts99 = 0.0;  // Infinite if the ground state is never found.
};

// Everything one sweep point produced.
struct PointResult {
  SweepPoint point;
  std::vector<quantum::MeasurementResult> measurements;  // Mid-circuit.
  std::vector<std::pair<std::string, double>> expectations;  // expect
  std::vector<std::pair<std::string, double>> observables;   // observe
  std::vector<int> measured_qubits;                          // measure ...
  int shots = 0;
  std::vector<std::pair<std::size_t, int>> counts;  // Outcome -> count.
  std::optional<AnnealMetrics> anneal;
  // Every reported number, name -> value, in a stable order; what tables,
  // plots and CSV files show.
  std::vector<std::pair<std::string, double>> metrics;
  RunDiagnostics diagnostics;
  std::optional<quantum::QuantumState> final_state;  // Last point only.
};

// Median and 95% bootstrap interval of one metric over instances.
struct StatisticsRow {
  SweepPoint group;  // The other sweep variables' values.
  std::string metric;
  double median = 0.0;
  double low = 0.0;
  double high = 0.0;
  int count = 0;
};

struct ExperimentResults {
  std::vector<PointResult> points;
  std::vector<StatisticsRow> statistics;
  std::vector<Diagnostic> warnings;
  bool cancelled = false;
  double total_seconds = 0.0;
};

// Called as a run progresses: point index (0-based), number of points,
// compiled steps done in this point, and its total.
using RunProgress = std::function<void(std::size_t point, std::size_t points,
                                       std::size_t step, std::size_t steps)>;

struct RunOptions {
  BuildOptions build;
  // Keep the final state of the last point (for inspection and export).
  bool keep_final_state = true;
  // Seed for each sweep point, in order (reruns of a record); when empty,
  // the file's seed or a random one is used.
  std::vector<std::uint64_t> point_seeds;
};

// Builds and runs every sweep point in order. Stops early (and sets
// `cancelled`) when `*cancel` becomes true. Throws ParseError if a point
// cannot be built.
ExperimentResults RunExperiment(const Experiment& experiment,
                                const RunOptions& options,
                                const RunProgress& progress = nullptr,
                                const std::atomic<bool>* cancel = nullptr);

// The results of a built experiment whose simulator has finished running
// (used by the desktop app, which steps through pauses itself).
PointResult AnalyzeFinishedRun(const BuiltExperiment& built,
                               const RunDiagnostics& diagnostics,
                               bool keep_final_state);

// Fills in the statistics of `results` over the sweep variable `over`.
void ComputeStatistics(const std::string& over, ExperimentResults* results);

// Metric names available to `report` and their meaning.
std::vector<std::pair<std::string, std::string>> MetricDescriptions();

// One row of the convergence check: a metric at the normal setting and at
// the reference setting.
struct ConvergenceRow {
  std::string metric;
  double value = 0.0;
  double reference = 0.0;
  double Difference() const { return reference - value; }
};

struct ConvergenceReport {
  // What was compared, e.g. "200 vs 400 Trotter steps".
  std::string comparison;
  std::vector<ConvergenceRow> rows;
  double state_distance = 0.0;  // min over phase ||psi - e^{iφ} psi_ref||.
  bool converged = true;        // Every difference below the tolerance.
  double tolerance = 1e-3;
  bool cancelled = false;
};

// Checks the first sweep point. Anneals are rerun with twice the Trotter
// steps; circuits are rerun with the scalar kernels and fusion off, an
// independent code path, and must agree to 1e-10.
ConvergenceReport CheckConvergence(const Experiment& experiment,
                                   const RunOptions& options,
                                   const RunProgress& progress = nullptr,
                                   const std::atomic<bool>* cancel = nullptr);

}  // namespace neqsim

#endif  // NEQSIM_APP_RUNNER_H_
