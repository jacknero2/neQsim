// Unit and integration tests for the quantum library.
//
// Self-contained (no test framework dependency): each test is a function
// that records checks on a TestContext. Run with `make tests` and then
// build/<mode>/bin/tests; the exit code is nonzero if any check fails.
//
// Coverage: matrix algebra and the eigen-solver, qubits and states, the
// gate library, the state-vector kernels (against brute-force full
// matrices, and SIMD against scalar), the converter (against naive
// gate-by-gate execution), observables and measurement statistics, the
// simulator API, and the diagram writers.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <random>
#include <source_location>
#include <string>
#include <vector>

#include "circuit_diagram.h"
#include "converter.h"
#include "gates.h"
#include "kernels.h"
#include "matrix.h"
#include "observable.h"
#include "quantum_simulator.h"
#include "qubit.h"

namespace quantum {
namespace {

// ===================================================== Test framework

// Collects check results for one run of the suite.
class TestContext {
 public:
  // Records one check; prints the location and description on failure.
  void Expect(
      bool condition, const std::string& description,
      std::source_location location = std::source_location::current()) {
    ++checks_;
    if (condition) return;
    ++failures_;
    std::cout << "    FAILED " << location.file_name() << ":"
              << location.line() << ": " << description << "\n";
  }

  // Checks |actual - expected| <= tolerance.
  void ExpectNear(double actual, double expected, double tolerance,
                  const std::string& description,
                  std::source_location location =
                      std::source_location::current()) {
    Expect(std::abs(actual - expected) <= tolerance,
           description + " (got " + std::to_string(actual) + ", expected " +
               std::to_string(expected) + ")",
           location);
  }

  int checks() const { return checks_; }
  int failures() const { return failures_; }

 private:
  int checks_ = 0;
  int failures_ = 0;
};

// Largest entry-wise difference between two state vectors.
double MaximumDifference(const StateVector& left, const StateVector& right) {
  double worst = 0.0;
  for (std::size_t i = 0; i < left.size(); ++i) {
    worst = std::max(worst, std::abs(left[i] - right[i]));
  }
  return worst;
}

// Normalized state with Gaussian random amplitudes.
QuantumState RandomState(int number_of_qubits, std::mt19937_64& generator) {
  std::normal_distribution<double> normal;
  StateVector amplitudes(std::size_t{1}
                         << static_cast<std::size_t>(number_of_qubits));
  for (Complex& amplitude : amplitudes) {
    amplitude = Complex(normal(generator), normal(generator));
  }
  return QuantumState(amplitudes);
}

// Square matrix with Gaussian random complex entries.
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

// Gate with its qubits assigned, ready to be put in an operation list.
std::unique_ptr<Operation> Placed(Gate gate, std::vector<int> qubits,
                                  bool pause = false) {
  gate.set_qubits(std::move(qubits));
  gate.set_pause_after(pause);
  return gate.Clone();
}

// Scratch directory for files written by the diagram tests.
std::filesystem::path TemporaryDirectory() {
  std::filesystem::path directory =
      std::filesystem::temp_directory_path() / "quantum_simulator_tests";
  std::filesystem::create_directories(directory);
  return directory;
}

// Entire contents of a file.
std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), {});
}

// ============================================================= Matrix

