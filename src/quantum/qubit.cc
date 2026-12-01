#include "qubit.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace quantum {

namespace {

// Shared generator for the convenience Measure() overload. Function-local
// so it is seeded on first use; the engine is trivially destructible.
std::mt19937_64& DefaultGenerator() {
  static std::mt19937_64 generator{std::random_device{}()};
  return generator;
}

// Uniform double in [0, 1).
double UniformRandom(std::mt19937_64& generator) {
  return std::uniform_real_distribution<double>(0.0, 1.0)(generator);
}

// Bit value of `qubit` inside `basis_index` for an n-qubit register.
int BitOf(std::size_t basis_index, int qubit, int number_of_qubits) {
  const int shift = number_of_qubits - 1 - qubit;
  return static_cast<int>((basis_index >> shift) & 1U);
}

}  // namespace

// ---------------------------------------------------------------- Qubit

Qubit::Qubit() : alpha_(1.0), beta_(0.0) {}

Qubit::Qubit(Complex alpha, Complex beta) : alpha_(alpha), beta_(beta) {
  const double norm = std::sqrt(std::norm(alpha_) + std::norm(beta_));
  QUANTUM_CHECK(norm > kTolerance, "Qubit amplitudes cannot both be zero");
  alpha_ /= norm;
  beta_ /= norm;
}

Qubit Qubit::Zero() { return Qubit(1.0, 0.0); }
Qubit Qubit::One() { return Qubit(0.0, 1.0); }
Qubit Qubit::Plus() { return Qubit(1.0, 1.0); }
Qubit Qubit::Minus() { return Qubit(1.0, -1.0); }

Qubit Qubit::FromBlochAngles(double theta, double phi) {
  return Qubit(std::cos(theta / 2.0),
               std::polar(1.0, phi) * std::sin(theta / 2.0));
}

Qubit Qubit::Random(std::mt19937_64& generator) {
  // cos(theta) uniform in [-1, 1] gives a uniform point on the sphere.
  const double theta = std::acos(1.0 - 2.0 * UniformRandom(generator));
  const double phi = 2.0 * kPi * UniformRandom(generator);
  return FromBlochAngles(theta, phi);
}

std::array<double, 3> Qubit::BlochVector() const {
  const Complex coherence = std::conj(alpha_) * beta_;
  return {2.0 * coherence.real(), 2.0 * coherence.imag(),
          std::norm(alpha_) - std::norm(beta_)};
}

int Qubit::Measure(std::mt19937_64& generator) {
  const int outcome = UniformRandom(generator) < ProbabilityOfOne() ? 1 : 0;
  alpha_ = outcome == 0 ? 1.0 : 0.0;
  beta_ = outcome == 1 ? 1.0 : 0.0;
  return outcome;
}

int Qubit::Measure() { return Measure(DefaultGenerator()); }

QuantumState Qubit::Tensor(const Qubit& other) const {
  return QuantumState(*this).Tensor(QuantumState(other));
}

QuantumState Qubit::Tensor(const QuantumState& other) const {
  return QuantumState(*this).Tensor(other);
}

std::string Qubit::ToString(int precision) const {
  return QuantumState(*this).ToString(precision);
}

// --------------------------------------------------------- QuantumState

QuantumState::QuantumState() : number_of_qubits_(0), amplitudes_{1.0} {}

QuantumState::QuantumState(int number_of_qubits)
    : number_of_qubits_(number_of_qubits) {
  QUANTUM_CHECK(number_of_qubits >= 0 &&
                    number_of_qubits <= kMaximumNumberOfQubits,
                "Qubit count must be in [0, " +
                    std::to_string(kMaximumNumberOfQubits) + "]");
  amplitudes_.assign(std::size_t{1} << number_of_qubits, 0.0);
  amplitudes_[0] = 1.0;
}

QuantumState::QuantumState(const Qubit& qubit)
    : number_of_qubits_(1), amplitudes_{qubit.alpha(), qubit.beta()} {}

