// Tests for the gate library: identities between gates, Hamiltonian
// evolution, and RZZ.
//
// Build and run:  make tests/gates && ./build/debug/bin/tests/gates
// All test programs:  make test

#include <complex>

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

constexpr testing::TestCase kTestCases[] = {
    {"Gate identities", TestGateIdentities},
    {"Hamiltonian evolution", TestEvolution},
    {"RZZ gate", TestRotationZZ},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Gates", quantum::kTestCases);
}