void TestMatrixAlgebra(TestContext& test) {
  const Matrix pauli_x = Gate::PauliX().matrix();
  const Matrix pauli_y = Gate::PauliY().matrix();
  const Matrix pauli_z = Gate::PauliZ().matrix();
  const Complex i(0.0, 1.0);

  test.Expect((pauli_x * pauli_y).IsApproximatelyEqual(i * pauli_z),
              "XY = iZ");
  test.Expect((pauli_x * pauli_x).IsIdentity(), "X^2 = I");
  test.Expect(pauli_y.Adjoint().IsApproximatelyEqual(pauli_y),
              "Y is self-adjoint");
  test.ExpectNear(Matrix::Identity(8).Trace().real(), 8.0, 1e-12,
                  "Tr(I_8) = 8");

  const Matrix x_tensor_z = pauli_x.Tensor(pauli_z);
  test.Expect(x_tensor_z.rows() == 4 && x_tensor_z.columns() == 4,
              "X ⊗ Z is 4x4");
  test.ExpectNear(x_tensor_z(0, 2).real(), 1.0, 1e-12, "(X⊗Z)[0][2] = 1");
  test.ExpectNear(x_tensor_z(1, 3).real(), -1.0, 1e-12,
                  "(X⊗Z)[1][3] = -1");

  test.Expect(Gate::Hadamard().matrix().IsUnitary(), "H is unitary");
  test.Expect(!Matrix(2, 2, {1, 1, 0, 1}).IsUnitary(),
              "Shear matrix is not unitary");
  test.Expect(pauli_z.IsDiagonal() && !pauli_x.IsDiagonal(),
              "Diagonal detection");
}

void TestHermitianEigenDecomposition(TestContext& test) {
  std::mt19937_64 generator(1);
  constexpr std::size_t kDimensions[] = {2, 3, 4, 8, 16};
  for (std::size_t dimension : kDimensions) {
    const Matrix random = RandomMatrix(dimension, generator);
    const Matrix hermitian = random + random.Adjoint();
    const EigenDecomposition decomposition = DiagonalizeHermitian(hermitian);

    std::vector<Complex> eigenvalues(decomposition.eigenvalues.begin(),
                                     decomposition.eigenvalues.end());
    const Matrix residual =
        hermitian * decomposition.eigenvectors -
        decomposition.eigenvectors * Matrix::Diagonal(eigenvalues);
    double worst = 0.0;
    for (const Complex& entry : residual.entries()) {
      worst = std::max(worst, std::abs(entry));
    }
    const std::string size = std::to_string(dimension);
    test.Expect(worst < 1e-10, "A V = V Λ for " + size + "x" + size);
    test.Expect(decomposition.eigenvectors.IsUnitary(1e-10),
                "Eigenvectors unitary for " + size + "x" + size);
    test.Expect(std::is_sorted(decomposition.eigenvalues.begin(),
                               decomposition.eigenvalues.end()),
                "Eigenvalues ascending for " + size + "x" + size);
  }
}

void TestFormatting(TestContext& test) {
  test.Expect(FormatComplex(Complex(0.5, -0.5)) == "0.5-0.5i",
              "FormatComplex mixed");
  test.Expect(FormatComplex(Complex(0.0, 1.0)) == "i", "FormatComplex i");
  test.Expect(FormatComplex(Complex(0.0, -2.0)) == "-2i",
              "FormatComplex -2i");
  test.Expect(FormatComplex(Complex(1e-12, 0.0)) == "0",
              "FormatComplex tiny is 0");
  test.Expect(FormatKet(5, 3) == "|101>", "FormatKet(5, 3)");
  test.Expect(FormatAngle(kPi / 2) == "π/2", "FormatAngle π/2");
  test.Expect(FormatAngle(-3 * kPi / 4) == "-3π/4", "FormatAngle -3π/4");
  test.Expect(FormatAngle(0.3) == "0.3", "FormatAngle 0.3");
}

// ============================================================= Qubits

