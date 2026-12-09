#include "app/self_test.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>
#include <string>
#include <vector>

#include "app/analysis.h"
#include "app/estimate.h"
#include "simulator_backend/annealing.h"
#include "simulator_backend/converter.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/kernels.h"
#include "simulator_backend/observable.h"
#include "simulator_backend/pauli_sum.h"
#include "simulator_backend/quantum_simulator.h"
#include "simulator_backend/qubit.h"

namespace neqsim {

namespace {

using quantum::Complex;
using quantum::Gate;
using quantum::Matrix;
using quantum::QuantumSimulator;
using quantum::QuantumState;

constexpr double kPi = std::numbers::pi;

// printf-style formatting of numbers for the result details.
template <typename... Numbers>
std::string Format(const char* format, Numbers... numbers) {
  char buffer[320];
  std::snprintf(buffer, sizeof(buffer), format, static_cast<double>(numbers)...);
  return buffer;
}

QuantumState RandomState(int qubits, std::mt19937_64& generator) {
  std::normal_distribution<double> normal;
  quantum::StateVector amplitudes(std::size_t{1}
                                  << static_cast<std::size_t>(qubits));
  for (Complex& amplitude : amplitudes) {
    amplitude = Complex(normal(generator), normal(generator));
  }
  return QuantumState(amplitudes);
}

Matrix RandomMatrix(std::size_t dimension, std::mt19937_64& generator) {
  std::normal_distribution<double> normal;
  Matrix matrix(dimension, dimension);
  for (std::size_t i = 0; i < dimension; ++i) {
    for (std::size_t j = 0; j < dimension; ++j) {
      matrix(i, j) = Complex(normal(generator), normal(generator));
    }
  }
  return matrix;
}

// The full 2^n x 2^n operator of `gate` on `qubits`, by brute force.
Matrix FullOperator(const Matrix& gate, const std::vector<int>& qubits,
                    int n) {
  const std::size_t dimension = std::size_t{1} << static_cast<std::size_t>(n);
  const std::size_t k = qubits.size();
  Matrix full(dimension, dimension);
  for (std::size_t row = 0; row < dimension; ++row) {
    for (std::size_t column = 0; column < dimension; ++column) {
      bool others_match = true;
      std::size_t local_row = 0;
      std::size_t local_column = 0;
      for (int q = 0; q < n; ++q) {
        const std::size_t shift = static_cast<std::size_t>(n - 1 - q);
        const std::size_t row_bit = (row >> shift) & 1U;
        const std::size_t column_bit = (column >> shift) & 1U;
        const auto position = std::find(qubits.begin(), qubits.end(), q);
        if (position == qubits.end()) {
          if (row_bit != column_bit) others_match = false;
          continue;
        }
        const std::size_t local_shift =
            k - 1 - static_cast<std::size_t>(position - qubits.begin());
        local_row |= row_bit << local_shift;
        local_column |= column_bit << local_shift;
      }
      if (others_match) full(row, column) = gate(local_row, local_column);
    }
  }
  return full;
}

double MaximumDifference(const quantum::StateVector& a,
                         const quantum::StateVector& b) {
  double worst = 0.0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    worst = std::max(worst, std::abs(a[i] - b[i]));
  }
  return worst;
}

SelfTestResult CheckKernels() {
  SelfTestResult result{"Kernels against brute-force matrices", true, "", 0};
  std::mt19937_64 generator(1);
  constexpr int kQubits = 6;
  const std::vector<std::vector<int>> sets = {
      {0}, {5}, {2, 4}, {5, 0}, {1, 3, 5}, {4, 0, 2, 3}, {0, 1, 2, 3, 4}};
  double worst = 0.0;
  const quantum::KernelBackend saved = quantum::ActiveKernelBackend();
  std::vector<quantum::KernelBackend> backends = {
      quantum::KernelBackend::kScalar};
  if (quantum::SimdKernelsAvailable()) {
    backends.push_back(quantum::KernelBackend::kSimd);
  }
  for (quantum::KernelBackend backend : backends) {
    quantum::SetKernelBackend(backend);
    for (const std::vector<int>& qubits : sets) {
      const Matrix matrix = RandomMatrix(std::size_t{1} << qubits.size(),
                                         generator);
      QuantumState state = RandomState(kQubits, generator);
      const quantum::StateVector expected =
          FullOperator(matrix, qubits, kQubits) * state.amplitudes();
      quantum::ApplyMatrix(matrix, qubits, &state);
      worst = std::max(worst,
                       MaximumDifference(state.amplitudes(), expected));
    }
  }
  quantum::SetKernelBackend(saved);
  result.passed = worst < 1e-12;
  result.detail = Format("largest difference %.1e over %g kernel cases", worst,
                         static_cast<double>(sets.size() * backends.size()));
  return result;
}

// Grover search for one marked item among 2^5, with a 5-controlled Z.
SelfTestResult CheckGrover() {
  SelfTestResult result{"Grover search against sin²((2k+1)θ)", true, "", 0};
  constexpr int kQubits = 5;
  constexpr std::size_t kMarked = 19;
  const int iterations = 4;
  QuantumSimulator simulator(1);
  simulator.AddQubits(kQubits, quantum::InitialState::kZero);
  std::vector<int> all;
  for (int q = 0; q < kQubits; ++q) all.push_back(q);
  auto controlled_z = [&]() {
    simulator.AddGate(Gate::Controlled(Gate::PauliZ(), kQubits - 1), all);
  };
  auto flip_zeros = [&](std::size_t pattern) {
    for (int q = 0; q < kQubits; ++q) {
      if (!((pattern >> (kQubits - 1 - q)) & 1U)) simulator.AddGate("X", {q});
    }
  };
  for (int q = 0; q < kQubits; ++q) simulator.AddGate("H", {q});
  for (int k = 0; k < iterations; ++k) {
    flip_zeros(kMarked);
    controlled_z();
    flip_zeros(kMarked);
    for (int q = 0; q < kQubits; ++q) simulator.AddGate("H", {q});
    flip_zeros(0);
    controlled_z();
    flip_zeros(0);
    for (int q = 0; q < kQubits; ++q) simulator.AddGate("H", {q});
  }
  simulator.RunCircuit();
  const double theta = std::asin(1.0 / std::sqrt(32.0));
  const double expected = std::pow(std::sin((2 * iterations + 1) * theta), 2);
  const double probability = simulator.state().Probability(kMarked);
  result.passed = std::abs(probability - expected) < 1e-10;
  result.detail = Format("P(marked) = %.12f, theory %.12f", probability,
                         expected);
  return result;
}

// Phase estimation of e^{2πi·5/16} with 4 counting qubits: exact.
SelfTestResult CheckPhaseEstimation() {
  SelfTestResult result{"Phase estimation of an exact phase", true, "", 0};
  constexpr int kCounting = 4;
  const double phase = 5.0 / 16.0;
  QuantumSimulator simulator(1);
  simulator.AddQubits(kCounting, quantum::InitialState::kZero);
  simulator.AddQubits(1, quantum::InitialState::kOne);
  for (int q = 0; q < kCounting; ++q) simulator.AddGate("H", {q});
  for (int q = 0; q < kCounting; ++q) {
    const double power = std::ldexp(1.0, kCounting - 1 - q);
    simulator.AddGate(Gate::ControlledPhase(2 * kPi * phase * power),
                      {q, kCounting});
  }
  // Inverse QFT on the counting register: the QFT (H on q_j, then phases
  // controlled by later qubits, then a bit-reversing swap) run backwards
  // with conjugate phases.
  for (int q = 0; q < kCounting / 2; ++q) {
    simulator.AddGate("SWAP", {q, kCounting - 1 - q});
  }
  for (int j = kCounting - 1; j >= 0; --j) {
    for (int m = kCounting - 1; m > j; --m) {
      simulator.AddGate(Gate::ControlledPhase(-kPi / std::ldexp(1.0, m - j)),
                        {m, j});
    }
    simulator.AddGate("H", {j});
  }
  simulator.RunCircuit();
  // Readout 5 (0101) on the counting register, target still |1>.
  const double probability = simulator.state().Probability((5u << 1) | 1u);
  result.passed = std::abs(probability - 1.0) < 1e-10;
  result.detail = Format("P(readout = 5/16) = %.12f (exact: 1)", probability);
  return result;
}

SelfTestResult CheckLandauZener() {
  SelfTestResult result{"Landau–Zener transition probability", true, "", 0};
  constexpr double kHalfDuration = 40.0;
  const double rate = 2.0;
  quantum::IsingProblem spin(1);
  spin.AddField(0, 1.0);
  quantum::AnnealingSchedule schedule;
  schedule.total_time = 2 * kHalfDuration;
  schedule.number_of_steps = 16000;
  schedule.driver_strength = [](double) { return 0.5; };
  schedule.problem_strength = [rate](double s) {
    return rate * kHalfDuration * (2 * s - 1) / 2;
  };
  QuantumSimulator simulator(1);
  simulator.AddQubits(1, quantum::InitialState::kZero);
  quantum::AddAnnealingCircuit(spin, schedule, {0}, &simulator);
  simulator.RunCircuit();
  const double simulated = simulator.state().Probability(0);
  const double theory = std::exp(-kPi / (2 * rate));
  result.passed = std::abs(simulated - theory) < 0.02;
  result.detail = Format("P = %.4f, formula %.4f (finite sweep: within 0.02)",
                         simulated, theory);
  return result;
}

SelfTestResult CheckTrotterRates() {
  SelfTestResult result{"Trotter error rates (first and second order)", true,
                        "", 0};
  std::mt19937_64 generator(5);
  quantum::IsingProblem problem =
      quantum::IsingProblem::RandomSpinGlass(4, generator);
  problem.AddField(0, 0.3);
  const quantum::Observable driver =
      quantum::IsingProblem::DriverObservable(4);
  const quantum::Observable target = problem.ToObservable();
  auto error_at = [&](int steps, quantum::TrotterOrder order) {
    quantum::AnnealingSchedule schedule;
    schedule.total_time = 2.0;
    schedule.number_of_steps = steps;
    schedule.trotter_order = order;
    QuantumSimulator trotter(1);
    trotter.AddQubits(4, quantum::InitialState::kPlus);
    quantum::AddAnnealingCircuit(problem, schedule, {0, 1, 2, 3}, &trotter);
    trotter.RunCircuit();
    QuantumSimulator exact(1);
    exact.AddQubits(4, quantum::InitialState::kPlus);
    for (int step = 1; step <= steps; ++step) {
      const double s = schedule.StepMidpoint(step);
      exact.AddGate(Gate::Evolution((1 - s) * driver + s * target,
                                    schedule.time_step()),
                    {0, 1, 2, 3});
    }
    exact.RunCircuit();
    const double overlap = std::abs(quantum::InnerProduct(
        trotter.state().amplitudes(), exact.state().amplitudes()));
    return std::sqrt(std::max(0.0, 2 - 2 * overlap));
  };
  const double first_coarse = error_at(16, quantum::TrotterOrder::kFirst);
  const double first_fine = error_at(32, quantum::TrotterOrder::kFirst);
  const double second_coarse = error_at(16, quantum::TrotterOrder::kSecond);
  const double second_fine = error_at(32, quantum::TrotterOrder::kSecond);
  const double first = first_coarse / first_fine;
  const double second = second_coarse / second_fine;
  result.passed = std::abs(first - 2) < 0.3 && std::abs(second - 4) < 0.6;
  result.detail = Format(
      "doubling M divides the error by %.2f (first order, expect 2: %.2e to "
      "%.2e) and %.2f (second order, expect 4: %.2e to %.2e)",
      first, first_coarse, first_fine, second, second_coarse, second_fine);
  if (!result.passed) {
    // Locate the fault: the states themselves, the distance measured two
    // ways, the reference built from the schedule's own functions, and
    // the problem.
    quantum::AnnealingSchedule schedule;
    schedule.total_time = 2.0;
    schedule.number_of_steps = 16;
    QuantumSimulator trotter(1);
    trotter.AddQubits(4, quantum::InitialState::kPlus);
    quantum::AddAnnealingCircuit(problem, schedule, {0, 1, 2, 3}, &trotter);
    trotter.RunCircuit();
    QuantumSimulator by_operators(1);
    QuantumSimulator by_schedule(1);
    by_operators.AddQubits(4, quantum::InitialState::kPlus);
    by_schedule.AddQubits(4, quantum::InitialState::kPlus);
    for (int step = 1; step <= 16; ++step) {
      const double s = schedule.StepMidpoint(step);
      by_operators.AddGate(
          Gate::Evolution((1 - s) * driver + s * target, schedule.time_step()),
          {0, 1, 2, 3});
      by_schedule.AddGate(
          Gate::Evolution(schedule.driver_strength(s) * driver +
                              schedule.problem_strength(s) * target,
                          schedule.time_step()),
          {0, 1, 2, 3});
    }
    // The same reference again, the reference with fusion off, and the
    // product of the step matrices applied by plain matrix arithmetic.
    QuantumSimulator again(1);
    QuantumSimulator unfused(1);
    again.AddQubits(4, quantum::InitialState::kPlus);
    unfused.AddQubits(4, quantum::InitialState::kPlus);
    quantum::ConverterOptions no_fusion;
    no_fusion.fuse_gates = false;
    unfused.set_converter_options(no_fusion);
    quantum::StateVector plain = QuantumState(4).amplitudes();
    for (std::size_t i = 0; i < plain.size(); ++i) plain[i] = 0.25;
    for (int step = 1; step <= 16; ++step) {
      const double s = schedule.StepMidpoint(step);
      const Gate gate =
          Gate::Evolution((1 - s) * driver + s * target, schedule.time_step());
      again.AddGate(gate, {0, 1, 2, 3});
      unfused.AddGate(gate, {0, 1, 2, 3});
      plain = gate.matrix() * plain;
    }
    by_operators.RunCircuit();
    by_schedule.RunCircuit();
    again.RunCircuit();
    unfused.RunCircuit();
    const QuantumState plain_state(plain);
    const QuantumState& t = trotter.state();
    const QuantumState& e = by_operators.state();
    result.detail += Format(
        "; M = 16, second order: norms %.6f and %.6f, |<t|e>| = %.6f, "
        "direct distance %.3e, reference built from the schedule differs by "
        "%.3e",
        t.Norm(), e.Norm(),
        std::abs(quantum::InnerProduct(t.amplitudes(), e.amplitudes())),
        PhaseInsensitiveDistance(t, e),
        PhaseInsensitiveDistance(e, by_schedule.state()));
    result.detail += Format(
        "; reference built twice differs by %.3e, unfused by %.3e; plain "
        "matrix product differs from the reference by %.3e, from the "
        "unfused reference by %.3e, from the Trotter state by %.3e; threads %.0f",
        PhaseInsensitiveDistance(e, again.state()),
        PhaseInsensitiveDistance(e, unfused.state()),
        PhaseInsensitiveDistance(plain_state, e),
        PhaseInsensitiveDistance(plain_state, unfused.state()),
        PhaseInsensitiveDistance(plain_state, t), ActiveThreadCount());
    result.detail += "; problem: " + problem.ToString();
  }
  return result;
}

SelfTestResult CheckPauliSums() {
  SelfTestResult result{"Sparse observables against dense matrices", true, "",
                        0};
  std::mt19937_64 generator(9);
  const QuantumState state = RandomState(6, generator);
  quantum::PauliSum sum;
  sum.AddTerm(0.7, "XYZ", {0, 2, 5});
  sum.AddTerm(-1.1, "ZZ", {1, 4});
  const double dense =
      0.7 * quantum::Observable::PauliString("XYZ").Expectation(state,
                                                                {0, 2, 5}) -
      1.1 * quantum::Observable::PauliString("ZZ").Expectation(state, {1, 4});
  const double difference = std::abs(sum.Expectation(state) - dense);
  result.passed = difference < 1e-12;
  result.detail = Format("difference %.1e", difference);
  return result;
}

SelfTestResult CheckNorm() {
  SelfTestResult result{"Norm preserved over a long random circuit", true, "",
                        0};
  std::mt19937_64 generator(3);
  std::uniform_real_distribution<double> angle(0, 2 * kPi);
  QuantumSimulator simulator(1);
  simulator.AddQubits(14, quantum::InitialState::kZero);
  for (int layer = 0; layer < 40; ++layer) {
    for (int q = 0; q < 14; ++q) {
      simulator.AddGate(Gate::U(angle(generator), angle(generator),
                                angle(generator)),
                        {q});
    }
    for (int q = layer % 2; q + 1 < 14; q += 2) {
      simulator.AddGate("CNOT", {q, q + 1});
    }
  }
  simulator.RunCircuit();
  const double drift = std::abs(simulator.state().Norm() - 1.0);
  result.passed = drift < 1e-12;
  result.detail = Format("norm drift %.1e after %g gates", drift,
                         static_cast<double>(simulator.number_of_operations()));
  return result;
}

using Check = SelfTestResult (*)();
const Check kChecks[] = {CheckKernels,       CheckGrover,      CheckPhaseEstimation,
                         CheckLandauZener,   CheckTrotterRates, CheckPauliSums,
                         CheckNorm};

}  // namespace

int SelfTestCount() { return static_cast<int>(std::size(kChecks)); }

std::vector<SelfTestResult> RunSelfTest(
    const std::function<void(const SelfTestResult&)>& progress) {
  std::vector<SelfTestResult> results;
  for (Check check : kChecks) {
    const auto start = std::chrono::steady_clock::now();
    SelfTestResult result;
    try {
      result = check();
    } catch (const std::exception& error) {
      result.name = "(check failed to run)";
      result.passed = false;
      result.detail = error.what();
    }
    result.seconds = std::chrono::duration<double>(
                         std::chrono::steady_clock::now() - start)
                         .count();
    if (progress) progress(result);
    results.push_back(result);
  }
  return results;
}

}  // namespace neqsim
