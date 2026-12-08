// Analysis of states and results: Bloch vectors, reduced density matrices,
// entanglement entropy, sampling, confidence intervals, annealing metrics,
// and the low spectrum of H(s) = A H_D + B H_P.

#ifndef NEQSIM_APP_ANALYSIS_H_
#define NEQSIM_APP_ANALYSIS_H_

#include <cstdint>
#include <utility>
#include <vector>

#include "simulator_backend/annealing.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/qubit.h"

namespace neqsim {

struct BlochVector {
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  double Length() const;  // 1 for a pure single-qubit state, less if mixed.
};

// Bloch vector of one qubit's reduced state.
BlochVector QubitBlochVector(const quantum::QuantumState& state, int qubit);

// Reduced density matrix of `qubits` (at most 12), first listed qubit as
// the most significant bit.
quantum::Matrix ReducedDensityMatrix(const quantum::QuantumState& state,
                                     const std::vector<int>& qubits);

// Von Neumann entropy, in bits, of `subsystem` in a pure state. Uses
// whichever side of the cut is smaller (at most 10 qubits).
double EntanglementEntropy(const quantum::QuantumState& state,
                           const std::vector<int>& subsystem);

// |<left|right>|^2.
double StateFidelity(const quantum::QuantumState& left,
                     const quantum::QuantumState& right);

// min over φ of || left - e^{iφ} right ||, computed directly (not from the
// overlap, whose square root would amplify rounding to ~1e-8).
double PhaseInsensitiveDistance(const quantum::QuantumState& left,
                                const quantum::QuantumState& right);

struct AmplitudeEntry {
  std::size_t index = 0;
  quantum::Complex amplitude;
  double probability = 0.0;
};

// The `count` basis states with the largest probabilities, largest first.
std::vector<AmplitudeEntry> LargestAmplitudes(
    const quantum::QuantumState& state, std::size_t count);

// Draws `shots` samples of `qubits` from `state` without collapsing it.
// Outcomes are the measured bits in the listed order (first = most
// significant); sorted by count, most frequent first.
std::vector<std::pair<std::size_t, int>> SampleCounts(
    const quantum::QuantumState& state, const std::vector<int>& qubits,
    int shots, std::uint64_t seed);

struct Interval {
  double estimate = 0.0;
  double low = 0.0;
  double high = 0.0;
};

// 95% Wilson score interval for a proportion `successes` / `trials`.
Interval WilsonInterval(long long successes, long long trials);

// Median of `values` with a 95% percentile-bootstrap interval.
Interval BootstrapMedian(const std::vector<double>& values,
                         int resamples = 2000, std::uint64_t seed = 12345);

// Time to reach the solution with 99% confidence by repeating an anneal
// of length `anneal_time` that succeeds with `success_probability`:
// T ln(0.01) / ln(1 - p). Infinite when p = 0.
double TimeToSolution99(double anneal_time, double success_probability);

// Highest energy over all basis states (brute force).
double MaximumEnergy(const quantum::IsingProblem& problem);

// (E_max - <E>) / (E_max - E_min): 1 at the optimum, 0 at the worst.
double ApproximationRatio(double expected_energy, double minimum_energy,
                          double maximum_energy);

struct LowSpectrum {
  std::vector<double> energies;  // Lowest eigenvalues, ascending.
  std::vector<quantum::Complex> ground_state;
  // True when the problem has no fields: the levels are then those of the
  // sector even under flipping every spin, the only one an anneal from
  // |+>^n can reach.
  bool even_sector = false;
  double Gap() const;  // energies[1] - energies[0], or 0.
};

// Lowest eigenpairs of A H_D + B H_P with H_D = -Σ X_i, by Lanczos
// iteration with full reorthogonalization (no dense matrix). Accurate for
// the two lowest levels; at most 16 spins. For a problem without fields
// the levels are those of the spin-flip-even sector (see even_sector).
LowSpectrum IsingLowSpectrum(const quantum::IsingProblem& problem,
                             double driver_strength, double problem_strength);

}  // namespace neqsim

#endif  // NEQSIM_APP_ANALYSIS_H_