void TestQubits(TestContext& test) {
  const Qubit qubit(3.0, Complex(0.0, 4.0));
  test.ExpectNear(qubit.ProbabilityOfZero(), 0.36, 1e-12,
                  "Qubit normalizes alpha");
  test.ExpectNear(qubit.ProbabilityOfOne(), 0.64, 1e-12,
                  "Qubit normalizes beta");

  const std::array<double, 3> plus_bloch = Qubit::Plus().BlochVector();
  test.ExpectNear(plus_bloch[0], 1.0, 1e-12, "|+> Bloch x = 1");
  test.ExpectNear(Qubit::One().BlochVector()[2], -1.0, 1e-12,
                  "|1> Bloch z = -1");

  std::mt19937_64 generator(5);
  for (int trial = 0; trial < 20; ++trial) {
    const std::array<double, 3> bloch =
        Qubit::Random(generator).BlochVector();
    test.ExpectNear(bloch[0] * bloch[0] + bloch[1] * bloch[1] +
                        bloch[2] * bloch[2],
                    1.0, 1e-12, "Random qubit is pure");
  }

  // Ordering: the first factor is qubit 0, the most significant bit.
  const QuantumState zero_one = Qubit::Zero().Tensor(Qubit::One());
  test.ExpectNear(zero_one.Probability(1), 1.0, 1e-12, "|0>⊗|1> = |01>");
  test.ExpectNear(zero_one.ProbabilityOfOne(1), 1.0, 1e-12,
                  "Qubit 1 of |01> is 1");

  Qubit plus = Qubit::Plus();
  const int outcome = plus.Measure(generator);
  test.ExpectNear(outcome == 0 ? plus.ProbabilityOfZero()
                               : plus.ProbabilityOfOne(),
                  1.0, 1e-12, "Measurement collapses the qubit");
}

void TestStateMeasurement(TestContext& test) {
  std::mt19937_64 generator(11);
  int agreements = 0;
  int ones = 0;
  constexpr int kTrials = 4000;
  for (int trial = 0; trial < kTrials; ++trial) {
    QuantumState bell(StateVector{1, 0, 0, 1});
    double probability = 0.0;
    const std::vector<int> bits = bell.Measure({0, 1}, generator,
                                               &probability);
    agreements += bits[0] == bits[1] ? 1 : 0;
    ones += bits[0];
    if (trial == 0) {
      test.ExpectNear(probability, 0.5, 1e-12, "Bell outcome probability");
      test.ExpectNear(bell.Norm(), 1.0, 1e-12, "Collapsed state normalized");
    }
  }
  test.Expect(agreements == kTrials, "Bell measurements always agree");
  test.ExpectNear(static_cast<double>(ones) / kTrials, 0.5, 0.04,
                  "Bell outcomes are 50/50");

  // Multi-shot sampling: Bell outcomes are only |00> and |11>, 50/50.
  const QuantumState bell_pair(StateVector{1, 0, 0, 1});
  const std::vector<std::size_t> samples = bell_pair.Sample(kTrials,
                                                            generator);
  const long zeros = std::count(samples.begin(), samples.end(), 0U);
  const long threes = std::count(samples.begin(), samples.end(), 3U);
  test.Expect(zeros + threes == kTrials, "Sample only returns |00>, |11>");
  test.ExpectNear(static_cast<double>(zeros) / kTrials, 0.5, 0.04,
                  "Sample is 50/50 on a Bell pair");

  // Measuring one qubit of a Bell pair fixes the other.
  QuantumState bell(StateVector{1, 0, 0, 1});
  const int first = bell.MeasureQubit(0, generator);
  test.ExpectNear(bell.ProbabilityOfOne(1), first, 1e-12,
                  "Partner qubit collapses with the first");
}

// ============================================================== Gates

