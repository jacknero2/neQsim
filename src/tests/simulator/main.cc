// Tests for the QuantumSimulator API: pause and resume, reproducibility, and
// custom gates.
//
// Build and run:  make tests/simulator && ./build/debug/bin/tests/simulator
// All test programs:  make test

#include <cstdint>
#include <vector>

#include "gates.h"
#include "matrix.h"
#include "observable.h"
#include "quantum_simulator.h"
#include "qubit.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;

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

constexpr testing::TestCase kTestCases[] = {
    {"Simulator pause and resume", TestSimulatorPauseAndResume},
    {"Simulator reproducibility", TestSimulatorReproducibility},
    {"Simulator custom gates", TestSimulatorCustomGates},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Simulator", quantum::kTestCases);
}
