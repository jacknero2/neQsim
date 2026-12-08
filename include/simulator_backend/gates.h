// Circuit operations and the gate library.
//
// Operation is the common base of everything that can be placed in a
// circuit: unitary gates (this file) and measurements / expectation values
// (observable.h). It stores the qubits the step acts on and whether the
// simulator should pause after running it.
//
// Gate is a named unitary matrix. Gates are built from the library
// (Gate::Hadamard(), Gate::RotationX(angle), ...), by name
// (Gate::FromName("CNOT")), by adding controls (Gate::Controlled(...)), or
// from any unitary matrix (Gate::Custom(...)). A gate is a reusable
// description; the simulator assigns its qubits when it is added.
//
// Qubit order within a gate: controls first, then targets. The matrix acts
// on those qubits with the first listed qubit as the most significant bit.

#ifndef NEQSIM_SIMULATOR_BACKEND_GATES_H_
#define NEQSIM_SIMULATOR_BACKEND_GATES_H_

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "simulator_backend/matrix.h"

namespace quantum {

class Observable;  // observable.h includes this header.

// Concrete type of an Operation, used to dispatch without dynamic_cast.
enum class OperationKind {
  kGate,              // Unitary gate: Gate.
  kMeasurement,       // Projective measurement: Measurement.
  kExpectationValue,  // Non-collapsing <O>: ExpectationValue.
};

class Operation {
 public:
  virtual ~Operation() = default;

  // Concrete type of this operation.
  virtual OperationKind kind() const = 0;

  // Short display text for diagrams and logs, e.g. "H", "RX(π/2)", "M".
  virtual std::string Label() const = 0;

  // Number of qubits this operation must be placed on, or 0 if any
  // positive number is allowed (e.g. a computational-basis measurement).
  virtual int RequiredNumberOfQubits() const = 0;

  // Deep copy that preserves the concrete type.
  virtual std::unique_ptr<Operation> Clone() const = 0;

  // Qubits this operation acts on, in the order given by the user.
  const std::vector<int>& qubits() const { return qubits_; }
  void set_qubits(std::vector<int> qubits) { qubits_ = std::move(qubits); }

  // Whether RunCircuit() stops right after this operation executes.
  bool pause_after() const { return pause_after_; }
  void set_pause_after(bool pause_after) { pause_after_ = pause_after; }

 protected:
  // Copying is protected so it only happens through Clone(), which
  // prevents slicing a subclass down to a bare Operation.
  Operation() = default;
  Operation(const Operation&) = default;
  Operation& operator=(const Operation&) = default;

 private:
  std::vector<int> qubits_;
  bool pause_after_ = false;
};

class Gate : public Operation {
 public:
  // A gate named `name` with the given unitary matrix (throws Error if the matrix
  // is not a 2^k x 2^k unitary). `parameters` are kept for display.
  // `number_of_controls` leading qubits are drawn as control dots, with
  // `target_name` drawn on the remaining qubits (defaults to `name`).
  Gate(std::string name, Matrix matrix, std::vector<double> parameters = {},
       int number_of_controls = 0, std::string target_name = "");

  // ----- Single-qubit library gates.
  static Gate Identity();
  static Gate Hadamard();
  static Gate PauliX();
  static Gate PauliY();
  static Gate PauliZ();
  static Gate S();         // sqrt(Z): diag(1, i)
  static Gate SDagger();   // diag(1, -i)
  static Gate T();         // fourth root of Z: diag(1, e^{iπ/4})
  static Gate TDagger();   // diag(1, e^{-iπ/4})
  static Gate SqrtX();     // sqrt(X)
  static Gate RotationX(double angle);  // e^{-i angle X / 2}
  static Gate RotationY(double angle);  // e^{-i angle Y / 2}
  static Gate RotationZ(double angle);  // e^{-i angle Z / 2}
  static Gate Phase(double angle);      // diag(1, e^{i angle})
  // General single-qubit unitary U(theta, phi, lambda), OpenQASM convention.
  static Gate U(double theta, double phi, double lambda);

  // ----- Multi-qubit library gates. Controls come first.
  static Gate CNOT();                         // Controlled-X.
  static Gate CY();                           // Controlled-Y.
  static Gate CZ();                           // Controlled-Z.
  static Gate ControlledPhase(double angle);  // Controlled-Phase(angle).
  static Gate Swap();
  static Gate ISwap();    // Swap with an i phase on |01> and |10>.
  // e^{-i angle Z⊗Z / 2} = diag(e^{-iθ/2}, e^{iθ/2}, e^{iθ/2}, e^{-iθ/2}):
  // the Ising coupling, equal to CNOT · (I ⊗ RZ(angle)) · CNOT.
  static Gate RotationZZ(double angle);
  static Gate Toffoli();  // Doubly controlled X (CCX).
  static Gate Fredkin();  // Controlled swap (CSWAP).

  // Adds `number_of_controls` control qubits in front of `target`: the
  // result applies `target` only when every control is |1>.
  static Gate Controlled(const Gate& target, int number_of_controls = 1);

  // A user-defined gate from any unitary matrix.
  static Gate Custom(const std::string& name, const Matrix& unitary);

  // Time evolution under a Hamiltonian: e^{-i time observable}, computed
  // exactly from the observable's eigenspaces. E.g. RX(θ) equals
  // Evolution(Observable::PauliString("X"), θ / 2).
  static Gate Evolution(const Observable& hamiltonian, double time);

  // Looks up a library gate by name (case-insensitive), consuming
  // `parameters` for rotation gates, e.g. FromName("RX", {kPi / 2}). Throws
  // with the list of known names if `name` is unknown.
  static Gate FromName(const std::string& name,
                       const std::vector<double>& parameters = {});

  // Every name accepted by FromName(), with its parameter count.
  static std::string AvailableGateNames();

  // The inverse gate (conjugate transpose), named e.g. "S†".
  Gate Adjoint() const;

  const std::string& name() const { return name_; }
  const std::string& target_name() const { return target_name_; }
  const Matrix& matrix() const { return matrix_; }
  const std::vector<double>& parameters() const { return parameters_; }
  int number_of_controls() const { return number_of_controls_; }

  // Number of qubits the matrix acts on (log2 of its dimension).
  int number_of_qubits() const { return number_of_qubits_; }

  // Operation interface.
  OperationKind kind() const override { return OperationKind::kGate; }
  std::string Label() const override;
  int RequiredNumberOfQubits() const override { return number_of_qubits_; }
  std::unique_ptr<Operation> Clone() const override;

  // Label of only the target part, e.g. "RX(π/2)" for a controlled RX.
  std::string TargetLabel() const;

 private:
  std::string name_;
  std::string target_name_;
  Matrix matrix_;
  std::vector<double> parameters_;
  int number_of_controls_ = 0;
  int number_of_qubits_ = 0;
};

// Formats an angle, using π fractions when exact: "π/2", "-3π/4", "0.3".
std::string FormatAngle(double angle);

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_GATES_H_