void TestGateIdentities(TestContext& test) {
  const Matrix hadamard = Gate::Hadamard().matrix();
  test.Expect((hadamard * Gate::PauliZ().matrix() * hadamard)
                  .IsApproximatelyEqual(Gate::PauliX().matrix()),
              "HZH = X");
  test.Expect((Gate::S().matrix() * Gate::S().matrix())
                  .IsApproximatelyEqual(Gate::PauliZ().matrix()),
              "S^2 = Z");
  test.Expect((Gate::T().matrix() * Gate::T().matrix())
                  .IsApproximatelyEqual(Gate::S().matrix()),
              "T^2 = S");
  test.Expect((Gate::SqrtX().matrix() * Gate::SqrtX().matrix())
                  .IsApproximatelyEqual(Gate::PauliX().matrix()),
              "SX^2 = X");
  test.Expect(Gate::U(kPi / 2, 0, kPi).matrix().IsApproximatelyEqual(
                  hadamard),
              "U(π/2, 0, π) = H");
  test.Expect((Gate::RotationZ(0.4).matrix() * Gate::RotationZ(0.6).matrix())
                  .IsApproximatelyEqual(Gate::RotationZ(1.0).matrix()),
              "RZ angles add");
  test.Expect((Gate::S().matrix() * Gate::SDagger().matrix()).IsIdentity(),
              "S S† = I");

  for (const Gate& gate :
       {Gate::RotationX(0.7), Gate::U(0.1, 0.2, 0.3), Gate::Toffoli(),
        Gate::ISwap(), Gate::FromName("crz", {0.9})}) {
    test.Expect((gate.matrix() * gate.Adjoint().matrix()).IsIdentity(),
                "G G† = I for " + gate.Label());
  }

  // Controlled gates are block diagonal with the target in the last block.
  const StateVector flipped =
      Gate::CNOT().matrix() * QuantumState::BasisState(2, 2).amplitudes();
  test.ExpectNear(std::norm(flipped[3]), 1.0, 1e-12, "CNOT|10> = |11>");
  const StateVector untouched =
      Gate::Toffoli().matrix() * QuantumState::BasisState(3, 5).amplitudes();
  test.ExpectNear(std::norm(untouched[5]), 1.0, 1e-12,
                  "Toffoli|101> = |101>");

  const Gate controlled_rx = Gate::FromName("CRX", {kPi / 2});
  test.Expect(controlled_rx.number_of_controls() == 1 &&
                  controlled_rx.number_of_qubits() == 2,
              "CRX has 1 control and 2 qubits");
  test.Expect(controlled_rx.TargetLabel() == "RX(π/2)", "CRX target label");
  test.Expect(Gate::FromName("cnot").Label() == "CNOT",
              "FromName is case-insensitive");
  test.Expect(Gate::FromName("TOFFOLI").number_of_controls() == 2,
              "Toffoli alias has 2 controls");
}

void TestEvolution(TestContext& test) {
  const Gate evolution = Gate::Evolution(Observable::PauliString("X"), 0.35);
  test.Expect(evolution.matrix().IsApproximatelyEqual(
                  Gate::RotationX(0.7).matrix()),
              "Evolution(X, θ/2) = RX(θ)");
  const Gate zz = Gate::Evolution(Observable::PauliString("ZZ"), 0.4);
  test.Expect(zz.matrix().IsDiagonal(), "Evolution(ZZ) is diagonal");
  test.Expect(zz.matrix().IsUnitary(), "Evolution is unitary");
}

// ============================================================ Kernels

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

// ========================================================== Converter

// Random circuit of single-, two-, and three-qubit gates.
std::vector<std::unique_ptr<Operation>> RandomCircuit(
    int number_of_qubits, int number_of_gates, std::mt19937_64& generator) {
  std::uniform_int_distribution<int> pick_qubit(0, number_of_qubits - 1);
  std::uniform_int_distribution<int> pick_gate(0, 9);
  std::normal_distribution<double> angle;
  std::vector<std::unique_ptr<Operation>> operations;
  for (int g = 0; g < number_of_gates; ++g) {
    const int a = pick_qubit(generator);
    int b = pick_qubit(generator);
    while (b == a) b = pick_qubit(generator);
    int c = pick_qubit(generator);
    while (c == a || c == b) c = pick_qubit(generator);
    switch (pick_gate(generator)) {
      case 0:
        operations.push_back(Placed(Gate::Hadamard(), {a}));
        break;
      case 1:
        operations.push_back(Placed(Gate::T(), {a}));
        break;
      case 2:
        operations.push_back(Placed(Gate::RotationX(angle(generator)), {a}));
        break;
      case 3:
        operations.push_back(Placed(Gate::RotationZ(angle(generator)), {a}));
        break;
      case 4:
        operations.push_back(Placed(Gate::CNOT(), {a, b}));
        break;
      case 5:
        operations.push_back(Placed(Gate::CZ(), {a, b}));
        break;
      case 6:
        operations.push_back(Placed(Gate::Swap(), {a, b}));
        break;
      case 7:
        operations.push_back(Placed(Gate::Toffoli(), {a, b, c}));
        break;
      case 8:
        operations.push_back(Placed(
            Gate::U(angle(generator), angle(generator), angle(generator)),
            {a}));
        break;
      default:
        operations.push_back(
            Placed(Gate::FromName("CRY", {angle(generator)}), {a, b}));
    }
  }
  return operations;
}

