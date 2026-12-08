#include "app/analysis.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <random>
#include <set>

#include "simulator_backend/common.h"
#include "simulator_backend/kernels.h"

namespace neqsim {

namespace {

using quantum::Complex;
using quantum::Matrix;
using quantum::QuantumState;

constexpr int kMaximumReducedQubits = 12;
constexpr int kMaximumEntropyQubits = 10;
constexpr int kMaximumSpectrumSpins = 16;
constexpr int kLanczosIterations = 80;

std::size_t BitOfQubit(int qubit, int number_of_qubits) {
  return std::size_t{1} << static_cast<std::size_t>(number_of_qubits - 1 -
                                                    qubit);
}

}  // namespace

double BlochVector::Length() const { return std::sqrt(x * x + y * y + z * z); }

BlochVector QubitBlochVector(const QuantumState& state, int qubit) {
  const int n = state.number_of_qubits();
  QUANTUM_CHECK(qubit >= 0 && qubit < n,
                "Qubit " + std::to_string(qubit) + " is out of range");
  // rho = [[p0, c], [c*, p1]] with c = Σ a(z, bit 0) conj(a(z, bit 1)).
  const std::size_t bit = BitOfQubit(qubit, n);
  const quantum::StateVector& amplitudes = state.amplitudes();
  double zero = 0.0;
  double one = 0.0;
  double coherence_real = 0.0;
  double coherence_imaginary = 0.0;
  const std::size_t dimension = amplitudes.size();
#pragma omp parallel for schedule(static) if (dimension >= (std::size_t{1} << 16)) \
    reduction(+ : zero, one, coherence_real, coherence_imaginary)
  for (std::size_t index = 0; index < dimension; ++index) {
    if (index & bit) {
      one += std::norm(amplitudes[index]);
    } else {
      zero += std::norm(amplitudes[index]);
      const Complex coherence =
          amplitudes[index] * std::conj(amplitudes[index | bit]);
      coherence_real += coherence.real();
      coherence_imaginary += coherence.imag();
    }
  }
  BlochVector vector;
  vector.x = 2.0 * coherence_real;
  vector.y = -2.0 * coherence_imaginary;
  vector.z = zero - one;
  return vector;
}

Matrix ReducedDensityMatrix(const QuantumState& state,
                            const std::vector<int>& qubits) {
  const int n = state.number_of_qubits();
  QUANTUM_CHECK(!qubits.empty() &&
                    static_cast<int>(qubits.size()) <= kMaximumReducedQubits,
                "A reduced density matrix covers 1 to " +
                    std::to_string(kMaximumReducedQubits) + " qubits");
  QUANTUM_CHECK(std::set<int>(qubits.begin(), qubits.end()).size() ==
                    qubits.size(),
                "A subsystem cannot list a qubit twice");
  std::size_t kept_mask = 0;
  for (int qubit : qubits) {
    QUANTUM_CHECK(qubit >= 0 && qubit < n,
                  "Qubit " + std::to_string(qubit) + " is out of range");
    kept_mask |= BitOfQubit(qubit, n);
  }
  const std::size_t k = qubits.size();
  const std::size_t size = std::size_t{1} << k;
  // offsets[m]: the bits of local index m placed at the kept qubits.
  std::vector<std::size_t> offsets(size, 0);
  for (std::size_t m = 0; m < size; ++m) {
    for (std::size_t j = 0; j < k; ++j) {
      if ((m >> (k - 1 - j)) & 1U) offsets[m] |= BitOfQubit(qubits[j], n);
    }
  }
  // Sum over every configuration of the traced-out qubits: walk all basis
  // indices with the kept bits clear.
  const quantum::StateVector& amplitudes = state.amplitudes();
  Matrix rho(size, size);
  std::vector<Complex> group(size);
  for (std::size_t base = 0; base < amplitudes.size(); ++base) {
    if (base & kept_mask) continue;
    for (std::size_t m = 0; m < size; ++m) group[m] = amplitudes[base + offsets[m]];
    for (std::size_t row = 0; row < size; ++row) {
      if (group[row] == Complex(0.0, 0.0)) continue;
      for (std::size_t column = 0; column < size; ++column) {
        rho(row, column) += group[row] * std::conj(group[column]);
      }
    }
  }
  return rho;
}

double EntanglementEntropy(const QuantumState& state,
                           const std::vector<int>& subsystem) {
  const int n = state.number_of_qubits();
  std::vector<int> side = subsystem;
  if (static_cast<int>(subsystem.size()) * 2 > n) {
    side.clear();
    const std::set<int> chosen(subsystem.begin(), subsystem.end());
    for (int qubit = 0; qubit < n; ++qubit) {
      if (!chosen.count(qubit)) side.push_back(qubit);
    }
  }
  if (side.empty()) return 0.0;
  QUANTUM_CHECK(static_cast<int>(side.size()) <= kMaximumEntropyQubits,
                "Entanglement entropy needs one side of the cut to have at "
                "most " +
                    std::to_string(kMaximumEntropyQubits) + " qubits");
  const quantum::EigenDecomposition spectrum =
      quantum::DiagonalizeHermitian(ReducedDensityMatrix(state, side));
  double entropy = 0.0;
  for (double eigenvalue : spectrum.eigenvalues) {
    if (eigenvalue > 1e-14) entropy -= eigenvalue * std::log2(eigenvalue);
  }
  return std::max(0.0, entropy);
}

double StateFidelity(const QuantumState& left, const QuantumState& right) {
  return std::norm(quantum::InnerProduct(left.amplitudes(), right.amplitudes()));
}

double PhaseInsensitiveDistance(const QuantumState& left,
                                const QuantumState& right) {
  const quantum::StateVector& a = left.amplitudes();
  const quantum::StateVector& b = right.amplitudes();
  QUANTUM_CHECK(a.size() == b.size(), "States of different sizes");
  const Complex overlap = quantum::InnerProduct(b, a);  // <b|a>
  const Complex phase =
      std::abs(overlap) > 0 ? overlap / std::abs(overlap) : Complex(1.0, 0.0);
  double sum = 0.0;
  for (std::size_t i = 0; i < a.size(); ++i) sum += std::norm(a[i] - phase * b[i]);
  return std::sqrt(sum);
}

std::vector<AmplitudeEntry> LargestAmplitudes(const QuantumState& state,
                                              std::size_t count) {
  const std::vector<double> probabilities = state.Probabilities();
  std::vector<std::size_t> order(probabilities.size());
  for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
  count = std::min(count, order.size());
  std::partial_sort(order.begin(),
                    order.begin() + static_cast<std::ptrdiff_t>(count),
                    order.end(), [&](std::size_t a, std::size_t b) {
                      return probabilities[a] > probabilities[b] ||
                             (probabilities[a] == probabilities[b] && a < b);
                    });
  std::vector<AmplitudeEntry> entries;
  for (std::size_t i = 0; i < count; ++i) {
    entries.push_back({order[i], state.amplitudes()[order[i]],
                       probabilities[order[i]]});
  }
  return entries;
}

std::vector<std::pair<std::size_t, int>> SampleCounts(
    const QuantumState& state, const std::vector<int>& qubits, int shots,
    std::uint64_t seed) {
  std::mt19937_64 generator(seed);
  const int n = state.number_of_qubits();
  std::map<std::size_t, int> counts;
  for (std::size_t index : state.Sample(shots, generator)) {
    std::size_t outcome = 0;
    for (int qubit : qubits) {
      outcome = (outcome << 1) | ((index & BitOfQubit(qubit, n)) ? 1U : 0U);
    }
    ++counts[outcome];
  }
  std::vector<std::pair<std::size_t, int>> sorted(counts.begin(),
                                                  counts.end());
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const auto& a, const auto& b) {
                     return a.second > b.second;
                   });
  return sorted;
}

