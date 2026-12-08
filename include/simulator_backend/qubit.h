// Qubits and multi-qubit states.
//
// Qubit is a single, unentangled two-level system alpha|0> + beta|1>. It can
// be measured on its own or combined with other qubits through Tensor(),
// which produces a QuantumState. QuantumState holds the 2^n amplitudes of an
// n-qubit register and is what the simulator evolves.
//
//   Qubit plus = Qubit::Plus();
//   int bit = plus.Measure();                      // 0 or 1, collapses
//   QuantumState pair = Qubit::Zero().Tensor(Qubit::One());   // |01>
//
// Qubit 0 is the leftmost tensor factor (most significant bit of the index).

#ifndef NEQSIM_SIMULATOR_BACKEND_QUBIT_H_
#define NEQSIM_SIMULATOR_BACKEND_QUBIT_H_

#include <array>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

#include "simulator_backend/common.h"

namespace quantum {

class QuantumState;

class Qubit {
 public:
  // The |0> state.
  Qubit();

  // alpha|0> + beta|1>, normalized automatically. Throws Error if both are zero.
  Qubit(Complex alpha, Complex beta);

  // Common named states.
  static Qubit Zero();   // |0>
  static Qubit One();    // |1>
  static Qubit Plus();   // (|0> + |1>) / sqrt(2)
  static Qubit Minus();  // (|0> - |1>) / sqrt(2)

  // cos(theta/2)|0> + e^{i phi} sin(theta/2)|1>: the point on the Bloch
  // sphere with polar angle `theta` and azimuth `phi`.
  static Qubit FromBlochAngles(double theta, double phi);

  // Uniformly (Haar) random pure state.
  static Qubit Random(std::mt19937_64& generator);

  Complex alpha() const { return alpha_; }
  Complex beta() const { return beta_; }

  // Born-rule probabilities of reading 0 or 1.
  double ProbabilityOfZero() const { return std::norm(alpha_); }
  double ProbabilityOfOne() const { return std::norm(beta_); }

  // Bloch vector (x, y, z) = (<X>, <Y>, <Z>).
  std::array<double, 3> BlochVector() const;

  // Projective measurement in the computational basis: returns 0 or 1 and
  // collapses this qubit to |0> or |1>. The overload without a generator
  // uses a shared, randomly seeded one.
  int Measure(std::mt19937_64& generator);
  int Measure();

  // Tensor product this ⊗ other; this qubit becomes qubit 0.
  QuantumState Tensor(const Qubit& other) const;
  QuantumState Tensor(const QuantumState& other) const;

  // Dirac notation, e.g. "0.7071|0> + 0.7071i|1>".
  std::string ToString(int precision = 4) const;

 private:
  Complex alpha_;  // Amplitude of |0>.
  Complex beta_;   // Amplitude of |1>.
};

class QuantumState {
 public:
  // Zero-qubit state (the scalar 1): the identity for Tensor(). The
  // simulator starts from this and tensors qubits onto it.
  QuantumState();

  // |00...0> on `number_of_qubits` qubits.
  explicit QuantumState(int number_of_qubits);

  // Single-qubit state equal to `qubit`.
  explicit QuantumState(const Qubit& qubit);

  // Arbitrary amplitudes; the length must be a power of two. Normalized
  // automatically. Throws Error on the zero vector.
  explicit QuantumState(StateVector amplitudes);

  // Computational basis state |basis_index> on `number_of_qubits` qubits.
  static QuantumState BasisState(int number_of_qubits,
                                 std::size_t basis_index);

  int number_of_qubits() const { return number_of_qubits_; }
  std::size_t dimension() const { return amplitudes_.size(); }

  // Read access to all 2^n amplitudes.
  const StateVector& amplitudes() const { return amplitudes_; }

  // Write access for the Converter's in-place kernels. Callers must keep
  // the vector normalized and its size unchanged.
  StateVector& mutable_amplitudes() { return amplitudes_; }

  // Amplitude and probability of one computational basis state.
  Complex Amplitude(std::size_t basis_index) const;
  double Probability(std::size_t basis_index) const;

  // Probabilities of every basis state, in index order.
  std::vector<double> Probabilities() const;

  // Marginal probability that `qubit` reads 1.
  double ProbabilityOfOne(int qubit) const;

  // Tensor product this ⊗ other; other's qubits are appended after ours.
  QuantumState Tensor(const QuantumState& other) const;
  QuantumState Tensor(const Qubit& other) const;

  // Euclidean norm of the amplitude vector (1 for a valid state).
  double Norm() const;

  // Rescales the amplitudes to unit norm. Throws Error on the zero vector.
  void Normalize();

  // Projective computational-basis measurement of the listed qubits.
  // Returns one bit per listed qubit (in the order given) and collapses
  // the state onto the observed outcome. If `outcome_probability` is not
  // null, it receives the Born probability of the observed outcome.
  std::vector<int> Measure(const std::vector<int>& qubits,
                           std::mt19937_64& generator,
                           double* outcome_probability = nullptr);

  // Measures a single qubit; same semantics as Measure().
  int MeasureQubit(int qubit, std::mt19937_64& generator);

  // Draws a basis index from the Born distribution without collapsing.
  // O(2^n) per call; use Sample() for many draws.
  std::size_t SampleBasisState(std::mt19937_64& generator) const;

  // Draws `shots` basis indices from the Born distribution without
  // collapsing, in one O(2^n + shots log shots) pass over the amplitudes.
  std::vector<std::size_t> Sample(int shots,
                                  std::mt19937_64& generator) const;

  // Dirac notation listing every amplitude above `threshold` in magnitude,
  // e.g. "0.7071|00> + 0.7071|11>".
  std::string ToString(int precision = 4, double threshold = 1e-6) const;

 private:
  // Throws Error if `qubit` is not a valid index for this state.
  void CheckQubit(int qubit) const;

  int number_of_qubits_ = 0;
  StateVector amplitudes_;
};

// Largest register the simulator will allocate (2^28 amplitudes = 4 GiB).
inline constexpr int kMaximumNumberOfQubits = 28;

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_QUBIT_H_