QuantumState::QuantumState(StateVector amplitudes)
    : amplitudes_(std::move(amplitudes)) {
  QUANTUM_CHECK(IsPowerOfTwo(amplitudes_.size()),
                "State vector length must be a power of two, got " +
                    std::to_string(amplitudes_.size()));
  number_of_qubits_ = Log2(amplitudes_.size());
  Normalize();
}

QuantumState QuantumState::BasisState(int number_of_qubits,
                                      std::size_t basis_index) {
  QuantumState state(number_of_qubits);
  QUANTUM_CHECK(basis_index < state.dimension(),
                "Basis index out of range for the qubit count");
  state.amplitudes_[0] = 0.0;
  state.amplitudes_[basis_index] = 1.0;
  return state;
}

Complex QuantumState::Amplitude(std::size_t basis_index) const {
  QUANTUM_CHECK(basis_index < dimension(), "Basis index out of range");
  return amplitudes_[basis_index];
}

double QuantumState::Probability(std::size_t basis_index) const {
  return std::norm(Amplitude(basis_index));
}

std::vector<double> QuantumState::Probabilities() const {
  std::vector<double> probabilities(dimension());
  for (std::size_t i = 0; i < dimension(); ++i) {
    probabilities[i] = std::norm(amplitudes_[i]);
  }
  return probabilities;
}

double QuantumState::ProbabilityOfOne(int qubit) const {
  CheckQubit(qubit);
  double probability = 0.0;
  for (std::size_t i = 0; i < dimension(); ++i) {
    if (BitOf(i, qubit, number_of_qubits_) == 1) {
      probability += std::norm(amplitudes_[i]);
    }
  }
  return probability;
}

QuantumState QuantumState::Tensor(const QuantumState& other) const {
  QUANTUM_CHECK(number_of_qubits_ + other.number_of_qubits_ <=
                    kMaximumNumberOfQubits,
                "Tensor product exceeds the maximum qubit count");
  QuantumState product;
  product.number_of_qubits_ = number_of_qubits_ + other.number_of_qubits_;
  product.amplitudes_.assign(dimension() * other.dimension(), 0.0);
  for (std::size_t i = 0; i < dimension(); ++i) {
    for (std::size_t j = 0; j < other.dimension(); ++j) {
      product.amplitudes_[i * other.dimension() + j] =
          amplitudes_[i] * other.amplitudes_[j];
    }
  }
  return product;
}

QuantumState QuantumState::Tensor(const Qubit& other) const {
  return Tensor(QuantumState(other));
}

double QuantumState::Norm() const {
  double sum_of_squares = 0.0;
  for (const Complex& amplitude : amplitudes_) {
    sum_of_squares += std::norm(amplitude);
  }
  return std::sqrt(sum_of_squares);
}

void QuantumState::Normalize() {
  const double norm = Norm();
  QUANTUM_CHECK(norm > kTolerance, "Cannot normalize the zero vector");
  for (Complex& amplitude : amplitudes_) amplitude /= norm;
}

std::vector<int> QuantumState::Measure(const std::vector<int>& qubits,
                                       std::mt19937_64& generator,
                                       double* outcome_probability) {
  for (int qubit : qubits) CheckQubit(qubit);

  // Outcome key: the measured bits packed in the order `qubits` lists them.
  auto outcome_of = [&](std::size_t basis_index) {
    std::size_t key = 0;
    for (int qubit : qubits) {
      key = (key << 1) |
            static_cast<std::size_t>(BitOf(basis_index, qubit,
                                           number_of_qubits_));
    }
    return key;
  };

  // Joint distribution over the 2^k outcomes, then sample one.
  std::vector<double> outcome_probabilities(std::size_t{1} << qubits.size(),
                                            0.0);
  for (std::size_t i = 0; i < dimension(); ++i) {
    outcome_probabilities[outcome_of(i)] += std::norm(amplitudes_[i]);
  }
  double threshold = UniformRandom(generator);
  std::size_t chosen = outcome_probabilities.size() - 1;
  for (std::size_t outcome = 0; outcome < outcome_probabilities.size();
       ++outcome) {
    threshold -= outcome_probabilities[outcome];
    if (threshold < 0.0) {
      chosen = outcome;
      break;
    }
  }

  if (outcome_probability != nullptr) {
    *outcome_probability = outcome_probabilities[chosen];
  }

  // Collapse: keep only amplitudes consistent with the outcome.
  const double scale = 1.0 / std::sqrt(outcome_probabilities[chosen]);
  for (std::size_t i = 0; i < dimension(); ++i) {
    amplitudes_[i] = outcome_of(i) == chosen ? amplitudes_[i] * scale : 0.0;
  }

  std::vector<int> bits(qubits.size());
  for (std::size_t i = 0; i < qubits.size(); ++i) {
    const std::size_t shift = qubits.size() - 1 - i;
    bits[i] = static_cast<int>((chosen >> shift) & 1U);
  }
  return bits;
}