void TestConverterMatchesNaiveExecution(TestContext& test) {
  std::mt19937_64 generator(17);
  constexpr int kQubits = 6;
  double worst = 0.0;
  for (int trial = 0; trial < 100; ++trial) {
    const std::vector<std::unique_ptr<Operation>> operations =
        RandomCircuit(kQubits, 40, generator);
    const QuantumState start = RandomState(kQubits, generator);
    QuantumState reference = start;
    for (const std::unique_ptr<Operation>& operation : operations) {
      ApplyMatrix(static_cast<const Gate&>(*operation).matrix(),
                  operation->qubits(), &reference);
    }
    for (int maximum = 1; maximum <= 4; ++maximum) {
      for (bool fuse : {false, true}) {
        ConverterOptions options;
        options.maximum_fused_qubits = maximum;
        options.fuse_gates = fuse;
        const CompiledCircuit plan =
            Converter(options).Compile(operations, kQubits);
        QuantumState state = start;
        for (const CompiledStep& step : plan.steps) {
          Converter::ApplyStep(step, &state);
        }
        worst = std::max(worst, MaximumDifference(state.amplitudes(),
                                                  reference.amplitudes()));
      }
    }
  }
  test.Expect(worst < 1e-12,
              "Compiled plans match gate-by-gate execution (max error " +
                  std::to_string(worst) + ")");
}

void TestConverterOptimizations(TestContext& test) {
  std::vector<std::unique_ptr<Operation>> operations;
  operations.push_back(Placed(Gate::Hadamard(), {0}));
  operations.push_back(Placed(Gate::Hadamard(), {0}));
  operations.push_back(Placed(Gate::T(), {1}));
  operations.push_back(Placed(Gate::S(), {1}));
  operations.push_back(Placed(Gate::CZ(), {1, 2}));
  const CompiledCircuit plan = Converter().Compile(operations, 3);

  test.Expect(plan.dropped_labels.size() == 2, "H·H dropped as identity");
  test.Expect(plan.steps.size() == 1, "T, S, CZ fused into one step");
  test.Expect(!plan.steps.empty() &&
                  plan.steps[0].type == CompiledStep::Type::kDiagonal,
              "Fused phase gates use the diagonal kernel");

  // Fusion disabled: one step per gate, nothing dropped.
  ConverterOptions options;
  options.fuse_gates = false;
  options.drop_identities = false;
  test.Expect(Converter(options).Compile(operations, 3).steps.size() == 5,
              "No fusion gives one step per gate");
}

