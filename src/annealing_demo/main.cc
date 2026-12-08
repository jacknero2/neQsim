// Quantum annealing demonstrations, simulated as Trotterized gate circuits.
//
//   1. One Trotter step as a circuit, for a 3-spin problem.
//   2. Trotter error: the gate circuit against exact evolution of the same
//      time steps, for first- and second-order splitting.
//   3. Landau–Zener: a single spin swept through an avoided crossing,
//      against the exact formula for the transition probability.
//   4. The minimum gap: for a 7-spin spin glass, how close the state
//      stays to the instantaneous ground state during fast and slow
//      anneals, next to the spectral gap of H(s).
//   5. MaxCut on an 18-vertex graph: success probability against anneal
//      time (the adiabatic speed limit), and sampled cuts.
//
// Build and run:  make MODE=release annealing_demo
//                 ./build/release/bin/annealing_demo

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "simulator_backend/annealing.h"
#include "simulator_backend/kernels.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/quantum_simulator.h"

namespace {

using quantum::AnnealingResult;
using quantum::AnnealingSchedule;
using quantum::Edge;
using quantum::InitialState;
using quantum::IsingProblem;
using quantum::kPi;
using quantum::QuantumSimulator;
using quantum::QuantumState;
using quantum::RunStatus;
using quantum::TrotterOrder;

// ============================================================ Helpers

// Prints a section title.
void PrintTitle(const std::string& title) {
  std::cout << "\n" << std::string(72, '=') << "\n  " << title << "\n"
            << std::string(72, '=') << "\n";
}

// Seconds elapsed since `start`.
double SecondsSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                       start)
      .count();
}

// `value` as a binary string of `width` bits, most significant first.
std::string ToBinary(std::size_t value, int width) {
  std::string bits;
  for (int bit = width - 1; bit >= 0; --bit) {
    bits += ((value >> bit) & 1U) ? '1' : '0';
  }
  return bits;
}

// Horizontal bar of length proportional to `fraction` (20 = 100%).
std::string Bar(double fraction) {
  return std::string(
      static_cast<std::size_t>(std::clamp(fraction, 0.0, 1.0) * 20.0 + 0.5),
      '#');
}

// Distance between two states up to a global phase.
double PhaseInsensitiveDistance(const QuantumState& left,
                                const QuantumState& right) {
  const double overlap =
      std::abs(quantum::InnerProduct(left.amplitudes(), right.amplitudes()));
  return std::sqrt(std::max(0.0, 2.0 - 2.0 * overlap));
}

// Runs the Trotterized anneal from |+>^n and returns the final state.
QuantumState TrotterizedAnneal(const IsingProblem& problem,
                               const AnnealingSchedule& schedule) {
  QuantumState state;
  quantum::Anneal(problem, schedule, &state);
  return state;
}

// The same time steps, each applied as the exact e^{-i H(s_k) Δt}, which
// is computed by diagonalizing the dense matrix of H(s_k).
QuantumState PiecewiseExactAnneal(const IsingProblem& problem,
                                  const AnnealingSchedule& schedule) {
  const int spins = problem.number_of_spins();
  const quantum::Matrix driver = IsingProblem::DriverObservable(spins).matrix();
  const quantum::Matrix problem_matrix = problem.ToObservable().matrix();
  std::vector<int> qubits(static_cast<std::size_t>(spins));
  for (int spin = 0; spin < spins; ++spin) {
    qubits[static_cast<std::size_t>(spin)] = spin;
  }
  QuantumState state(quantum::StateVector(std::size_t{1} << spins, 1.0));
  for (int step = 1; step <= schedule.number_of_steps; ++step) {
    const double s = schedule.StepMidpoint(step);
    const quantum::EigenDecomposition spectrum = quantum::DiagonalizeHermitian(
        driver * quantum::Complex(schedule.driver_strength(s)) +
        problem_matrix * quantum::Complex(schedule.problem_strength(s)));
    // e^{-iHΔt} = V diag(e^{-iλΔt}) V†.
    std::vector<quantum::Complex> phases;
    for (double eigenvalue : spectrum.eigenvalues) {
      phases.push_back(std::polar(1.0, -eigenvalue * schedule.time_step()));
    }
    quantum::ApplyMatrix(spectrum.eigenvectors.Adjoint(), qubits, &state);
    quantum::ApplyDiagonal(phases, qubits, &state);
    quantum::ApplyMatrix(spectrum.eigenvectors, qubits, &state);
  }
  return state;
}