Interval WilsonInterval(long long successes, long long trials) {
  Interval interval;
  if (trials <= 0) return interval;
  const double z = 1.959963984540054;
  const double n = static_cast<double>(trials);
  const double p = static_cast<double>(successes) / n;
  const double denominator = 1.0 + z * z / n;
  const double centre = (p + z * z / (2.0 * n)) / denominator;
  const double half =
      z * std::sqrt(p * (1.0 - p) / n + z * z / (4.0 * n * n)) / denominator;
  interval.estimate = p;
  interval.low = std::max(0.0, centre - half);
  interval.high = std::min(1.0, centre + half);
  return interval;
}

Interval BootstrapMedian(const std::vector<double>& values, int resamples,
                         std::uint64_t seed) {
  Interval interval;
  if (values.empty()) return interval;
  auto median = [](std::vector<double> sample) {
    const std::size_t middle = sample.size() / 2;
    std::nth_element(sample.begin(),
                     sample.begin() + static_cast<std::ptrdiff_t>(middle),
                     sample.end());
    double value = sample[middle];
    if (sample.size() % 2 == 0) {
      value = (value + *std::max_element(
                           sample.begin(),
                           sample.begin() + static_cast<std::ptrdiff_t>(middle))) /
              2.0;
    }
    return value;
  };
  interval.estimate = median(values);
  if (values.size() == 1) {
    interval.low = interval.high = interval.estimate;
    return interval;
  }
  std::mt19937_64 generator(seed);
  std::uniform_int_distribution<std::size_t> pick(0, values.size() - 1);
  std::vector<double> medians;
  std::vector<double> sample(values.size());
  for (int r = 0; r < resamples; ++r) {
    for (double& value : sample) value = values[pick(generator)];
    medians.push_back(median(sample));
  }
  std::sort(medians.begin(), medians.end());
  auto quantile = [&](double q) {
    const double position = q * static_cast<double>(medians.size() - 1);
    const std::size_t below = static_cast<std::size_t>(std::floor(position));
    const std::size_t above = std::min(below + 1, medians.size() - 1);
    const double weight = position - static_cast<double>(below);
    return medians[below] * (1.0 - weight) + medians[above] * weight;
  };
  interval.low = quantile(0.025);
  interval.high = quantile(0.975);
  return interval;
}

