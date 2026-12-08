// Performance benchmark for the state-vector kernels and the compiler.
//
// Part 1 times one pass of each kernel over a 2^n state, for the scalar
// and SIMD backends, on one thread and on all threads. Part 2 runs a
// circuit of random rotations and CNOT ladders end to end, with and
// without gate fusion.
//
// Usage: benchmark [number_of_qubits] [all|kernels|circuit]
// Defaults: 24 qubits, all parts. Use a release build for meaningful
// numbers and for the SIMD backend.

#include <omp.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "simulator_backend/converter.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/kernels.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/qubit.h"

namespace quantum {
namespace {

constexpr int kKernelRepetitions = 5;
constexpr int kCircuitRounds = 10;

// Median wall-clock time of `repetitions` runs of `work`, in milliseconds.
double MedianMilliseconds(int repetitions, const std::function<void()>& work) {
  std::vector<double> times;
  for (int i = 0; i < repetitions; ++i) {
    const auto start = std::chrono::steady_clock::now();
    work();
    const auto stop = std::chrono::steady_clock::now();
    times.push_back(
        std::chrono::duration<double, std::milli>(stop - start).count());
  }
  std::sort(times.begin(), times.end());
  return times[times.size() / 2];
}

// Random unitary-sized matrix (unitarity does not matter for timing).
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

// Backends this build can run.
std::vector<KernelBackend> AvailableBackends() {
  std::vector<KernelBackend> backends = {KernelBackend::kScalar};
  if (SimdKernelsAvailable()) backends.push_back(KernelBackend::kSimd);
  return backends;
}

// One kernel workload, run on a shared state.
struct KernelCase {
  std::string name;
  std::function<void(QuantumState*)> run;
};

void BenchmarkKernels(int number_of_qubits) {
  std::mt19937_64 generator(7);
  const int last = number_of_qubits - 1;  // Qubit at bit position 0.
  const int middle = number_of_qubits / 2;
  std::vector<KernelCase> cases;
  // Dense kernels on qubits away from bit 0, then including bit 0.
  const std::vector<std::vector<int>> dense_sets = {
      {middle}, {last}, {1, middle}, {middle, last},
      {1, 3, middle}, {1, middle, last}, {1, 3, 5, middle},
      {1, 3, middle, last}, {1, 3, 5, 7, middle}, {1, 3, 5, 7, 9, middle}};
  for (const std::vector<int>& qubits : dense_sets) {
    const Matrix matrix =
        RandomMatrix(std::size_t{1} << qubits.size(), generator);
    const bool touches_bit_zero =
        std::find(qubits.begin(), qubits.end(), last) != qubits.end();
    cases.push_back({"dense " + std::to_string(qubits.size()) + "q" +
                         (touches_bit_zero ? " (bit 0)" : ""),
                     [matrix, qubits](QuantumState* state) {
                       ApplyMatrix(matrix, qubits, state);
                     }});
  }
  const std::vector<std::vector<int>> diagonal_sets = {
      {middle}, {middle, last}, {1, 3, middle, last}};
  for (const std::vector<int>& qubits : diagonal_sets) {
    std::vector<Complex> diagonal(std::size_t{1} << qubits.size());
    for (std::size_t i = 0; i < diagonal.size(); ++i) {
      diagonal[i] = std::polar(1.0, 0.1 * static_cast<double>(i));
    }
    cases.push_back({"diagonal " + std::to_string(qubits.size()) + "q",
                     [diagonal, qubits](QuantumState* state) {
                       ApplyDiagonal(diagonal, qubits, state);
                     }});
  }
  cases.push_back({"inner product", [](QuantumState* state) {
                     volatile double sink =
                         InnerProduct(state->amplitudes(), state->amplitudes())
                             .real();
                     (void)sink;
                   }});
  cases.push_back({"squared norm", [](QuantumState* state) {
                     volatile double sink = SquaredNorm(state->amplitudes());
                     (void)sink;
                   }});
  cases.push_back({"probabilities", [](QuantumState* state) {
                     volatile double sink =
                         SquaredMagnitudes(state->amplitudes())[0];
                     (void)sink;
                   }});

  const int all_threads = omp_get_num_procs();
  std::printf("Kernels: one pass over 2^%d amplitudes, median of %d (ms)\n\n",
              number_of_qubits, kKernelRepetitions);
  std::printf("%-22s", "kernel");
  for (int threads : {1, all_threads}) {
    for (KernelBackend backend : AvailableBackends()) {
      const std::string header = std::string(KernelBackendName(backend)) +
                                 " " + std::to_string(threads) + "t";
      std::printf("%12s", header.c_str());
    }
    if (SimdKernelsAvailable()) std::printf("%9s", "speedup");
  }
  std::printf("\n");

  QuantumState state = QuantumState::BasisState(number_of_qubits, 0);
  for (const KernelCase& kernel_case : cases) {
    std::printf("%-22s", kernel_case.name.c_str());
    for (int threads : {1, all_threads}) {
      omp_set_num_threads(threads);
      std::vector<double> times;
      for (KernelBackend backend : AvailableBackends()) {
        SetKernelBackend(backend);
        kernel_case.run(&state);  // Warm-up (page faults, caches).
        times.push_back(MedianMilliseconds(
            kKernelRepetitions, [&] { kernel_case.run(&state); }));
        std::printf("%12.1f", times.back());
      }
      if (times.size() == 2) std::printf("%8.2fx", times[0] / times[1]);
    }
    std::printf("\n");
  }
  std::printf("\n");
}

// Rounds of random RX/RY/RZ on every qubit followed by a CNOT ladder.
std::vector<std::unique_ptr<Operation>> RotationLadderCircuit(
    int number_of_qubits) {
  std::mt19937_64 generator(2024);
  std::uniform_int_distribution<int> pick_axis(0, 2);
  std::uniform_real_distribution<double> pick_angle(0.0, 2.0 * kPi);
  const char* const axes[] = {"RX", "RY", "RZ"};
  std::vector<std::unique_ptr<Operation>> operations;
  auto add = [&operations](Gate gate, std::vector<int> qubits) {
    gate.set_qubits(std::move(qubits));
    operations.push_back(gate.Clone());
  };
  for (int round = 0; round < kCircuitRounds; ++round) {
    for (int qubit = 0; qubit < number_of_qubits; ++qubit) {
      add(Gate::FromName(axes[pick_axis(generator)], {pick_angle(generator)}),
          {qubit});
    }
    for (int qubit = 0; qubit + 1 < number_of_qubits; ++qubit) {
      add(Gate::CNOT(), {qubit, qubit + 1});
    }
  }
  return operations;
}

void BenchmarkCircuit(int number_of_qubits) {
  const std::vector<std::unique_ptr<Operation>> operations =
      RotationLadderCircuit(number_of_qubits);
  const int all_threads = omp_get_num_procs();
  std::printf("Circuit: %d qubits, %zu gates (%d rounds of rotations and a "
              "CNOT ladder)\n\n",
              number_of_qubits, operations.size(), kCircuitRounds);
  std::printf("%-14s %-8s %-8s %8s %10s\n", "fusion", "threads",
              "backend", "steps", "time (s)");

  // Fusion settings: off, then the cost model with a 4- or 5-qubit cap.
  for (int maximum_fused_qubits : {0, 4, 5}) {
    for (int threads : {1, all_threads}) {
      omp_set_num_threads(threads);
      for (KernelBackend backend : AvailableBackends()) {
        SetKernelBackend(backend);
        ConverterOptions options;
        options.fuse_gates = maximum_fused_qubits > 0;
        if (options.fuse_gates) {
          options.maximum_fused_qubits = maximum_fused_qubits;
        }
        const Converter converter(options);
        std::size_t steps = 0;
        const double milliseconds = MedianMilliseconds(1, [&] {
          const CompiledCircuit compiled =
              converter.Compile(operations, number_of_qubits);
          steps = compiled.steps.size();
          QuantumState state = QuantumState::BasisState(number_of_qubits, 0);
          for (const CompiledStep& step : compiled.steps) {
            Converter::ApplyStep(step, &state);
          }
        });
        const std::string fusion =
            options.fuse_gates
                ? "up to " + std::to_string(maximum_fused_qubits) + "q"
                : "off";
        std::printf("%-14s %-8d %-8s %8zu %10.2f\n", fusion.c_str(), threads,
                    KernelBackendName(backend), steps, milliseconds / 1000.0);
      }
    }
  }
}

}  // namespace
}  // namespace quantum

int main(int argc, char** argv) {
  const int number_of_qubits = argc > 1 ? std::atoi(argv[1]) : 24;
  if (number_of_qubits < 8 || number_of_qubits > 28) {
    std::fprintf(stderr, "number_of_qubits must be between 8 and 28\n");
    return 1;
  }
  if (!quantum::SimdKernelsAvailable()) {
    std::printf("Note: no SIMD kernels in this build (use MODE=release).\n\n");
  }
  const std::string part = argc > 2 ? argv[2] : "all";
  if (part != "all" && part != "kernels" && part != "circuit") {
    std::fprintf(stderr, "part must be all, kernels, or circuit\n");
    return 1;
  }
  if (part != "circuit") quantum::BenchmarkKernels(number_of_qubits);
  if (part != "kernels") quantum::BenchmarkCircuit(number_of_qubits);
  return 0;
}
