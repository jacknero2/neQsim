// Tests for Ising problems, Trotter convergence, Landau–Zener, the adiabatic
// limit, and pauses in annealing circuits.
//
// Build and run:  make tests/annealing && ./build/debug/bin/tests/annealing
// All test programs:  make test

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

#include "simulator_backend/annealing.h"
#include "simulator_backend/common.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/kernels.h"
#include "simulator_backend/observable.h"
#include "simulator_backend/quantum_simulator.h"
#include "simulator_backend/qubit.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;
using testing::MaximumDifference;
using testing::RandomState;

// Distance between two states up to a global phase:
// min over φ of ||a - e^{iφ} b|| = sqrt(2 - 2 |<a|b>|).
double PhaseInsensitiveDistance(const QuantumState& left,
                                const QuantumState& right) {
  const double overlap =
      std::abs(InnerProduct(left.amplitudes(), right.amplitudes()));
  return std::sqrt(std::max(0.0, 2.0 - 2.0 * overlap));
}

// Runs the Trotterized anneal of `problem` from |+>^n.
QuantumState TrotterizedAnneal(const IsingProblem& problem,
                               const AnnealingSchedule& schedule) {
  QuantumSimulator simulator(/*seed=*/0);
  const std::vector<int> qubits =
      simulator.AddQubits(problem.number_of_spins(), InitialState::kPlus);
  AddAnnealingCircuit(problem, schedule, qubits, &simulator);
  simulator.RunCircuit();
  return simulator.state();
}

// The same time steps without the Trotter split: each step applies the
// exact e^{-i H(s_k) Δt} of the full Hamiltonian.
QuantumState PiecewiseExactAnneal(const IsingProblem& problem,
                                  const AnnealingSchedule& schedule) {
  QuantumSimulator simulator(/*seed=*/0);
  const std::vector<int> qubits =
      simulator.AddQubits(problem.number_of_spins(), InitialState::kPlus);
  const Observable driver =
      IsingProblem::DriverObservable(problem.number_of_spins());
  const Observable problem_hamiltonian = problem.ToObservable();
  for (int step = 1; step <= schedule.number_of_steps; ++step) {
    const double s = schedule.StepMidpoint(step);
    const Observable hamiltonian =
        schedule.driver_strength(s) * driver +
        schedule.problem_strength(s) * problem_hamiltonian;
    simulator.AddGate(Gate::Evolution(hamiltonian, schedule.time_step()),
                      qubits);
  }
  simulator.RunCircuit();
  return simulator.state();
}


void TestIsingProblems(TestContext& test) {
  // QUBO energies equal x^T Q x for every assignment.
  std::mt19937_64 generator(19);
  std::normal_distribution<double> normal;
  std::vector<std::vector<double>> qubo(4, std::vector<double>(4));
  for (auto& row : qubo) {
    for (double& entry : row) entry = normal(generator);
  }
  const IsingProblem from_qubo = IsingProblem::FromQubo(qubo);
  double worst = 0.0;
  for (std::size_t index = 0; index < 16; ++index) {
    double cost = 0.0;
    for (std::size_t i = 0; i < 4; ++i) {
      for (std::size_t j = 0; j < 4; ++j) {
        const double x_i = static_cast<double>((index >> (3 - i)) & 1U);
        const double x_j = static_cast<double>((index >> (3 - j)) & 1U);
        cost += qubo[i][j] * x_i * x_j;
      }
    }
    worst = std::max(worst, std::abs(from_qubo.Energy(index) - cost));
  }
  test.Expect(worst < 1e-12, "QUBO energies equal x^T Q x");

  // MaxCut on a 4-cycle: the two alternating colorings cut all 4 edges.
  const IsingProblem square =
      IsingProblem::MaxCut(4, {{0, 1}, {1, 2}, {2, 3}, {3, 0}});
  test.ExpectNear(square.Energy({0, 0, 1, 1}), -2.0, 1e-12,
                  "MaxCut energy is minus the cut weight");
  const IsingProblem::GroundStates square_ground = square.FindGroundStates();
  test.ExpectNear(square_ground.energy, -4.0, 1e-12, "MaxCut optimum");
  test.Expect(square_ground.states == std::vector<std::size_t>{5, 10},
              "MaxCut optima are |0101> and |1010>");

  // Number partitioning: {3, 1, 1, 2, 2, 1} splits evenly (5 + 5).
  const IsingProblem partition =
      IsingProblem::NumberPartitioning({3, 1, 1, 2, 2, 1});
  test.ExpectNear(partition.Energy({0, 0, 0, 0, 0, 0}), 100.0, 1e-9,
                  "Partition energy is the squared difference");
  test.ExpectNear(partition.FindGroundStates().energy, 0.0, 1e-9,
                  "Perfect partition has energy 0");

  // Expected energy matches the dense observable.
  IsingProblem glass = IsingProblem::RandomSpinGlass(5, generator);
  glass.AddField(1, 0.4);
  glass.AddOffset(1.5);
  const QuantumState state = RandomState(5, generator);
  test.ExpectNear(glass.ExpectedEnergy(state),
                  glass.ToObservable().Expectation(state, {0, 1, 2, 3, 4}),
                  1e-10, "ExpectedEnergy matches the dense observable");

  // Repeated couplings accumulate into one term.
  IsingProblem accumulated(3);
  accumulated.AddCoupling(0, 2, 0.5);
  accumulated.AddCoupling(2, 0, 0.25);
  test.Expect(accumulated.couplings().size() == 1 &&
                  std::abs(accumulated.couplings()[0].strength - 0.75) <
                      1e-15,
              "Couplings accumulate in either order");
}