double TimeToSolution99(double anneal_time, double success_probability) {
  if (success_probability <= 0.0) {
    return std::numeric_limits<double>::infinity();
  }
  if (success_probability >= 0.99) return anneal_time;
  return anneal_time * std::log(0.01) / std::log(1.0 - success_probability);
}

double MaximumEnergy(const quantum::IsingProblem& problem) {
  const std::size_t dimension =
      std::size_t{1} << static_cast<std::size_t>(problem.number_of_spins());
  double maximum = -std::numeric_limits<double>::infinity();
#pragma omp parallel for schedule(static) reduction(max : maximum) \
    if (dimension >= (std::size_t{1} << 14))
  for (std::size_t i = 0; i < dimension; ++i) {
    maximum = std::max(maximum, problem.Energy(i));
  }
  return maximum;
}

double ApproximationRatio(double expected_energy, double minimum_energy,
                          double maximum_energy) {
  const double span = maximum_energy - minimum_energy;
  if (span <= 0.0) return 1.0;
  return (maximum_energy - expected_energy) / span;
}

double LowSpectrum::Gap() const {
  return energies.size() >= 2 ? energies[1] - energies[0] : 0.0;
}

LowSpectrum IsingLowSpectrum(const quantum::IsingProblem& problem,
                             double driver_strength,
                             double problem_strength) {
  const int n = problem.number_of_spins();
  QUANTUM_CHECK(n <= kMaximumSpectrumSpins,
                "The spectrum is computed for at most " +
                    std::to_string(kMaximumSpectrumSpins) + " spins");
  const std::size_t dimension = std::size_t{1} << static_cast<std::size_t>(n);
  std::vector<double> energies(dimension);
  for (std::size_t i = 0; i < dimension; ++i) energies[i] = problem.Energy(i);

  // y = H x for the real symmetric H = A(-Σ X_i) + B diag(E).
  auto apply = [&](const std::vector<double>& x, std::vector<double>* y) {
    for (std::size_t z = 0; z < dimension; ++z) {
      double value = problem_strength * energies[z] * x[z];
      for (int spin = 0; spin < n; ++spin) {
        value -= driver_strength * x[z ^ (std::size_t{1} << spin)];
      }
      (*y)[z] = value;
    }
  };

  // Without fields, H(s) commutes with flipping every spin (Π X_i). The
  // anneal starts in |+>^n, which is even under that flip, and never
  // leaves the even sector; the odd sector's levels (which become
  // degenerate with the ground state) cannot be reached, so the gap that
  // matters is the one within the even sector. Lanczos stays in it when
  // every vector is kept even.
  bool even_sector = n > 0;
  for (double field : problem.fields()) {
    if (field != 0.0) even_sector = false;
  }
  const std::size_t all_flipped = dimension - 1;
  auto symmetrize = [&](std::vector<double>* x) {
    if (!even_sector) return;
    for (std::size_t z = 0; z < dimension / 2; ++z) {
      const double average = 0.5 * ((*x)[z] + (*x)[z ^ all_flipped]);
      (*x)[z] = average;
      (*x)[z ^ all_flipped] = average;
    }
  };
  const std::size_t sector_dimension = even_sector ? dimension / 2 : dimension;
  const std::size_t iterations =
      std::min<std::size_t>(sector_dimension, kLanczosIterations);
  std::vector<std::vector<double>> basis;
  std::vector<double> alpha;
  std::vector<double> beta;
  std::vector<double> vector(dimension);
  std::mt19937_64 generator(7);
  std::normal_distribution<double> normal;
  double norm = 0.0;
  for (double& value : vector) value = normal(generator);
  symmetrize(&vector);
  for (double value : vector) norm += value * value;
  for (double& value : vector) value /= std::sqrt(norm);
  std::vector<double> next(dimension);
  for (std::size_t j = 0; j < iterations; ++j) {
    basis.push_back(vector);
    apply(vector, &next);
    double a = 0.0;
    for (std::size_t z = 0; z < dimension; ++z) a += vector[z] * next[z];
    alpha.push_back(a);
    // Full reorthogonalization (twice) against every basis vector; the
    // projection keeps rounding from leaking into the odd sector.
    symmetrize(&next);
    for (int pass = 0; pass < 2; ++pass) {
      for (const std::vector<double>& previous : basis) {
        double overlap = 0.0;
        for (std::size_t z = 0; z < dimension; ++z) {
          overlap += previous[z] * next[z];
        }
        for (std::size_t z = 0; z < dimension; ++z) {
          next[z] -= overlap * previous[z];
        }
      }
    }
    double b = 0.0;
    for (double value : next) b += value * value;
    b = std::sqrt(b);
    if (j + 1 == iterations || b < 1e-10) break;
    beta.push_back(b);
    for (std::size_t z = 0; z < dimension; ++z) vector[z] = next[z] / b;
  }

  const std::size_t m = alpha.size();
  Matrix tridiagonal(m, m);
  for (std::size_t i = 0; i < m; ++i) {
    tridiagonal(i, i) = alpha[i];
    if (i + 1 < m) {
      tridiagonal(i, i + 1) = beta[i];
      tridiagonal(i + 1, i) = beta[i];
    }
  }
  const quantum::EigenDecomposition small =
      quantum::DiagonalizeHermitian(tridiagonal);
  LowSpectrum spectrum;
  spectrum.even_sector = even_sector;
  for (std::size_t i = 0; i < std::min<std::size_t>(m, 4); ++i) {
    spectrum.energies.push_back(small.eigenvalues[i]);
  }
  spectrum.ground_state.assign(dimension, Complex(0.0, 0.0));
  for (std::size_t j = 0; j < m; ++j) {
    const double weight = small.eigenvectors(j, 0).real();
    for (std::size_t z = 0; z < dimension; ++z) {
      spectrum.ground_state[z] += weight * basis[j][z];
    }
  }
  double length = 0.0;
  for (const Complex& value : spectrum.ground_state) length += std::norm(value);
  for (Complex& value : spectrum.ground_state) value /= std::sqrt(length);
  return spectrum;
}

}  // namespace neqsim
