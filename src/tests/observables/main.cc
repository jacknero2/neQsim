// Tests for observables, expectation values, and observable measurement.
//
// Build and run:  make tests/observables && ./build/debug/bin/tests/observables
// All test programs:  make test

#include <cmath>
#include <random>

#include "gates.h"
#include "matrix.h"
#include "observable.h"
#include "qubit.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;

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

constexpr testing::TestCase kTestCases[] = {
    {"Observables", TestObservables},
    {"Observable measurement", TestObservableMeasurement},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Observables", quantum::kTestCases);
}
