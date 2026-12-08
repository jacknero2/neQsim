// Tests for the compiler: scheduling, fusion, and specialization, against
// naive gate-by-gate execution.
//
// Build and run:  make tests/converter && ./build/debug/bin/tests/converter
// All test programs:  make test

#include <algorithm>
#include <cstddef>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "simulator_backend/converter.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/kernels.h"
#include "simulator_backend/qubit.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;
using testing::MaximumDifference;
using testing::RandomState;
using testing::Placed;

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

constexpr testing::TestCase kTestCases[] = {
    {"Converter vs naive execution", TestConverterMatchesNaiveExecution},
    {"Converter optimizations", TestConverterOptimizations},
    {"Pause is a barrier", TestPauseIsBarrier},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Converter", quantum::kTestCases);
}