// ================================================ 1. One Trotter step

void ShowTrotterCircuit() {
  PrintTitle("1. The circuit: two second-order Trotter steps on 3 spins");
  IsingProblem problem(3);
  problem.AddField(0, 0.5);
  problem.AddCoupling(0, 1, 1.0);
  problem.AddCoupling(1, 2, -1.0);
  std::cout << problem.ToString();

  AnnealingSchedule schedule;
  schedule.total_time = 1.0;
  schedule.number_of_steps = 2;
  QuantumSimulator simulator(/*seed=*/0);
  const std::vector<int> qubits =
      simulator.AddQubits(3, InitialState::kPlus);
  quantum::AddAnnealingCircuit(problem, schedule, qubits, &simulator);
  std::cout << "\nHalf a driver layer (RX), then per step the problem layer "
               "(RZ, RZZ) and\na driver layer that merges the two half "
               "steps around it:\n\n";
  simulator.PrintCircuitDiagram();
  simulator.GenerateCircuitDiagram("annealing_circuit.pdf");
}

// ================================================= 2. Trotter error

void ShowTrotterError() {
  PrintTitle("2. Trotter error: gate circuit vs exact steps (5 spins, T = 4)");
  std::mt19937_64 generator(3);
  IsingProblem problem = IsingProblem::RandomSpinGlass(5, generator);
  problem.AddField(0, 0.3);
  std::printf("%8s  %16s  %16s\n", "steps M", "first order", "second order");
  double previous[2] = {0.0, 0.0};
  for (int steps : {8, 16, 32, 64, 128}) {
    AnnealingSchedule schedule;
    schedule.total_time = 4.0;
    schedule.number_of_steps = steps;
    const QuantumState exact = PiecewiseExactAnneal(problem, schedule);
    std::printf("%8d", steps);
    int column = 0;
    for (TrotterOrder order : {TrotterOrder::kFirst, TrotterOrder::kSecond}) {
      schedule.trotter_order = order;
      const double error = PhaseInsensitiveDistance(
          TrotterizedAnneal(problem, schedule), exact);
      if (previous[column] > 0.0) {
        std::printf("  %9.2e (÷%3.1f)", error, previous[column] / error);
      } else {
        std::printf("  %9.2e       ", error);
      }
      previous[column++] = error;
    }
    std::printf("\n");
  }
  std::cout << "Doubling M divides the error by 2 (first order, O(Δt)) or "
               "by 4 (second\norder, O(Δt²)), at the same gate count.\n";
}

// ================================================== 3. Landau–Zener

void ShowLandauZener() {
  PrintTitle("3. Landau–Zener: one spin through an avoided crossing");
  // H(t) = (v t / 2) Z - (gap / 2) X for t from -t0 to t0. Starting in
  // |0>, the probability of a diabatic transition (ending in |0> rather
  // than the new ground state |1>) is exp(-π gap² / (2 v)).
  constexpr double kGap = 1.0;
  constexpr double kHalfDuration = 80.0;
  IsingProblem spin(1);
  spin.AddField(0, 1.0);
  std::printf("%12s  %12s  %12s  %12s\n", "sweep rate v", "simulated",
              "theory", "difference");
  for (double sweep_rate : {0.5, 1.0, 2.0, 4.0, 8.0}) {
    AnnealingSchedule schedule;
    schedule.total_time = 2.0 * kHalfDuration;
    schedule.number_of_steps = 32000;
    schedule.driver_strength = [](double) { return kGap / 2.0; };
    schedule.problem_strength = [sweep_rate](double s) {
      return sweep_rate * kHalfDuration * (2.0 * s - 1.0) / 2.0;
    };
    QuantumSimulator simulator(/*seed=*/0);
    simulator.AddQubits(1, InitialState::kZero);
    quantum::AddAnnealingCircuit(spin, schedule, {0}, &simulator);
    simulator.RunCircuit();
    const double simulated = simulator.state().Probability(0);
    const double theory = std::exp(-kPi * kGap * kGap / (2.0 * sweep_rate));
    std::printf("%12.1f  %12.4f  %12.4f  %+12.4f\n", sweep_rate, simulated,
                theory, simulated - theory);
  }
  std::cout << "The formula is for an infinite sweep; the remaining "
               "difference shrinks as\n1/t0 when the sweep window grows.\n";
}

