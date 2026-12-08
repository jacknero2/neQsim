#include "app/estimate.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#ifdef _OPENMP
#include <omp.h>
#endif

#include "app/platform.h"
#include "simulator_backend/converter.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/kernels.h"

namespace neqsim {

namespace {

// Relative cost of one pass of a dense k-qubit block (index k), as a
// multiple of a 1-qubit pass. Measured with build/release/bin/benchmark on
// 2^24 amplitudes (see README, Performance).
constexpr double kSimdParallel[] = {0, 1.0, 1.07, 1.17, 1.35, 1.55};
constexpr double kSimdSerial[] = {0, 1.0, 1.3, 1.85, 3.3, 6.0};
constexpr double kScalarParallel[] = {0, 1.0, 1.07, 1.2, 1.6, 2.6};
constexpr double kScalarSerial[] = {0, 1.0, 1.8, 4.2, 7.6, 15.2};

// Largest rotation per Trotter step (radians) before the estimate warns.
constexpr double kCoarseTrotterAngle = 0.5;

double DenseCost(int qubits, bool simd, bool parallel) {
  const double* table = simd ? (parallel ? kSimdParallel : kSimdSerial)
                             : (parallel ? kScalarParallel : kScalarSerial);
  if (qubits <= 5) return table[std::max(qubits, 1)];
  return table[5] * std::pow(parallel ? 1.8 : 2.1, qubits - 5);
}

}  // namespace

int ActiveThreadCount() {
#ifdef _OPENMP
  return omp_get_max_threads();
#else
  return 1;
#endif
}

std::string ApplyExecutionSettings(const BuiltExperiment& built) {
  quantum::KernelBackend backend =
      quantum::SimdKernelsAvailable() ? quantum::KernelBackend::kSimd
                                      : quantum::KernelBackend::kScalar;
  if (built.backend == "scalar") backend = quantum::KernelBackend::kScalar;
  quantum::SetKernelBackend(backend);
#ifdef _OPENMP
  static const int kAllThreads = omp_get_num_procs();
  omp_set_num_threads(built.threads > 0 ? built.threads : kAllThreads);
#endif
  const int threads = ActiveThreadCount();
  return std::string(backend == quantum::KernelBackend::kSimd ? "SIMD"
                                                               : "scalar") +
         ", " + std::to_string(threads) + " thread" +
         (threads == 1 ? "" : "s");
}

double SecondsPerAmplitudePass() {
  static std::mutex mutex;
  static std::map<std::pair<int, int>, double> cache;
  const std::pair<int, int> key(
      static_cast<int>(quantum::ActiveKernelBackend()), ActiveThreadCount());
  std::lock_guard<std::mutex> lock(mutex);
  const auto found = cache.find(key);
  if (found != cache.end()) return found->second;
  // Time a few passes of a 1-qubit gate over 2^20 amplitudes (16 MiB).
  constexpr int kQubits = 20;
  quantum::QuantumState state(kQubits);
  const quantum::Matrix matrix = quantum::Gate::Hadamard().matrix();
  double best = 1e9;
  for (int repetition = 0; repetition < 4; ++repetition) {
    const auto start = std::chrono::steady_clock::now();
    quantum::ApplyMatrix(matrix, {kQubits / 2}, &state);
    const double seconds = std::chrono::duration<double>(
                               std::chrono::steady_clock::now() - start)
                               .count();
    if (repetition > 0) best = std::min(best, seconds);  // Skip warm-up.
  }
  const double per_amplitude = best / static_cast<double>(1u << kQubits);
  cache[key] = per_amplitude;
  return per_amplitude;
}

CostEstimate EstimateCost(BuiltExperiment& built, std::size_t sweep_points) {
  CostEstimate estimate;
  const quantum::KernelBackend saved_backend = quantum::ActiveKernelBackend();
  const int saved_threads = ActiveThreadCount();
  ApplyExecutionSettings(built);

  quantum::QuantumSimulator& simulator = *built.simulator;
  estimate.qubits = simulator.number_of_qubits();
  estimate.sweep_points = sweep_points;
  const double dimension =
      std::ldexp(1.0, estimate.qubits);  // 2^n amplitudes.
  estimate.state_bytes =
      static_cast<std::uint64_t>(dimension) * sizeof(quantum::Complex);
  // The simulator keeps the initial and the current state; probabilities
  // and sampling add about one more state's worth (doubles, not complex).
  estimate.memory_needed = estimate.state_bytes * 5 / 2;
  estimate.memory_available = AvailableMemoryBytes();
  if (estimate.memory_available > 0 &&
      estimate.memory_needed > estimate.memory_available) {
    estimate.fits_in_memory = false;
    estimate.refusal = "This run needs about " +
                       FormatBytes(estimate.memory_needed) + " for " +
                       std::to_string(estimate.qubits) +
                       " qubits, but only " +
                       FormatBytes(estimate.memory_available) +
                       " of memory is available";
  }

  estimate.operations =
      static_cast<std::size_t>(simulator.number_of_operations());
  const bool simd =
      quantum::ActiveKernelBackend() == quantum::KernelBackend::kSimd;
  estimate.backend = simd ? "simd" : "scalar";
  estimate.threads = ActiveThreadCount();
  const bool parallel = estimate.threads > 1 && estimate.qubits >= 15;

  double passes = 0.0;
  if (estimate.fits_in_memory) {
    const quantum::CompiledCircuit& plan = simulator.CompiledPlan();
    estimate.compiled_steps = plan.steps.size();
    for (const quantum::CompiledStep& step : plan.steps) {
      const int k = static_cast<int>(step.qubits.size());
      switch (step.type) {
        case quantum::CompiledStep::Type::kUnitary:
          ++estimate.block_sizes[k];
          passes += DenseCost(k, simd, parallel);
          break;
        case quantum::CompiledStep::Type::kDiagonal:
          ++estimate.block_sizes[k];
          ++estimate.diagonal_steps;
          passes += 0.95;
          break;
        case quantum::CompiledStep::Type::kMeasurement:
          passes += 3.0;
          break;
        case quantum::CompiledStep::Type::kExpectationValue:
          passes += 2.0 + std::ldexp(1.0, std::min(k, 8)) / 4.0;
          break;
      }
    }
  }
  // Annealing analysis: energies of every basis state (ground states,
  // expected energy, maximum energy), about (n + couplings) / 4 passes each.
  if (built.problem) {
    passes += 3.0 *
              (built.problem->number_of_spins() +
               static_cast<double>(built.problem->couplings().size())) /
              4.0;
  }
  passes += static_cast<double>(built.observables.size()) * 2.0;
  if (estimate.fits_in_memory && passes > 0.0) {
    estimate.seconds_per_point = passes * dimension * SecondsPerAmplitudePass();
  }
  estimate.total_seconds =
      estimate.seconds_per_point * static_cast<double>(sweep_points);

  // Coarse Trotter steps make the circuit a poor approximation.
  if (built.schedule && built.problem) {
    double largest_coefficient = 0.0;
    for (double field : built.problem->fields()) {
      largest_coefficient = std::max(largest_coefficient, std::abs(field));
    }
    for (const quantum::Coupling& coupling : built.problem->couplings()) {
      largest_coefficient =
          std::max(largest_coefficient, std::abs(coupling.strength));
    }
    const double time_step = built.schedule->time_step();
    double largest_angle = 0.0;
    for (int i = 0; i <= 200; ++i) {
      const double s = i / 200.0;
      largest_angle = std::max(
          {largest_angle,
           2.0 * std::abs(built.schedule->driver_strength(s)) * time_step,
           2.0 * std::abs(built.schedule->problem_strength(s)) * time_step *
               largest_coefficient});
    }
    if (largest_angle > kCoarseTrotterAngle) {
      char text[200];
      std::snprintf(text, sizeof(text),
                    "Coarse Trotter steps: the largest rotation per step is "
                    "%.2f rad. Use more steps, and check with Run > "
                    "Convergence check.",
                    largest_angle);
      estimate.warnings.push_back(text);
    }
  }
  if (estimate.qubits > 24 && estimate.fits_in_memory) {
    estimate.warnings.push_back("Large register: " +
                                FormatBytes(estimate.memory_needed) +
                                " of memory will be used");
  }

  quantum::SetKernelBackend(saved_backend);
#ifdef _OPENMP
  omp_set_num_threads(saved_threads);
#else
  (void)saved_threads;
#endif
  return estimate;
}

std::string CostEstimate::Summary() const {
  std::string text = std::to_string(qubits) + " qubit" +
                     (qubits == 1 ? "" : "s") + " · " +
                     FormatBytes(state_bytes) + " state";
  if (!fits_in_memory) return text + " · does not fit in memory";
  text += " · " + std::to_string(compiled_steps) + " fused step" +
          (compiled_steps == 1 ? "" : "s");
  const std::string time = seconds_per_point < 1e-3
                               ? std::string("under 1 ms")
                               : "~" + FormatSeconds(seconds_per_point);
  text += " · " + time;
  if (sweep_points > 1) {
    text += " × " + std::to_string(sweep_points) + " points ≈ " +
            FormatSeconds(total_seconds);
  }
  text += " · " + std::string(backend == "simd" ? "SIMD" : "scalar") + ", " +
          std::to_string(threads) + " thread" + (threads == 1 ? "" : "s");
  return text;
}

}  // namespace neqsim
