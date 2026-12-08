// Tests for single qubits, multi-qubit states, and measurement statistics.
//
// Build and run:  make tests/qubits && ./build/debug/bin/tests/qubits
// All test programs:  make test

#include <algorithm>
#include <cstddef>
#include <random>
#include <vector>

#include "simulator_backend/observable.h"
#include "simulator_backend/qubit.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;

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

constexpr testing::TestCase kTestCases[] = {
    {"Qubits", TestQubits},
    {"State measurement", TestStateMeasurement},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Qubits", quantum::kTestCases);
}
