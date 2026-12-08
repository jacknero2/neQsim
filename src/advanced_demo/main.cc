// Advanced demonstrations: Grover's search and quantum phase estimation at
// a scale where the simulator does real work (about 20 seconds in the
// release build on a 6-core desktop).
//
// Both algorithms are built entirely from the public API. Grover's
// multi-controlled Z is decomposed into Toffoli gates through clean
// ancilla qubits, the way it would be compiled for hardware, since a
// dense 2^12 x 2^12 gate matrix would be impractical. Pauses let the
// program inspect the state mid-circuit, and measurement statistics are
// sampled from the final state. Each section prints the simulated numbers
// next to the analytic prediction and writes a PDF circuit diagram.
//
// Build and run:  make MODE=release advanced_demo
//                 ./build/release/bin/advanced_demo
// (The debug build works too but is much slower: -O0 plus sanitizers.)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "simulator_backend/quantum_simulator.h"

namespace {

using quantum::Gate;
using quantum::InitialState;
using quantum::kPi;
using quantum::Qubit;
using quantum::QuantumSimulator;
using quantum::RunStatus;

// ============================================================ Helpers

// `value` as a binary string of `width` bits, most significant first.
std::string ToBinary(std::size_t value, int width) {
  std::string bits;
  for (int bit = width - 1; bit >= 0; --bit) {
    bits += ((value >> bit) & 1U) ? '1' : '0';
  }
  return bits;
}

// Horizontal bar of length proportional to `probability` (40 = 100%).
std::string Bar(double probability) {
  return std::string(static_cast<std::size_t>(probability * 40.0 + 0.5),
                     '#');
}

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

// Draws `shots` samples from the current state without collapsing it and
// counts the values of the leading `width` qubits (the register of
// interest), ignoring the `trailing_qubits` after it.
std::map<std::size_t, int> SampleLeadingQubits(
    const quantum::QuantumState& state, int width, int trailing_qubits,
    int shots, std::mt19937_64& generator) {
  std::map<std::size_t, int> counts;
  for (std::size_t basis_index : state.Sample(shots, generator)) {
    ++counts[(basis_index >> trailing_qubits) &
             ((std::size_t{1} << width) - 1)];
  }
  return counts;
}

// Prints the `limit` most frequent outcomes of a shot histogram.
void PrintTopOutcomes(const std::map<std::size_t, int>& counts, int shots,
                      int width, std::size_t limit) {
  std::vector<std::pair<std::size_t, int>> sorted(counts.begin(),
                                                  counts.end());
  std::sort(sorted.begin(), sorted.end(),
            [](const auto& left, const auto& right) {
              return left.second > right.second;
            });
  for (std::size_t i = 0; i < std::min(limit, sorted.size()); ++i) {
    const double fraction = static_cast<double>(sorted[i].second) / shots;
    std::printf("    |%s>  %5d shots  %5.1f%%  %s\n",
                ToBinary(sorted[i].first, width).c_str(), sorted[i].second,
                100.0 * fraction, Bar(fraction).c_str());
  }
}

// ===================================================== Grover's search

// Lays out a Grover register: `search_qubits` data qubits followed by the
// ancillas the multi-controlled Z decomposition needs.
struct GroverRegister {
  std::vector<int> search;
  std::vector<int> ancillas;
};

// Number of clean ancillas AddMultiControlledZ needs for `qubits` qubits.
int AncillasNeeded(int qubits) { return std::max(0, qubits - 3); }

// Z on `qubits` controlled by all of them (flips the sign of |11...1>),
// decomposed into Toffolis: the AND of the first m-2 qubits is computed
// into a chain of ancillas, a CCZ applies the phase, and the chain is
// uncomputed so the ancillas return to |0>.
void AddMultiControlledZ(QuantumSimulator* simulator,
                         const std::vector<int>& qubits,
                         const std::vector<int>& ancillas) {
  const std::size_t m = qubits.size();
  if (m == 1) {
    simulator->AddGate("Z", qubits);
    return;
  }
  if (m == 2) {
    simulator->AddGate("CZ", qubits);
    return;
  }
  if (m == 3) {
    simulator->AddGate("CCZ", qubits);
    return;
  }
  // chain[i] holds the AND of qubits[0..i+1].
  std::vector<std::vector<int>> chain;
  chain.push_back({qubits[0], qubits[1], ancillas[0]});
  for (std::size_t i = 2; i + 2 < m; ++i) {
    chain.push_back({qubits[i], ancillas[i - 2], ancillas[i - 1]});
  }
  for (const std::vector<int>& toffoli : chain) {
    simulator->AddGate("CCX", toffoli);
  }
  simulator->AddGate("CCZ",
                     {ancillas[m - 4], qubits[m - 2], qubits[m - 1]});
  for (auto toffoli = chain.rbegin(); toffoli != chain.rend(); ++toffoli) {
    simulator->AddGate("CCX", *toffoli);
  }
}

// Adds a single-qubit gate to every qubit in `qubits`.
void AddToEach(QuantumSimulator* simulator, const std::string& name,
               const std::vector<int>& qubits) {
  for (int qubit : qubits) simulator->AddGate(name, {qubit});
}

// Oracle: flips the sign of |marked>. X gates map |marked> to |11...1>,
// the multi-controlled Z flips its sign, and the X gates are undone.
void AddOracle(QuantumSimulator* simulator, const GroverRegister& reg,
               std::size_t marked) {
  const int width = static_cast<int>(reg.search.size());
  std::vector<int> zero_bits;
  for (int i = 0; i < width; ++i) {
    if (((marked >> (width - 1 - i)) & 1U) == 0) {
      zero_bits.push_back(reg.search[static_cast<std::size_t>(i)]);
    }
  }
  AddToEach(simulator, "X", zero_bits);
  AddMultiControlledZ(simulator, reg.search, reg.ancillas);
  AddToEach(simulator, "X", zero_bits);
}

// Diffusion (inversion about the mean): H X (MCZ) X H on the search
// register, which reflects the state about the uniform superposition.
void AddDiffusion(QuantumSimulator* simulator, const GroverRegister& reg) {
  AddToEach(simulator, "H", reg.search);
  AddToEach(simulator, "X", reg.search);
  AddMultiControlledZ(simulator, reg.search, reg.ancillas);
  AddToEach(simulator, "X", reg.search);
  AddToEach(simulator, "H", reg.search);
}

// Creates the register in a simulator: search qubits, then ancillas.
GroverRegister AddGroverRegister(QuantumSimulator* simulator,
                                 int search_qubits) {
  GroverRegister reg;
  reg.search = simulator->AddQubits(search_qubits, InitialState::kZero);
  const int ancillas = AncillasNeeded(search_qubits);
  if (ancillas > 0) {
    reg.ancillas = simulator->AddQubits(ancillas, InitialState::kZero);
  }
  return reg;
}

void RunGroverSearch() {
  constexpr int kSearchQubits = 12;
  constexpr std::size_t kItems = std::size_t{1} << kSearchQubits;
  constexpr std::size_t kMarked = 0b101101110010;  // The item to find.
  constexpr int kShots = 10000;
  constexpr int kReportEvery = 5;  // Pause every few iterations.
  const int ancillas = AncillasNeeded(kSearchQubits);
  // Optimal number of iterations: floor(π/4 · sqrt(N)).
  const int iterations = static_cast<int>(
      std::floor(kPi / 4.0 * std::sqrt(static_cast<double>(kItems))));
  // Each iteration rotates the state by 2θ toward |marked>.
  const double theta =
      std::asin(1.0 / std::sqrt(static_cast<double>(kItems)));

  PrintTitle("Grover's search: find |" + ToBinary(kMarked, kSearchQubits) +
             "> among " + std::to_string(kItems) + " items");
  std::cout << "  " << kSearchQubits << " search qubits + " << ancillas
            << " ancillas = " << kSearchQubits + ancillas
            << " qubits. A classical search needs ~" << kItems / 2
            << " lookups;\n  Grover needs " << iterations
            << " oracle calls.\n\n"
            << "  One iteration on a 4-qubit instance (oracle for |1011>, "
               "then diffusion;\n  the 5th wire is the ancilla):\n";
  {
    QuantumSimulator small;
    const GroverRegister small_register = AddGroverRegister(&small, 4);
    AddOracle(&small, small_register, 0b1011);
    AddDiffusion(&small, small_register);
    small.PrintCircuitDiagram();
  }
  {
    QuantumSimulator one_iteration;
    const GroverRegister full_register =
        AddGroverRegister(&one_iteration, kSearchQubits);
    AddOracle(&one_iteration, full_register, kMarked);
    AddDiffusion(&one_iteration, full_register);
    one_iteration.GenerateCircuitDiagram("grover_iteration.pdf");
  }

  // Full circuit: uniform superposition, then the iterations, pausing
  // periodically so the amplification can be watched.
  QuantumSimulator simulator(/*seed=*/1);
  const GroverRegister reg = AddGroverRegister(&simulator, kSearchQubits);
  AddToEach(&simulator, "H", reg.search);
  simulator.AddPause();
  for (int iteration = 1; iteration <= iterations; ++iteration) {
    AddOracle(&simulator, reg, kMarked);
    AddDiffusion(&simulator, reg);
    if (iteration % kReportEvery == 0 || iteration == iterations) {
      simulator.AddPause();
    }
  }
  simulator.AddMeasurement(reg.search);
  std::cout << "\n  Full circuit: " << simulator.number_of_operations()
            << " operations.\n\n"
            << "  Probability of the marked item as the iterations run:\n"
            << "    iteration   simulated   theory sin^2((2k+1)θ)\n";

  const auto start = std::chrono::steady_clock::now();
  // Ancillas are |0>, so |marked> lives at basis index marked << ancillas.
  const std::size_t marked_index = kMarked << ancillas;
  int iteration = 0;
  RunStatus status = simulator.RunCircuit();
  while (status == RunStatus::kPaused) {
    const double simulated = simulator.state().Probability(marked_index);
    const double theory = std::pow(std::sin((2 * iteration + 1) * theta), 2);
    std::printf("    %9d   %9.4f   %9.4f   %s\n", iteration, simulated,
                theory, Bar(simulated).c_str());
    std::fflush(stdout);
    if (iteration == iterations) break;  // Leave the measurement for later.
    iteration = std::min(iterations, (iteration / kReportEvery + 1) *
                                         kReportEvery);
    status = simulator.RunCircuit();
  }
  const double seconds = SecondsSince(start);

  // Statistics from the final state, then the circuit's own measurement.
  std::mt19937_64 generator(7);
  const std::map<std::size_t, int> counts = SampleLeadingQubits(
      simulator.state(), kSearchQubits, ancillas, kShots, generator);
  simulator.RunCircuit();
  std::cout << "\n  Simulated in " << seconds << " s. Measured: "
            << simulator.measurement_results().back().ToString() << "\n\n  "
            << kShots << " samples from the final state:\n";
  PrintTopOutcomes(counts, kShots, kSearchQubits, 3);
  const auto found = counts.find(kMarked);
  const double success =
      found == counts.end() ? 0.0
                            : static_cast<double>(found->second) / kShots;
  std::printf("  Success rate %.2f%% (theory %.2f%%)\n", 100.0 * success,
              100.0 * std::pow(std::sin((2 * iterations + 1) * theta), 2));
}

// =========================================== Quantum phase estimation

// Inverse quantum Fourier transform on `qubits` (first = most
// significant). Reverses the standard QFT: swap the bit order, then for
// each qubit from last to first undo its controlled phases and apply H.
void AddInverseQft(QuantumSimulator* simulator,
                   const std::vector<int>& qubits) {
  const int count = static_cast<int>(qubits.size());
  auto qubit = [&qubits](int index) {
    return qubits[static_cast<std::size_t>(index)];
  };
  for (int i = 0; i < count / 2; ++i) {
    simulator->AddGate("SWAP", {qubit(i), qubit(count - 1 - i)});
  }
  for (int target = count - 1; target >= 0; --target) {
    for (int control = count - 1; control > target; --control) {
      const double angle = -2.0 * kPi / std::pow(2.0, control - target + 1);
      simulator->AddGate("CP", {qubit(control), qubit(target)}, {angle});
    }
    simulator->AddGate("H", {qubit(target)});
  }
}

void RunPhaseEstimation() {
  constexpr int kCountingQubits = 24;
  constexpr std::size_t kStates = std::size_t{1} << kCountingQubits;
  constexpr double kPhase = 1.0 / 3.0;  // Unknown phase φ to estimate.
  constexpr int kShots = 10000;
  const int target = kCountingQubits;  // Last qubit holds the eigenstate.

  PrintTitle("Quantum phase estimation: U = P(2πφ), φ = 1/3, " +
             std::to_string(kCountingQubits) + " counting qubits");
  std::cout << "  U|1> = e^{2πiφ}|1>. The readout x estimates φ ≈ x/2^"
            << kCountingQubits << "; since 1/3 is not a dyadic\n"
            << "  fraction, the outcome is spread over the nearest "
               "values.\n";

  QuantumSimulator simulator(/*seed=*/3);
  const std::vector<int> counting =
      simulator.AddQubits(kCountingQubits, InitialState::kZero);
  simulator.AddQubit(Qubit::One());  // Eigenstate of U.

  // Superpose the counting register, then kick back the phase: counting
  // qubit j controls U^(2^(n-1-j)), so its weight in the readout is
  // 2^(n-1-j).
  AddToEach(&simulator, "H", counting);
  for (int j = 0; j < kCountingQubits; ++j) {
    const double power = std::pow(2.0, kCountingQubits - 1 - j);
    simulator.AddGate("CP", {counting[static_cast<std::size_t>(j)], target},
                      {2.0 * kPi * kPhase * power});
  }
  AddInverseQft(&simulator, counting);
  simulator.AddPause();  // Inspect the distribution before measuring.
  simulator.AddMeasurement(counting);
  std::cout << "  Circuit: " << simulator.number_of_operations()
            << " operations on " << simulator.number_of_qubits()
            << " qubits.\n";
  simulator.GenerateCircuitDiagram("phase_estimation_circuit.pdf");

  const auto start = std::chrono::steady_clock::now();
  simulator.RunCircuit();
  const double seconds = SecondsSince(start);

  // Distribution of the counting register (the target stays |1>, so each
  // readout x lives at basis index 2x + 1).
  std::vector<std::pair<double, std::size_t>> distribution;
  for (std::size_t x = 0; x < kStates; ++x) {
    distribution.emplace_back(simulator.state().Probability(2 * x + 1), x);
  }
  std::partial_sort(distribution.begin(), distribution.begin() + 4,
                    distribution.end(), std::greater<>());
  std::cout << "\n  Simulated in " << seconds
            << " s. Most likely readouts:\n"
            << "    readout x" << std::string(kCountingQubits - 8, ' ')
            << "  x/2^" << kCountingQubits << "     simulated   theory\n";
  for (std::size_t i = 0; i < 4; ++i) {
    const std::size_t x = distribution[i].second;
    // Theory: |(1/N) Σ_k e^{2πik(φ - x/N)}|^2 (a geometric series).
    const double delta =
        kPhase - static_cast<double>(x) / static_cast<double>(kStates);
    std::complex<double> sum = 0.0;
    for (std::size_t k = 0; k < kStates; ++k) {
      sum += std::polar(1.0, 2.0 * kPi * static_cast<double>(k) * delta);
    }
    const double theory = std::norm(sum) / (static_cast<double>(kStates) *
                                            static_cast<double>(kStates));
    std::printf("    |%s>  %.8f   %9.4f   %6.4f  %s\n",
                ToBinary(x, kCountingQubits).c_str(),
                static_cast<double>(x) / static_cast<double>(kStates),
                distribution[i].first, theory,
                Bar(distribution[i].first).c_str());
  }

  std::mt19937_64 generator(11);
  const std::map<std::size_t, int> counts = SampleLeadingQubits(
      simulator.state(), kCountingQubits, 1, kShots, generator);
  simulator.RunCircuit();
  std::cout << "\n  " << kShots << " samples:\n";
  PrintTopOutcomes(counts, kShots, kCountingQubits, 3);
  const auto best = std::max_element(
      counts.begin(), counts.end(), [](const auto& left, const auto& right) {
        return left.second < right.second;
      });
  const double estimate =
      static_cast<double>(best->first) / static_cast<double>(kStates);
  std::printf("  Estimated φ = %.8f (true 1/3 = %.8f, error %.1e)\n",
              estimate, kPhase, std::abs(estimate - kPhase));
}

}  // namespace

int main() {
  const auto start = std::chrono::steady_clock::now();
  RunGroverSearch();
  RunPhaseEstimation();
  std::printf("\nTotal time: %.1f s\n", SecondsSince(start));
  return 0;
}