// ================================================ 4. The minimum gap

void ShowMinimumGap() {
  PrintTitle("4. The minimum gap: staying in the instantaneous ground state");
  constexpr int kSpins = 7;
  constexpr int kSteps = 4000;
  constexpr int kSamples = 20;
  // An instance (picked by scanning seeds) whose smallest gap lies inside
  // the sweep rather than at its end.
  std::mt19937_64 generator(4);
  IsingProblem problem = IsingProblem::RandomSpinGlass(kSpins, generator);
  // Random fields break the global spin-flip symmetry, so the final ground
  // state is unique and well separated.
  std::normal_distribution<double> small_field(0.0, 0.3);
  for (int spin = 0; spin < kSpins; ++spin) {
    problem.AddField(spin, small_field(generator));
  }

  // Spectrum of H(s) at the pause points s = k / kSamples. The matrices
  // are built directly: H_D |z> = -Σ_i |z with bit i flipped>, and H_P is
  // diagonal with the energies.
  const std::size_t dimension = std::size_t{1} << kSpins;
  quantum::Matrix driver(dimension, dimension);
  quantum::Matrix problem_matrix(dimension, dimension);
  for (std::size_t index = 0; index < dimension; ++index) {
    problem_matrix(index, index) = problem.Energy(index);
    for (int spin = 0; spin < kSpins; ++spin) {
      driver(index ^ (std::size_t{1} << spin), index) = -1.0;
    }
  }
  std::vector<double> gaps;
  std::vector<std::vector<quantum::Complex>> ground_states;
  for (int sample = 1; sample <= kSamples; ++sample) {
    const double s = static_cast<double>(sample) / kSamples;
    const quantum::EigenDecomposition spectrum =
        quantum::DiagonalizeHermitian(driver * quantum::Complex(1.0 - s) +
                                      problem_matrix * quantum::Complex(s));
    gaps.push_back(spectrum.eigenvalues[1] - spectrum.eigenvalues[0]);
    std::vector<quantum::Complex> ground(spectrum.eigenvectors.rows());
    for (std::size_t i = 0; i < ground.size(); ++i) {
      ground[i] = spectrum.eigenvectors(i, 0);
    }
    ground_states.push_back(std::move(ground));
  }

  // Overlap with the instantaneous ground state, at each pause.
  const std::vector<double> total_times = {2.0, 20.0, 400.0};
  std::vector<std::vector<double>> overlaps;
  for (double total_time : total_times) {
    AnnealingSchedule schedule;
    schedule.total_time = total_time;
    schedule.number_of_steps = kSteps;
    QuantumSimulator simulator(/*seed=*/0);
    const std::vector<int> qubits =
        simulator.AddQubits(kSpins, InitialState::kPlus);
    quantum::AddAnnealingCircuit(problem, schedule, qubits, &simulator,
                                 /*pause_every=*/kSteps / kSamples);
    std::vector<double> row;
    for (std::size_t sample = 0; sample < ground_states.size(); ++sample) {
      simulator.RunCircuit();  // Stops at the next pause, or the end.
      row.push_back(std::norm(quantum::InnerProduct(
          ground_states[sample], simulator.state().amplitudes())));
    }
    overlaps.push_back(row);
  }

  std::printf("%6s  %8s", "s", "gap");
  for (double total_time : total_times) {
    std::printf("  |<ground|ψ>|² at T = %-5.0f ", total_time);
  }
  std::printf("\n");
  const std::size_t minimum =
      static_cast<std::size_t>(std::min_element(gaps.begin(), gaps.end()) -
                               gaps.begin());
  for (std::size_t sample = 0; sample < gaps.size(); ++sample) {
    std::printf("%6.2f  %8.4f",
                static_cast<double>(sample + 1) / kSamples, gaps[sample]);
    for (const std::vector<double>& row : overlaps) {
      std::printf("  %6.4f %-20s", row[sample], Bar(row[sample]).c_str());
    }
    std::printf("%s\n", sample == minimum ? " <- minimum gap" : "");
  }
  std::cout << "A fast anneal loses the ground state near the minimum gap; "
               "a slow one\nfollows it to the end (the adiabatic theorem).\n";
}

// ===================================================== 5. MaxCut