void TestPauseIsBarrier(TestContext& test) {
  std::vector<std::unique_ptr<Operation>> operations;
  operations.push_back(Placed(Gate::Hadamard(), {0}));
  operations.push_back(Placed(Gate::CNOT(), {0, 1}, /*pause=*/true));
  operations.push_back(Placed(Gate::PauliX(), {2}));  // Added after pause.
  const CompiledCircuit plan = Converter().Compile(operations, 3);

  std::size_t pause_step = plan.steps.size();
  std::size_t x_step = plan.steps.size();
  for (std::size_t i = 0; i < plan.steps.size(); ++i) {
    if (plan.steps[i].pause_after) pause_step = i;
    for (int source : plan.steps[i].source_operations) {
      if (source == 2) x_step = i;
    }
  }
  test.Expect(pause_step < x_step,
              "A gate added after a pause runs after it");

  // The reverse direction: X q1 is added before the paused H q2 but would
  // naturally land in a later layer (after CNOT q0,1). It must still run
  // before the pause.
  std::vector<std::unique_ptr<Operation>> reverse;
  reverse.push_back(Placed(Gate::CNOT(), {0, 1}));
  reverse.push_back(Placed(Gate::PauliX(), {1}));
  reverse.push_back(Placed(Gate::Hadamard(), {2}, /*pause=*/true));
  const CompiledCircuit reverse_plan = Converter().Compile(reverse, 3);
  bool x_before_pause = false;
  for (const CompiledStep& step : reverse_plan.steps) {
    for (int source : step.source_operations) {
      if (source == 1) x_before_pause = true;
    }
    if (step.pause_after) break;
  }
  test.Expect(x_before_pause,
              "A gate added before a pause runs before it, even when it "
              "would be scheduled later");
}

// ======================================================== Observables

void TestObservables(TestContext& test) {
  const Observable zz = Observable::PauliString("zz");
  test.Expect(zz.eigenspaces().size() == 2, "ZZ has two eigenvalues");
  test.ExpectNear(zz.eigenspaces()[0].projector.Trace().real(), 2.0, 1e-9,
                  "ZZ eigenvalue -1 is doubly degenerate");

  // Projectors resolve the identity.
  Matrix sum(4, 4);
  for (const Eigenspace& eigenspace : zz.eigenspaces()) {
    sum = sum + eigenspace.projector;
  }
  test.Expect(sum.IsIdentity(1e-9), "Eigenspace projectors sum to I");

  const QuantumState bell(StateVector{1, 0, 0, 1});
  test.ExpectNear(zz.Expectation(bell, {0, 1}), 1.0, 1e-12, "Bell <ZZ>");
  test.ExpectNear(Observable::PauliString("XX").Expectation(bell, {0, 1}),
                  1.0, 1e-12, "Bell <XX>");
  test.ExpectNear(Observable::PauliString("YY").Expectation(bell, {0, 1}),
                  -1.0, 1e-12, "Bell <YY>");
  test.ExpectNear(Observable::PauliString("ZI").Expectation(bell, {0, 1}),
                  0.0, 1e-12, "Bell <ZI>");

  const Observable hamiltonian = 0.5 * Observable::PauliString("ZZ") +
                                 0.25 * Observable::PauliString("XI");
  const double expected = std::sqrt(0.5 * 0.5 + 0.25 * 0.25);
  test.ExpectNear(hamiltonian.eigenspaces().front().eigenvalue, -expected,
                  1e-9, "Hamiltonian lowest eigenvalue");
  test.ExpectNear(hamiltonian.eigenspaces().back().eigenvalue, expected,
                  1e-9, "Hamiltonian highest eigenvalue");

  const Observable swap = Observable::FromGate(Gate::Swap());
  test.Expect(swap.eigenspaces().size() == 2, "SWAP has eigenvalues ±1");
  test.ExpectNear(swap.eigenspaces().back().projector.Trace().real(), 3.0,
                  1e-9, "SWAP +1 eigenspace has rank 3");
}

void TestObservableMeasurement(TestContext& test) {
  std::mt19937_64 generator(23);
  Measurement measure_x(Observable::PauliString("X"));
  measure_x.set_qubits({0});

  // |+> is an X eigenstate: always +1, state unchanged.
  bool always_plus = true;
  for (int trial = 0; trial < 200; ++trial) {
    QuantumState plus(Qubit::Plus());
    always_plus = always_plus &&
                  measure_x.Perform(&plus, generator).value > 0.0;
  }
  test.Expect(always_plus, "Measuring X on |+> always gives +1");

  // |0> gives ±1 at 50/50 and collapses to |±>.
  int plus_count = 0;
  constexpr int kTrials = 4000;
  for (int trial = 0; trial < kTrials; ++trial) {
    QuantumState zero(1);
    const MeasurementResult result = measure_x.Perform(&zero, generator);
    plus_count += result.value > 0.0 ? 1 : 0;
    if (trial == 0) {
      test.ExpectNear(std::abs(zero.Amplitude(0)), std::sqrt(0.5), 1e-12,
                      "Post-measurement state is |+> or |->");
    }
  }
  test.ExpectNear(static_cast<double>(plus_count) / kTrials, 0.5, 0.04,
                  "X on |0> is 50/50");
}

