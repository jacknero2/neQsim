// Tests for the gate library: identities between gates, Hamiltonian
// evolution, and RZZ.
//
// Build and run:  make tests/gates && ./build/debug/bin/tests/gates
// All test programs:  make test

#include <algorithm>
#include <complex>
#include <cstdio>
#include <string>

#include "simulator_backend/annealing.h"
#include "simulator_backend/common.h"
#include "simulator_backend/converter.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/observable.h"
#include "simulator_backend/qubit.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;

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

void TestRotationZZ(TestContext& test) {
  const double angle = 0.83;
  const Matrix rzz = Gate::RotationZZ(angle).matrix();
  test.Expect(rzz.IsDiagonal() && rzz.IsUnitary(), "RZZ is diagonal unitary");
  const Matrix decomposed =
      Gate::CNOT().matrix() *
      Converter::EmbedMatrix(Gate::RotationZ(angle).matrix(), {1}, {0, 1}) *
      Gate::CNOT().matrix();
  test.Expect(rzz.IsApproximatelyEqual(decomposed), "RZZ = CNOT·RZ·CNOT");
  test.Expect(rzz.IsApproximatelyEqual(
                  Gate::Evolution(Observable::PauliString("ZZ"), angle / 2)
                      .matrix()),
              "RZZ(θ) = Evolution(ZZ, θ/2)");
  test.Expect(Gate::FromName("rzz", {angle}).Label() == "RZZ(0.83)",
              "RZZ by name");
}

// Largest entry of |a - b|.
double MaximumDifference(const Matrix& a, const Matrix& b) {
  double largest = 0.0;
  for (std::size_t i = 0; i < a.entries().size(); ++i) {
    largest = std::max(largest, std::abs(a.entries()[i] - b.entries()[i]));
  }
  return largest;
}

// e^{-i h t} by a Taylor series with scaling and squaring: independent of
// the eigensolver that Gate::Evolution uses.
Matrix TaylorExponential(const Matrix& h, double t) {
  constexpr int kSquarings = 8;
  const Matrix exponent = h * Complex(0.0, -t / (1 << kSquarings));
  const Matrix identity = Matrix::Identity(h.rows());
  Matrix term = identity;
  Matrix sum = identity;
  for (int k = 1; k <= 24; ++k) {
    term = term * exponent * Complex(1.0 / k);
    sum = sum + term;
  }
  for (int i = 0; i < kSquarings; ++i) sum = sum * sum;
  return sum;
}

std::string Scientific(double value) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.2e", value);
  return text;
}

// 4-qubit annealing Hamiltonians like the self-test's: the degenerate driver
// alone, and a mix of driver and an Ising problem with a field.
void TestEvolutionOfAnnealingHamiltonians(TestContext& test) {
  IsingProblem problem(4);
  problem.AddCoupling(0, 1, 0.41);
  problem.AddCoupling(0, 2, -0.73);
  problem.AddCoupling(1, 3, 0.25);
  problem.AddCoupling(2, 3, -0.58);
  problem.AddCoupling(0, 3, 0.12);
  problem.AddField(0, 0.3);
  const Matrix driver = IsingProblem::DriverObservable(4).matrix();
  const Matrix mixed =
      driver * Complex(0.6) + problem.ToObservable().matrix() * Complex(0.4);
  const struct {
    const char* name;
    Matrix hamiltonian;
  } kCases[] = {{"driver (degenerate)", driver}, {"driver + problem", mixed}};
  for (const auto& entry : kCases) {
    const Matrix& h = entry.hamiltonian;
    const EigenDecomposition decomposition = DiagonalizeHermitian(h);
    const Matrix& vectors = decomposition.eigenvectors;
    std::vector<Complex> values(decomposition.eigenvalues.begin(),
                                decomposition.eigenvalues.end());
    const double orthonormality = MaximumDifference(
        vectors.Adjoint() * vectors, Matrix::Identity(h.rows()));
    const double reconstruction = MaximumDifference(
        vectors * Matrix::Diagonal(values) * vectors.Adjoint(), h);
    test.Expect(orthonormality < 1e-10 && reconstruction < 1e-10,
                std::string("Eigenvectors of the ") + entry.name +
                    " are orthonormal (" + Scientific(orthonormality) +
                    ") and rebuild it (" + Scientific(reconstruction) + ")");
    const double difference = MaximumDifference(
        Gate::Evolution(Observable::FromMatrix("H", h), 0.37).matrix(),
        TaylorExponential(h, 0.37));
    test.Expect(difference < 1e-10,
                std::string("Evolution of the ") + entry.name +
                    " matches a Taylor series (" + Scientific(difference) + ")");
  }
}

constexpr testing::TestCase kTestCases[] = {
    {"Gate identities", TestGateIdentities},
    {"Hamiltonian evolution", TestEvolution},
    {"Evolution of annealing Hamiltonians", TestEvolutionOfAnnealingHamiltonians},
    {"RZZ gate", TestRotationZZ},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Gates", quantum::kTestCases);
}