// A ring of `vertices` plus `chords` random edges between distinct,
// non-adjacent vertices.
std::vector<Edge> RingWithChords(int vertices, int chords,
                                 std::mt19937_64& generator) {
  std::vector<Edge> edges;
  for (int vertex = 0; vertex < vertices; ++vertex) {
    edges.push_back({vertex, (vertex + 1) % vertices});
  }
  std::uniform_int_distribution<int> pick(0, vertices - 1);
  while (static_cast<int>(edges.size()) < vertices + chords) {
    int first = pick(generator);
    int second = pick(generator);
    if (first > second) std::swap(first, second);
    const bool adjacent =
        second - first <= 1 || (first == 0 && second == vertices - 1);
    const bool repeated = std::any_of(
        edges.begin(), edges.end(), [&](const Edge& edge) {
          return std::min(edge.first, edge.second) == first &&
                 std::max(edge.first, edge.second) == second;
        });
    if (!adjacent && !repeated) edges.push_back({first, second});
  }
  return edges;
}

void ShowMaxCut() {
  constexpr int kVertices = 18;
  PrintTitle("5. MaxCut on a " + std::to_string(kVertices) +
             "-vertex graph: the adiabatic speed limit");
  std::mt19937_64 generator(2026);
  const std::vector<Edge> edges = RingWithChords(kVertices, 10, generator);
  const IsingProblem problem = IsingProblem::MaxCut(kVertices, edges);
  const IsingProblem::GroundStates ground_states = problem.FindGroundStates();
  std::printf("%d vertices, %zu edges; brute force: maximum cut %.0f, "
              "%zu optimal assignments\n\n",
              kVertices, edges.size(), -ground_states.energy,
              ground_states.states.size());

  std::printf("%8s %7s %8s  %10s %10s  %8s  %s\n", "time T", "steps",
              "gates", "<cut>", "P(optimal)", "seconds", "");
  QuantumState slowest_state;
  for (double total_time : {1.0, 2.0, 5.0, 10.0, 20.0, 40.0}) {
    AnnealingSchedule schedule;
    schedule.total_time = total_time;
    schedule.number_of_steps = std::max(20, static_cast<int>(10 * total_time));
    QuantumSimulator simulator(/*seed=*/0);
    const std::vector<int> qubits =
        simulator.AddQubits(kVertices, InitialState::kPlus);
    quantum::AddAnnealingCircuit(problem, schedule, qubits, &simulator);
    const auto start = std::chrono::steady_clock::now();
    simulator.RunCircuit();
    const double seconds = SecondsSince(start);
    const AnnealingResult result =
        quantum::AnalyzeAnnealing(problem, ground_states, simulator.state());
    std::printf("%8.0f %7d %8d  %10.3f %10.4f  %8.2f  %s\n", total_time,
                schedule.number_of_steps, simulator.number_of_operations(),
                -result.expected_energy, result.ground_state_probability,
                seconds, Bar(result.ground_state_probability).c_str());
    slowest_state = simulator.state();
  }

  // Measure the slowest anneal's final state many times.
  constexpr int kShots = 1000;
  std::map<std::size_t, int> counts;
  for (std::size_t outcome : slowest_state.Sample(kShots, generator)) {
    ++counts[outcome];
  }
  std::vector<std::pair<int, std::size_t>> sorted;
  for (const auto& [outcome, count] : counts) {
    sorted.emplace_back(count, outcome);
  }
  std::sort(sorted.rbegin(), sorted.rend());
  std::printf("\n%d measurements of the T = 40 state (most frequent):\n",
              kShots);
  for (std::size_t i = 0; i < std::min<std::size_t>(5, sorted.size()); ++i) {
    const auto [count, outcome] = sorted[i];
    std::printf("  %s  cut %2.0f  %4d shots%s\n",
                ToBinary(outcome, kVertices).c_str(), -problem.Energy(outcome),
                count,
                problem.Energy(outcome) <= ground_states.energy + 1e-9
                    ? "  (optimal)"
                    : "");
  }
  std::cout << "Each bit is a vertex's side of the cut; flipping every bit "
               "gives the same cut.\n";
}

}  // namespace

int main() {
  const auto start = std::chrono::steady_clock::now();
  for (void (*section)() : {ShowTrotterCircuit, ShowTrotterError,
                            ShowLandauZener, ShowMinimumGap, ShowMaxCut}) {
    const auto section_start = std::chrono::steady_clock::now();
    section();
    std::printf("(%.1f s)\n", SecondsSince(section_start));
  }
  std::printf("\nTotal time: %.1f s\n", SecondsSince(start));
  return 0;
}
