#include "app/runner.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <string>
#include <utility>

#include "app/analysis.h"
#include "app/estimate.h"
#include "simulator_backend/converter.h"
#include "simulator_backend/kernels.h"

namespace neqsim {

namespace {

using Clock = std::chrono::steady_clock;

double SecondsSince(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

// Names reported by default when the experiment has no `report` line.
const char* const kAnnealMetrics[] = {
    "success_probability", "expected_energy",   "ground_energy",
    "approximation_ratio", "tts99",             "most_likely_energy",
    "most_likely_probability"};

std::string SweepLabel(const SweepPoint& point) {
  std::string text;
  for (const auto& [name, value] : point) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%s = %g", name.c_str(), value);
    text += (text.empty() ? "" : ", ") + std::string(buffer);
  }
  return text;
}

// Runs a built experiment to the end, ignoring pauses.
bool RunToEnd(BuiltExperiment& built, const std::atomic<bool>* cancel,
              const std::function<void(std::size_t, std::size_t)>& progress,
              RunDiagnostics* diagnostics) {
  quantum::QuantumSimulator& simulator = *built.simulator;
  const Clock::time_point compile_start = Clock::now();
  const std::size_t steps = simulator.CompiledPlan().steps.size();
  diagnostics->compile_seconds = SecondsSince(compile_start);
  diagnostics->compiled_steps = steps;
  for (const quantum::CompiledStep& step : simulator.CompiledPlan().steps) {
    if (step.type == quantum::CompiledStep::Type::kUnitary ||
        step.type == quantum::CompiledStep::Type::kDiagonal) {
      ++diagnostics->block_sizes[static_cast<int>(step.qubits.size())];
    }
  }
  simulator.set_cancel_flag(cancel);
  if (progress) simulator.set_progress_callback(progress);
  const Clock::time_point start = Clock::now();
  quantum::RunStatus status = quantum::RunStatus::kPaused;
  while (status == quantum::RunStatus::kPaused) status = simulator.RunCircuit();
  diagnostics->simulate_seconds = SecondsSince(start);
  simulator.set_progress_callback(nullptr);
  simulator.set_cancel_flag(nullptr);
  return status != quantum::RunStatus::kCancelled;
}

}  // namespace

std::vector<std::pair<std::string, std::string>> MetricDescriptions() {
  return {
      {"success_probability",
       "Probability of measuring an optimal (ground-state) assignment"},
      {"expected_energy", "Expected problem energy <H_P> of the final state"},
      {"ground_energy", "Lowest energy of the problem (brute force)"},
      {"approximation_ratio",
       "(E_max - <E>) / (E_max - E_min): 1 at the optimum"},
      {"tts99",
       "Time to solution at 99% confidence: T ln(0.01) / ln(1 - p)"},
      {"most_likely_energy", "Energy of the most likely assignment"},
      {"most_likely_probability",
       "Probability of the most likely assignment"},
      {"norm_drift", "| ||psi|| - 1 | at the end of the run"},
      {"seconds", "Wall-clock time of the simulation"},
  };
}

PointResult AnalyzeFinishedRun(const BuiltExperiment& built,
                               const RunDiagnostics& diagnostics,
                               bool keep_final_state) {
  const Clock::time_point start = Clock::now();
  const quantum::QuantumSimulator& simulator = *built.simulator;
  const quantum::QuantumState& state = simulator.state();
  PointResult result;
  result.point = built.sweep_point;
  result.diagnostics = diagnostics;
  result.diagnostics.qubits = simulator.number_of_qubits();
  result.diagnostics.operations =
      static_cast<std::size_t>(simulator.number_of_operations());
  result.diagnostics.norm_drift = std::abs(state.Norm() - 1.0);
  result.diagnostics.seed = simulator.seed();

  // Mid-circuit records: computational-basis measurements are kept as
  // they are; expectation values are combined into their expect groups.
  std::vector<double> expectation_values;
  for (const quantum::MeasurementResult& record :
       simulator.measurement_results()) {
    if (record.type == quantum::MeasurementResult::Type::kExpectationValue) {
      expectation_values.push_back(record.value);
    } else {
      result.measurements.push_back(record);
    }
  }
  for (const ExpectGroup& group : built.expect_groups) {
    double value = group.constant;
    for (const auto& [index, coefficient] : group.parts) {
      if (index < static_cast<int>(expectation_values.size())) {
        value += coefficient *
                 expectation_values[static_cast<std::size_t>(index)];
      }
    }
    result.expectations.emplace_back(group.label, value);
    result.metrics.emplace_back(group.label, value);
  }
  for (const auto& [label, sum] : built.observables) {
    const double value = sum.Expectation(state);
    result.observables.emplace_back(label, value);
    result.metrics.emplace_back(label, value);
  }
  if (!built.final_measure_qubits.empty()) {
    result.measured_qubits = built.final_measure_qubits;
    result.shots = built.shots;
    // A seed derived from the run's seed, so sampling is reproducible.
    result.counts = SampleCounts(state, built.final_measure_qubits,
                                 built.shots,
                                 simulator.seed() ^ 0x9E3779B97F4A7C15ULL);
  }
  if (built.problem) {
    const quantum::IsingProblem& problem = *built.problem;
    if (problem.number_of_spins() == state.number_of_qubits()) {
      AnnealMetrics metrics;
      metrics.result = quantum::AnalyzeAnnealing(
          problem, problem.FindGroundStates(), state);
      metrics.maximum_energy = MaximumEnergy(problem);
      metrics.approximation_ratio =
          ApproximationRatio(metrics.result.expected_energy,
                             metrics.result.ground_state_energy,
                             metrics.maximum_energy);
      if (built.schedule) {
        metrics.anneal_time = built.schedule->total_time;
        metrics.steps = built.schedule->number_of_steps;
      }
      metrics.tts99 = TimeToSolution99(metrics.anneal_time,
                                       metrics.result.ground_state_probability);
      const std::pair<const char*, double> values[] = {
          {"success_probability", metrics.result.ground_state_probability},
          {"expected_energy", metrics.result.expected_energy},
          {"ground_energy", metrics.result.ground_state_energy},
          {"approximation_ratio", metrics.approximation_ratio},
          {"tts99", metrics.tts99},
          {"most_likely_energy", metrics.result.most_likely_energy},
          {"most_likely_probability", metrics.result.most_likely_probability},
      };
      for (const auto& [name, value] : values) {
        result.metrics.emplace_back(name, value);
      }
      result.anneal = metrics;
    } else {
      // The problem acts on part of a larger register: report the energy.
      result.metrics.emplace_back("expected_energy",
                                  std::numeric_limits<double>::quiet_NaN());
    }
  }
  result.metrics.emplace_back("norm_drift", result.diagnostics.norm_drift);
  result.metrics.emplace_back("seconds", result.diagnostics.simulate_seconds);

  // A `report` line keeps only the listed metrics (in its order).
  if (!built.report.empty()) {
    std::vector<std::pair<std::string, double>> kept;
    for (const std::string& name : built.report) {
      for (const auto& metric : result.metrics) {
        if (metric.first == name) kept.push_back(metric);
      }
    }
    result.metrics = std::move(kept);
  }
  if (keep_final_state) result.final_state = state;
  result.diagnostics.analysis_seconds = SecondsSince(start);
  return result;
}

ExperimentResults RunExperiment(const Experiment& experiment,
                                const RunOptions& options,
                                const RunProgress& progress,
                                const std::atomic<bool>* cancel) {
  const Clock::time_point start = Clock::now();
  ExperimentResults results;
  const std::vector<SweepPoint> points = ExpandSweeps(experiment);

  // Report names that match nothing are probably typos.
  if (!experiment.report.empty()) {
    std::vector<std::string> known;
    for (const auto& [name, description] : MetricDescriptions()) {
      known.push_back(name);
    }
    for (const std::string& name : experiment.report) {
      if (std::find(known.begin(), known.end(), name) == known.end()) {
        Diagnostic warning;
        warning.severity = Diagnostic::Severity::kWarning;
        warning.message = "report: '" + name +
                          "' is not a built-in metric; it is reported only "
                          "if an expect or observe has that label";
        results.warnings.push_back(warning);
      }
    }
  }

  for (std::size_t index = 0; index < points.size(); ++index) {
    if (cancel != nullptr && cancel->load()) {
      results.cancelled = true;
      break;
    }
    const Clock::time_point build_start = Clock::now();
    BuildOptions build = options.build;
    if (index < options.point_seeds.size()) {
      build.seed_override = options.point_seeds[index];
    }
    BuiltExperiment built = BuildExperiment(experiment, points[index], build);
    RunDiagnostics diagnostics;
    diagnostics.build_seconds = SecondsSince(build_start);
    ApplyExecutionSettings(built);
    diagnostics.backend =
        quantum::ActiveKernelBackend() == quantum::KernelBackend::kSimd
            ? "simd"
            : "scalar";
    diagnostics.threads = ActiveThreadCount();
    const std::size_t total_points = points.size();
    auto step_progress = [&](std::size_t step, std::size_t steps) {
      if (progress) progress(index, total_points, step, steps);
    };
    if (!RunToEnd(built, cancel, step_progress, &diagnostics)) {
      results.cancelled = true;
      break;
    }
    const bool keep = options.keep_final_state && index + 1 == points.size();
    results.points.push_back(AnalyzeFinishedRun(built, diagnostics, keep));
  }
  if (!experiment.statistics_over.empty()) {
    ComputeStatistics(experiment.statistics_over, &results);
  }
  results.total_seconds = SecondsSince(start);
  return results;
}

void ComputeStatistics(const std::string& over, ExperimentResults* results) {
  // Group points by every sweep value except `over`.
  std::map<std::string, std::pair<SweepPoint, std::vector<const PointResult*>>>
      groups;
  std::vector<std::string> order;
  for (const PointResult& point : results->points) {
    SweepPoint group;
    for (const auto& entry : point.point) {
      if (entry.first != over) group.push_back(entry);
    }
    const std::string key = SweepLabel(group);
    if (!groups.count(key)) order.push_back(key);
    groups[key].first = group;
    groups[key].second.push_back(&point);
  }
  results->statistics.clear();
  for (const std::string& key : order) {
    const auto& [group, members] = groups[key];
    std::vector<std::string> metric_names;
    for (const auto& metric : members.front()->metrics) {
      metric_names.push_back(metric.first);
    }
    for (const std::string& name : metric_names) {
      std::vector<double> values;
      for (const PointResult* point : members) {
        for (const auto& metric : point->metrics) {
          if (metric.first == name && std::isfinite(metric.second)) {
            values.push_back(metric.second);
          }
        }
      }
      if (values.empty()) continue;
      const Interval interval = BootstrapMedian(values);
      results->statistics.push_back({group, name, interval.estimate,
                                     interval.low, interval.high,
                                     static_cast<int>(values.size())});
    }
  }
}

ConvergenceReport CheckConvergence(const Experiment& experiment,
                                   const RunOptions& options,
                                   const RunProgress& progress,
                                   const std::atomic<bool>* cancel) {
  ConvergenceReport report;
  const std::vector<SweepPoint> points = ExpandSweeps(experiment);
  const SweepPoint& point = points.front();

  BuildOptions normal = options.build;
  BuildOptions reference = options.build;
  bool scalar_reference = false;
  if (experiment.HasAnneal()) {
    reference.steps_multiplier = normal.steps_multiplier * 2.0;
  } else {
    scalar_reference = true;
    report.tolerance = 1e-10;
  }

  std::vector<PointResult> runs;
  for (int pass = 0; pass < 2; ++pass) {
    BuiltExperiment built =
        BuildExperiment(experiment, point, pass == 0 ? normal : reference);
    // Both runs use the same seed, so random initial states and
    // mid-circuit measurements agree.
    if (pass == 0) reference.seed_override = built.simulator->seed();
    if (pass == 1 && scalar_reference) {
      built.backend = "scalar";
      quantum::ConverterOptions unfused;
      unfused.fuse_gates = false;
      unfused.use_diagonal_kernel = false;
      unfused.drop_identities = false;
      built.simulator->set_converter_options(unfused);
    }
    RunDiagnostics diagnostics;
    ApplyExecutionSettings(built);
    auto step_progress = [&](std::size_t step, std::size_t steps) {
      if (progress) progress(static_cast<std::size_t>(pass), 2, step, steps);
    };
    if (!RunToEnd(built, cancel, step_progress, &diagnostics)) {
      report.cancelled = true;
      return report;
    }
    if (pass == 0 && built.schedule) {
      char text[96];
      std::snprintf(text, sizeof(text), "%d vs %d Trotter steps",
                    built.schedule->number_of_steps,
                    built.schedule->number_of_steps * 2);
      report.comparison = text;
    }
    runs.push_back(AnalyzeFinishedRun(built, diagnostics, true));
  }
  if (scalar_reference) {
    report.comparison =
        "SIMD with fusion vs scalar kernels without fusion (independent "
        "code paths)";
  }
  // Derived (tts99) and discrete (most likely ...) metrics are shown but
  // not judged: they can jump when the measured quantities barely move.
  const std::vector<std::string> not_judged = {
      "tts99", "most_likely_energy", "most_likely_probability",
      "ground_energy"};
  for (const auto& [name, value] : runs[0].metrics) {
    if (name == "seconds" || name == "norm_drift") continue;
    for (const auto& [other_name, other_value] : runs[1].metrics) {
      if (other_name != name) continue;
      ConvergenceRow row{name, value, other_value};
      report.rows.push_back(row);
      const bool judged = std::find(not_judged.begin(), not_judged.end(),
                                    name) == not_judged.end();
      if (judged && std::isfinite(row.Difference()) &&
          std::abs(row.Difference()) >
              report.tolerance * std::max(1.0, std::abs(other_value))) {
        report.converged = false;
      }
    }
  }
  report.state_distance = PhaseInsensitiveDistance(*runs[0].final_state,
                                                   *runs[1].final_state);
  // A circuit must reproduce its state through the independent code path;
  // an anneal is judged on its metrics, since its state moves with M.
  if (scalar_reference && report.state_distance > 1e-9) {
    report.converged = false;
  }
  return report;
}

}  // namespace neqsim