// The default schedule really is A(s) = 1 - s, B(s) = s. (On MSVC the two
// default lambdas once collapsed into one function; tests that use the
// schedule on both sides could not notice.)
void TestDefaultSchedule(TestContext& test) {
  const AnnealingSchedule schedule;
  for (double s : {0.0, 0.25, 0.7, 1.0}) {
    test.ExpectNear(schedule.driver_strength(s), 1.0 - s, 1e-15,
                    "Default A(s) = 1 - s at s = " + std::to_string(s));
    test.ExpectNear(schedule.problem_strength(s), s, 1e-15,
                    "Default B(s) = s at s = " + std::to_string(s));
  }
}

void TestTrotterConvergence(TestContext& test) {
  std::mt19937_64 generator(5);
  IsingProblem problem = IsingProblem::RandomSpinGlass(4, generator);
  problem.AddField(0, 0.3);
  problem.AddField(2, -0.2);
  for (TrotterOrder order : {TrotterOrder::kFirst, TrotterOrder::kSecond}) {
    const bool first_order = order == TrotterOrder::kFirst;
    const std::string name = first_order ? "first" : "second";
    std::vector<double> errors;
    for (int steps : {16, 32, 64}) {
      AnnealingSchedule schedule;
      schedule.total_time = 2.0;
      schedule.number_of_steps = steps;
      schedule.trotter_order = order;
      errors.push_back(
          PhaseInsensitiveDistance(TrotterizedAnneal(problem, schedule),
                                   PiecewiseExactAnneal(problem, schedule)));
    }
    // Doubling M divides the error by 2 (first order) or 4 (second).
    const double expected_ratio = first_order ? 2.0 : 4.0;
    for (std::size_t i = 0; i + 1 < errors.size(); ++i) {
      test.ExpectNear(errors[i] / errors[i + 1], expected_ratio,
                      0.15 * expected_ratio,
                      name + "-order Trotter error ratio when doubling M");
    }
  }
}

void TestLandauZener(TestContext& test) {
  // One spin, H(t) = (v t / 2) Z - (gap / 2) X, swept from t = -t0 to t0.
  // Starting in |0> (the ground state at -t0), the probability of still
  // being in |0> at +t0 is exp(-π gap² / (2 v)).
  constexpr double kGap = 1.0;
  constexpr double kHalfDuration = 40.0;
  IsingProblem spin(1);
  spin.AddField(0, 1.0);
  for (double sweep_rate : {1.0, 2.0, 4.0}) {
    AnnealingSchedule schedule;
    schedule.total_time = 2.0 * kHalfDuration;
    schedule.number_of_steps = 16000;
    schedule.driver_strength = [](double) { return kGap / 2.0; };
    schedule.problem_strength = [sweep_rate](double s) {
      return sweep_rate * kHalfDuration * (2.0 * s - 1.0) / 2.0;
    };
    QuantumSimulator simulator(/*seed=*/0);
    simulator.AddQubits(1, InitialState::kZero);
    AddAnnealingCircuit(spin, schedule, {0}, &simulator);
    simulator.RunCircuit();
    test.ExpectNear(simulator.state().Probability(0),
                    std::exp(-kPi * kGap * kGap / (2.0 * sweep_rate)), 0.02,
                    "Landau-Zener transition at v = " +
                        std::to_string(sweep_rate));
  }
}

void TestAdiabaticLimit(TestContext& test) {
  // A 6-vertex graph with a triangle (not bipartite).
  const IsingProblem problem = IsingProblem::MaxCut(
      6, {{0, 1}, {1, 2}, {2, 0}, {2, 3}, {3, 4}, {4, 5}, {5, 3}, {1, 4}});
  std::vector<double> success;
  for (double total_time : {1.0, 10.0, 40.0}) {
    AnnealingSchedule schedule;
    schedule.total_time = total_time;
    schedule.number_of_steps = static_cast<int>(10 * total_time) + 10;
    success.push_back(Anneal(problem, schedule).ground_state_probability);
  }
  test.Expect(success[0] < success[1] && success[1] < success[2],
              "Slower anneals reach the ground state more often");
  test.Expect(success[2] > 0.99, "A slow anneal finds the optimum (got " +
                                     std::to_string(success[2]) + ")");
}

void TestAnnealingPauses(TestContext& test) {
  std::mt19937_64 generator(8);
  const IsingProblem problem = IsingProblem::RandomSpinGlass(4, generator);
  for (TrotterOrder order : {TrotterOrder::kFirst, TrotterOrder::kSecond}) {
    AnnealingSchedule schedule;
    schedule.number_of_steps = 20;
    schedule.trotter_order = order;
    QuantumSimulator simulator(/*seed=*/0);
    const std::vector<int> qubits =
        simulator.AddQubits(4, InitialState::kPlus);
    AddAnnealingCircuit(problem, schedule, qubits, &simulator,
                        /*pause_every=*/5);
    int pauses = 0;
    while (simulator.RunCircuit() == RunStatus::kPaused) ++pauses;
    test.Expect(pauses == 3, "Pauses after steps 5, 10, 15");
    // Same gates, so no global phase to factor out.
    test.Expect(MaximumDifference(
                    simulator.state().amplitudes(),
                    TrotterizedAnneal(problem, schedule).amplitudes()) < 1e-12,
                "Pausing does not change the final state");
  }
}

constexpr testing::TestCase kTestCases[] = {
    {"Ising problems", TestIsingProblems},
    {"Default schedule", TestDefaultSchedule},
    {"Trotter convergence", TestTrotterConvergence},
    {"Landau-Zener transition", TestLandauZener},
    {"Adiabatic limit", TestAdiabaticLimit},
    {"Annealing pauses", TestAnnealingPauses},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Annealing", quantum::kTestCases);
}
