// Observables and the measurement operations built on them.
//
// Observable is a Hermitian operator stored with its spectral decomposition
// (distinct eigenvalues and the projectors onto their eigenspaces). It can
// be built from a Pauli string ("ZZ", "XIY"), any Hermitian matrix, or a
// real linear combination of other observables (e.g. a Hamiltonian).
//
// Two circuit operations use observables:
//   Measurement       projective measurement; collapses the state. Without
//                     an observable it measures in the computational basis
//                     and reports bits; with one it reports an eigenvalue.
//   ExpectationValue  computes <psi|O|psi> without disturbing the state.
// Both produce a MeasurementResult that the simulator records.

#ifndef NEQSIM_SIMULATOR_BACKEND_OBSERVABLE_H_
#define NEQSIM_SIMULATOR_BACKEND_OBSERVABLE_H_

#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "simulator_backend/gates.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/qubit.h"

namespace quantum {

// One eigenvalue of an observable and the projector onto its eigenspace.
struct Eigenspace {
  double eigenvalue;
  Matrix projector;  // Hermitian, idempotent; rank = degeneracy.
};

class Observable {
 public:
  // Tensor product of Pauli operators, one letter per qubit from
  // {I, X, Y, Z} (case-insensitive), e.g. PauliString("ZZ") for Z ⊗ Z.
  static Observable PauliString(const std::string& paulis);

  // Any Hermitian 2^k x 2^k matrix, displayed as `name`. Throws Error if the
  // matrix is not Hermitian.
  static Observable FromMatrix(const std::string& name,
                               const Matrix& hermitian);

  // Reuses a gate that is also Hermitian (X, Y, Z, H, SWAP, CZ, ...) as an
  // observable with the gate's name. Throws Error for non-Hermitian gates.
  static Observable FromGate(const Gate& gate);

  // Real linear combinations, e.g. 0.5 * PauliString("ZZ") +
  // 0.2 * PauliString("XI"). Both terms must act on the same qubit count.
  Observable operator+(const Observable& other) const;
  Observable operator*(double coefficient) const;

  const std::string& name() const { return name_; }
  const Matrix& matrix() const { return matrix_; }
  int number_of_qubits() const { return number_of_qubits_; }

  // Distinct eigenvalues (ascending) with their eigenspace projectors.
  const std::vector<Eigenspace>& eigenspaces() const { return eigenspaces_; }

  // <psi|O|psi> with this observable acting on `qubits` of `state`.
  double Expectation(const QuantumState& state,
                     const std::vector<int>& qubits) const;

  // Probability of each eigenspace (same order as eigenspaces()).
  std::vector<double> OutcomeProbabilities(
      const QuantumState& state, const std::vector<int>& qubits) const;

 private:
  // Builds the observable and its spectral decomposition.
  Observable(std::string name, Matrix hermitian);

  std::string name_;
  Matrix matrix_;
  int number_of_qubits_ = 0;
  std::vector<Eigenspace> eigenspaces_;
};

// Scalar on the left: coefficient * observable.
Observable operator*(double coefficient, const Observable& observable);

// What a Measurement or ExpectationValue recorded when it ran.
struct MeasurementResult {
  enum class Type {
    kComputationalBasis,  // `bits` holds the observed bits.
    kObservable,          // `value` holds the observed eigenvalue.
    kExpectationValue,    // `value` holds <O>; the state was not changed.
  };

  Type type = Type::kComputationalBasis;
  std::string label;       // Operation label, e.g. "M" or "<ZZ>".
  std::vector<int> qubits;  // Qubits the operation acted on.
  std::vector<int> bits;    // One bit per qubit (computational basis only).
  double value = 0.0;       // Bits as an integer, eigenvalue, or <O>.
  double probability = 1.0;  // Born probability of the observed outcome.

  // One-line summary, e.g. "M on q[0,1] -> |10> (p = 0.5)".
  std::string ToString() const;
};

class Measurement : public Operation {
 public:
  // Projective measurement in the computational basis on any number of
  // qubits.
  Measurement() = default;

  // Projective measurement of `observable`: the state collapses onto one
  // of its eigenspaces and the eigenvalue is recorded.
  explicit Measurement(Observable observable);

  // True when measuring in the computational basis.
  bool is_computational_basis() const { return !observable_.has_value(); }

  // The measured observable, or nullptr for the computational basis.
  const Observable* observable() const {
    return observable_ ? &*observable_ : nullptr;
  }

  // Samples an outcome on this operation's qubits, collapses `state`
  // accordingly, and returns what was observed.
  MeasurementResult Perform(QuantumState* state,
                            std::mt19937_64& generator) const;

  // Operation interface.
  OperationKind kind() const override { return OperationKind::kMeasurement; }
  std::string Label() const override;
  int RequiredNumberOfQubits() const override;
  std::unique_ptr<Operation> Clone() const override;

 private:
  std::optional<Observable> observable_;
};

class ExpectationValue : public Operation {
 public:
  explicit ExpectationValue(Observable observable);

  const Observable& observable() const { return observable_; }

  // Computes <psi|O|psi> on this operation's qubits; `state` is unchanged.
  MeasurementResult Evaluate(const QuantumState& state) const;

  // Operation interface.
  OperationKind kind() const override {
    return OperationKind::kExpectationValue;
  }
  std::string Label() const override;
  int RequiredNumberOfQubits() const override {
    return observable_.number_of_qubits();
  }
  std::unique_ptr<Operation> Clone() const override;

 private:
  Observable observable_;
};

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_OBSERVABLE_H_
