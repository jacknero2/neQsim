// Tests for the state-vector kernels against brute-force full 2^n x 2^n
// operators, and the SIMD kernels against the scalar ones.
//
// Build and run:  make tests/kernels && ./build/debug/bin/tests/kernels
// All test programs:  make test

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "simulator_backend/kernels.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/qubit.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;
using testing::MaximumDifference;
using testing::RandomState;
using testing::RandomMatrix;

// Reference implementation: builds the full 2^n x 2^n operator for `gate`
// acting on `qubits` by checking every pair of basis states.
Matrix FullOperator(const Matrix& gate, const std::vector<int>& qubits,
                    int number_of_qubits) {
  const std::size_t dimension = std::size_t{1}
                                << static_cast<std::size_t>(number_of_qubits);
  const std::size_t k = qubits.size();
  Matrix full(dimension, dimension);
  for (std::size_t row = 0; row < dimension; ++row) {
    for (std::size_t column = 0; column < dimension; ++column) {
      bool others_match = true;
      std::size_t local_row = 0;
      std::size_t local_column = 0;
      for (int q = 0; q < number_of_qubits; ++q) {
        const std::size_t shift =
            static_cast<std::size_t>(number_of_qubits - 1 - q);
        const std::size_t row_bit = (row >> shift) & 1U;
        const std::size_t column_bit = (column >> shift) & 1U;
        auto position = std::find(qubits.begin(), qubits.end(), q);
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


// Backends this build can run: always scalar, plus SIMD when compiled in.
std::vector<KernelBackend> AvailableBackends() {
  std::vector<KernelBackend> backends = {KernelBackend::kScalar};
  if (SimdKernelsAvailable()) backends.push_back(KernelBackend::kSimd);
  return backends;
}

// Selects a kernel backend for one scope, restoring the previous one.
class ScopedKernelBackend {
 public:
  explicit ScopedKernelBackend(KernelBackend backend)
      : previous_(ActiveKernelBackend()) {
    SetKernelBackend(backend);
  }
  ~ScopedKernelBackend() { SetKernelBackend(previous_); }
  ScopedKernelBackend(const ScopedKernelBackend&) = delete;
  ScopedKernelBackend& operator=(const ScopedKernelBackend&) = delete;

 private:
  KernelBackend previous_;
};

// Display name of a qubit list, e.g. "q[3,1]".
std::string QubitListName(const std::vector<int>& qubits) {
  std::string name = "q[";
  for (int qubit : qubits) name += std::to_string(qubit) + ",";
  name.back() = ']';
  return name;
}

void TestKernelsAgainstFullOperator(TestContext& test) {
  constexpr int kQubits = 5;
  // Covers every kernel path: bit position 0 (qubit 4) or not, 1 to 5
  // qubits, and qubits listed out of order.
  const std::vector<std::vector<int>> qubit_sets = {
      {0},       {4},          {2},          {3, 1},
      {0, 4},    {4, 0, 2},    {0, 1, 2},    {1, 3, 2, 0},
      {3, 4, 0, 1}, {4, 1, 3, 0, 2}};
  for (KernelBackend backend : AvailableBackends()) {
    const ScopedKernelBackend scoped_backend(backend);
    const std::string suffix = std::string(" (") +
                               KernelBackendName(backend) + ")";
    std::mt19937_64 generator(3);
    for (const std::vector<int>& qubits : qubit_sets) {
      const std::size_t dimension = std::size_t{1} << qubits.size();
      const std::string name = QubitListName(qubits) + suffix;

      const Matrix matrix = RandomMatrix(dimension, generator);
      QuantumState state = RandomState(kQubits, generator);
      const StateVector expected =
          FullOperator(matrix, qubits, kQubits) * state.amplitudes();
      ApplyMatrix(matrix, qubits, &state);
      test.Expect(MaximumDifference(state.amplitudes(), expected) < 1e-12,
                  "ApplyMatrix matches full operator on " + name);

      std::vector<Complex> diagonal(dimension);
      for (std::size_t i = 0; i < dimension; ++i) {
        diagonal[i] = std::polar(1.0, 0.37 * static_cast<double>(i));
      }
      QuantumState diagonal_state = RandomState(kQubits, generator);
      const StateVector diagonal_expected =
          FullOperator(Matrix::Diagonal(diagonal), qubits, kQubits) *
          diagonal_state.amplitudes();
      ApplyDiagonal(diagonal, qubits, &diagonal_state);
      test.Expect(MaximumDifference(diagonal_state.amplitudes(),
                                    diagonal_expected) < 1e-12,
                  "ApplyDiagonal matches full operator on " + name);
    }
  }
}

void TestSimdMatchesScalar(TestContext& test) {
  if (!SimdKernelsAvailable()) {
    std::cout << "    (skipped: this build has no SIMD kernels; "
                 "build with MODE=release)\n";
    return;
  }
  // 16 qubits: large enough that every kernel takes its OpenMP path.
  constexpr int kQubits = 16;
  const std::vector<std::vector<int>> qubit_sets = {
      {15}, {0},          {7},           {15, 3},         {2, 9},
      {15, 0, 8},         {1, 5, 11},    {14, 2, 15, 6},  {3, 7, 1, 12},
      {0, 15, 4, 9, 13},  {2, 4, 6, 8, 10}};
  std::mt19937_64 generator(11);

  // Runs `kernel` on a copy of `start` with each backend; returns the
  // largest difference between the two results.
  auto difference_between_backends = [](const QuantumState& start,
                                        const auto& kernel) {
    QuantumState scalar_state = start;
    QuantumState simd_state = start;
    {
      const ScopedKernelBackend scoped_backend(KernelBackend::kScalar);
      kernel(&scalar_state);
    }
    {
      const ScopedKernelBackend scoped_backend(KernelBackend::kSimd);
      kernel(&simd_state);
    }
    return MaximumDifference(scalar_state.amplitudes(),
                             simd_state.amplitudes());
  };

  for (const std::vector<int>& qubits : qubit_sets) {
    const std::size_t dimension = std::size_t{1} << qubits.size();
    const std::string name = QubitListName(qubits);
    const QuantumState start = RandomState(kQubits, generator);

    const Matrix matrix = RandomMatrix(dimension, generator);
    test.Expect(difference_between_backends(
                    start,
                    [&](QuantumState* state) {
                      ApplyMatrix(matrix, qubits, state);
                    }) < 1e-12,
                "SIMD ApplyMatrix matches scalar on " + name);

    std::vector<Complex> diagonal(dimension);
    for (Complex& entry : diagonal) {
      entry = Complex(std::normal_distribution<double>()(generator),
                      std::normal_distribution<double>()(generator));
    }
    test.Expect(difference_between_backends(
                    start,
                    [&](QuantumState* state) {
                      ApplyDiagonal(diagonal, qubits, state);
                    }) < 1e-12,
                "SIMD ApplyDiagonal matches scalar on " + name);
  }

  // Reductions, including odd lengths that leave a scalar tail.
  for (std::size_t size : {std::size_t{1}, std::size_t{3}, std::size_t{7},
                           std::size_t{64}, std::size_t{1} << 16}) {
    std::normal_distribution<double> normal;
    StateVector left(size);
    StateVector right(size);
    for (std::size_t i = 0; i < size; ++i) {
      left[i] = Complex(normal(generator), normal(generator));
      right[i] = Complex(normal(generator), normal(generator));
    }
    const std::string name = " (length " + std::to_string(size) + ")";
    const double scale = static_cast<double>(size);
    Complex inner[2];
    double norm[2];
    std::vector<double> magnitudes[2];
    for (int b = 0; b < 2; ++b) {
      const ScopedKernelBackend scoped_backend(
          b == 0 ? KernelBackend::kScalar : KernelBackend::kSimd);
      inner[b] = InnerProduct(left, right);
      norm[b] = SquaredNorm(left);
      magnitudes[b] = SquaredMagnitudes(left);
    }
    test.Expect(std::abs(inner[0] - inner[1]) < 1e-12 * scale,
                "SIMD InnerProduct matches scalar" + name);
    test.ExpectNear(norm[1], norm[0], 1e-12 * scale,
                    "SIMD SquaredNorm matches scalar" + name);
    double worst = 0.0;
    for (std::size_t i = 0; i < size; ++i) {
      worst = std::max(worst, std::abs(magnitudes[0][i] - magnitudes[1][i]));
    }
    test.Expect(worst < 1e-12,
                "SIMD SquaredMagnitudes matches scalar" + name);
  }
}

constexpr testing::TestCase kTestCases[] = {
    {"Kernels vs full operator", TestKernelsAgainstFullOperator},
    {"SIMD kernels vs scalar", TestSimdMatchesScalar},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Kernels", quantum::kTestCases);
}
