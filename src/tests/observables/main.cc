// Tests for observables, expectation values, and observable measurement.
//
// Build and run:  make tests/observables && ./build/debug/bin/tests/observables
// All test programs:  make test

#include <cmath>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "simulator_backend/common.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/observable.h"
#include "simulator_backend/pauli_sum.h"
#include "simulator_backend/qubit.h"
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

void TestPauliSum(TestContext& test) {
  std::mt19937_64 generator(31);
  const QuantumState state = testing::RandomState(5, generator);
  // Each single term against the dense observable on the same qubits.
  const std::vector<std::pair<std::string, std::vector<int>>> cases = {
      {"Z", {3}}, {"X", {0}}, {"Y", {4}}, {"ZZ", {1, 4}},
      {"XY", {2, 0}}, {"YZX", {4, 1, 2}}, {"IXZ", {0, 3, 1}}};
  for (const auto& [paulis, qubits] : cases) {
    PauliSum sum;
    sum.AddTerm(1.0, paulis, qubits);
    test.ExpectNear(sum.Expectation(state),
                    Observable::PauliString(paulis).Expectation(state, qubits),
                    1e-12, "PauliSum matches the dense observable for " +
                               paulis);
  }
  // A weighted sum is the weighted sum of its terms.
  PauliSum hamiltonian;
  hamiltonian.AddTerm(0.5, "zz", {0, 1});
  hamiltonian.AddTerm(-1.25, "X", {2});
  const double expected =
      0.5 * Observable::PauliString("ZZ").Expectation(state, {0, 1}) -
      1.25 * Observable::PauliString("X").Expectation(state, {2});
  test.ExpectNear(hamiltonian.Expectation(state), expected, 1e-12,
                  "PauliSum adds its terms");
  test.Expect(hamiltonian.ToString() == "0.5 Z0 Z1 - 1.25 X2",
              "PauliSum prints its terms (got " + hamiltonian.ToString() +
                  ")");
  test.Expect(hamiltonian.MinimumNumberOfQubits() == 3,
              "PauliSum reports the qubits it needs");
}

void TestErrorsAreExceptions(TestContext& test) {
  bool caught = false;
  std::string message;
  try {
    Observable::PauliString("ZQ");
  } catch (const Error& error) {
    caught = true;
    message = error.message();
  }
  test.Expect(caught, "An invalid Pauli string throws quantum::Error");
  test.Expect(message.find("Q") != std::string::npos,
              "The error message names the bad letter (got: " + message +
                  ")");
  caught = false;
  try {
    PauliSum sum;
    sum.AddTerm(1.0, "ZZ", {0});
  } catch (const Error& error) {
    caught = !error.location().empty();
  }
  test.Expect(caught, "Errors carry the source location of the check");
}

constexpr testing::TestCase kTestCases[] = {
    {"Pauli sums", TestPauliSum},
    {"Errors are exceptions", TestErrorsAreExceptions},
    {"Observables", TestObservables},
    {"Observable measurement", TestObservableMeasurement},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Observables", quantum::kTestCases);
}