int QuantumState::MeasureQubit(int qubit, std::mt19937_64& generator) {
  return Measure({qubit}, generator)[0];
}

std::size_t QuantumState::SampleBasisState(
    std::mt19937_64& generator) const {
  double threshold = UniformRandom(generator);
  for (std::size_t i = 0; i < dimension(); ++i) {
    threshold -= std::norm(amplitudes_[i]);
    if (threshold < 0.0) return i;
  }
  return dimension() - 1;  // Guards against rounding when the sum is ~1.
}

std::vector<std::size_t> QuantumState::Sample(
    int shots, std::mt19937_64& generator) const {
  QUANTUM_CHECK(shots >= 0, "Sample needs a non-negative shot count");
  // Draw all uniform numbers up front, visit them in ascending order while
  // walking the cumulative distribution once, then return the outcomes in
  // the order the numbers were drawn.
  const std::size_t count = static_cast<std::size_t>(shots);
  std::vector<std::pair<double, std::size_t>> draws(count);
  for (std::size_t shot = 0; shot < count; ++shot) {
    draws[shot] = {UniformRandom(generator), shot};
  }
  std::sort(draws.begin(), draws.end());

  std::vector<std::size_t> outcomes(count, dimension() - 1);
  double cumulative = 0.0;
  std::size_t basis_index = 0;
  for (const auto& [threshold, shot] : draws) {
    while (basis_index + 1 < dimension() &&
           cumulative + std::norm(amplitudes_[basis_index]) <= threshold) {
      cumulative += std::norm(amplitudes_[basis_index]);
      ++basis_index;
    }
    outcomes[shot] = basis_index;
  }
  return outcomes;
}

std::string QuantumState::ToString(int precision, double threshold) const {
  std::string text;
  for (std::size_t i = 0; i < dimension(); ++i) {
    if (std::abs(amplitudes_[i]) <= threshold) continue;
    std::string coefficient = FormatComplex(amplitudes_[i], precision);
    // Parenthesize sums like "0.5+0.5i" so the ket binds clearly.
    const bool is_compound =
        coefficient.find_first_of("+-", 1) != std::string::npos;
    if (is_compound) coefficient = "(" + coefficient + ")";
    // Fold a leading minus into the separator: "a - b" rather than "a + -b".
    const bool is_negative = !is_compound && coefficient.front() == '-';
    if (is_negative) coefficient.erase(0, 1);
    if (coefficient == "1") coefficient.clear();  // "|01>" rather than "1|01>"
    if (text.empty()) {
      text = is_negative ? "-" : "";
    } else {
      text += is_negative ? " - " : " + ";
    }
    text += coefficient + FormatKet(i, number_of_qubits_);
  }
  return text.empty() ? "0" : text;
}

void QuantumState::CheckQubit(int qubit) const {
  QUANTUM_CHECK(qubit >= 0 && qubit < number_of_qubits_,
                "Qubit index " + std::to_string(qubit) +
                    " out of range for a " +
                    std::to_string(number_of_qubits_) + "-qubit state");
}

}  // namespace quantum