// ========================================================== Simulator

void TestSimulatorPauseAndResume(TestContext& test) {
  QuantumSimulator simulator(/*seed=*/42);
  simulator.AddQubits(3, InitialState::kZero);
  simulator.AddGate("H", {0});
  simulator.AddGate("CNOT", {0, 1});
  simulator.AddGate("CNOT", {1, 2}, {}, /*pause=*/true);
  simulator.AddExpectationValue(Observable::PauliString("ZZZ"), {0, 1, 2});
  simulator.AddMeasurement({0, 1, 2});

  test.Expect(simulator.RunCircuit() == RunStatus::kPaused,
              "First run stops at the pause");
  test.Expect(simulator.IsPaused() && !simulator.IsFinished(),
              "Paused, not finished");
  test.ExpectNear(simulator.state().Probability(0), 0.5, 1e-12,
                  "GHZ |000> probability at pause");
  test.ExpectNear(simulator.state().Probability(7), 0.5, 1e-12,
                  "GHZ |111> probability at pause");

  test.Expect(simulator.RunCircuit() == RunStatus::kFinished,
              "Second run finishes");
  test.Expect(simulator.measurement_results().size() == 2,
              "Two results recorded");
  test.ExpectNear(simulator.measurement_results()[0].value, 0.0, 1e-12,
                  "GHZ <ZZZ> = 0");
  const std::vector<int>& bits = simulator.measurement_results()[1].bits;
  test.Expect(bits.size() == 3 && bits[0] == bits[1] && bits[1] == bits[2],
              "GHZ measurement bits all agree");

  simulator.Reset();
  test.Expect(!simulator.IsFinished() &&
                  simulator.measurement_results().empty(),
              "Reset clears progress and results");
  test.ExpectNear(simulator.state().Probability(0), 1.0, 1e-12,
                  "Reset restores |000>");
}

void TestSimulatorReproducibility(TestContext& test) {
  auto run = [](std::uint64_t seed) {
    QuantumSimulator simulator(seed);
    simulator.AddQubits(4);  // Random initial states.
    for (int q = 0; q < 4; ++q) simulator.AddGate("H", {q});
    simulator.AddMeasurement({0, 1, 2, 3});
    simulator.RunCircuit();
    return simulator.measurement_results()[0].bits;
  };
  test.Expect(run(99) == run(99), "Same seed gives the same outcome");
}

void TestSimulatorCustomGates(TestContext& test) {
  QuantumSimulator simulator(/*seed=*/1);
  simulator.AddQubit(Qubit::One());
  simulator.AddQubits(Qubit::Zero().Tensor(Qubit::Zero()));
  test.Expect(simulator.number_of_qubits() == 3, "Three qubits added");

  // A custom 2-qubit gate equal to SWAP moves the |1> from q0 to q2 via q1.
  const Gate custom_swap =
      Gate::Custom("MySwap", Matrix(4, 4, {1, 0, 0, 0,  //
                                           0, 0, 1, 0,  //
                                           0, 1, 0, 0,  //
                                           0, 0, 0, 1}));
  simulator.AddGate(custom_swap, {0, 1});
  simulator.AddGate(custom_swap, {1, 2});
  simulator.RunCircuit();
  test.ExpectNear(simulator.state().Probability(1), 1.0, 1e-12,
                  "|100> becomes |001> after two swaps");
}

// ============================================================ Diagrams

void TestDiagrams(TestContext& test) {
  std::vector<std::unique_ptr<Operation>> operations;
  operations.push_back(Placed(Gate::Hadamard(), {0}));
  operations.push_back(Placed(Gate::CNOT(), {0, 1}, /*pause=*/true));
  operations.push_back(Placed(Gate::Swap(), {1, 2}));
  auto measurement = std::make_unique<Measurement>();
  measurement->set_qubits({0, 1, 2});
  operations.push_back(std::move(measurement));

  CircuitDiagram diagram(operations, 3);
  diagram.set_initial_state_labels({"|0⟩", "|0⟩", "|ψ_{2}⟩"});

  const std::string text = diagram.ToText();
  for (const char* symbol :
       {"┤ H ├", "●", "⊕", "×", "░", "┤ M ├", "|ψ2⟩"}) {
    test.Expect(text.find(symbol) != std::string::npos,
                std::string("Text diagram contains ") + symbol);
  }

  const std::filesystem::path directory = TemporaryDirectory();
  const std::filesystem::path pdf = directory / "diagram.pdf";
  test.Expect(diagram.WritePdf(pdf.string()), "PDF written");
  const std::string pdf_bytes = ReadFile(pdf);
  test.Expect(pdf_bytes.rfind("%PDF-1.4", 0) == 0, "PDF header present");
  test.Expect(pdf_bytes.find("%%EOF") != std::string::npos,
              "PDF trailer present");

  const std::filesystem::path tex = directory / "diagram.tex";
  test.Expect(diagram.WriteLatex(tex.string()), "LaTeX written");
  const std::string latex = ReadFile(tex);
  for (const char* command : {"\\ctrl{1}", "\\targ{}", "\\swap{1}",
                              "\\meter{}", "\\slice", "\\psi"}) {
    test.Expect(latex.find(command) != std::string::npos,
                std::string("LaTeX contains ") + command);
  }
  std::filesystem::remove_all(directory);
}

// ============================================================== Runner

struct TestCase {
  const char* name;
  void (*function)(TestContext&);
};

constexpr TestCase kTestCases[] = {
    {"Matrix algebra", TestMatrixAlgebra},
    {"Hermitian eigen-decomposition", TestHermitianEigenDecomposition},
    {"Formatting", TestFormatting},
    {"Qubits", TestQubits},
    {"State measurement", TestStateMeasurement},
    {"Gate identities", TestGateIdentities},
    {"Hamiltonian evolution", TestEvolution},
    {"Kernels vs full operator", TestKernelsAgainstFullOperator},
    {"SIMD kernels vs scalar", TestSimdMatchesScalar},
    {"Converter vs naive execution", TestConverterMatchesNaiveExecution},
    {"Converter optimizations", TestConverterOptimizations},
    {"Pause is a barrier", TestPauseIsBarrier},
    {"Observables", TestObservables},
    {"Observable measurement", TestObservableMeasurement},
    {"Simulator pause and resume", TestSimulatorPauseAndResume},
    {"Simulator reproducibility", TestSimulatorReproducibility},
    {"Simulator custom gates", TestSimulatorCustomGates},
    {"Diagrams", TestDiagrams},
};

}  // namespace
}  // namespace quantum

int main() {
  quantum::TestContext test;
  int failed_cases = 0;
  for (const quantum::TestCase& test_case : quantum::kTestCases) {
    const int failures_before = test.failures();
    test_case.function(test);
    const bool passed = test.failures() == failures_before;
    failed_cases += passed ? 0 : 1;
    std::cout << (passed ? "[ PASS ] " : "[ FAIL ] ") << test_case.name
              << "\n";
  }
  std::cout << "\n"
            << test.checks() - test.failures() << "/" << test.checks()
            << " checks passed across " << std::size(quantum::kTestCases)
            << " test cases";
  if (failed_cases > 0) std::cout << " (" << failed_cases << " failed)";
  std::cout << "\n";
  return test.failures() == 0 ? 0 : 1;
}
