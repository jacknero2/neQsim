// Sparse observables: real linear combinations of Pauli strings.
//
// An Observable (observable.h) stores a dense 2^k x 2^k matrix with its
// spectral decomposition, which grows as 4^k and is impractical beyond
// about 8 qubits. A PauliSum stores only its terms, such as
// 0.5 Z0 Z1 - 1.2 X2, and computes <psi|H|psi> directly from the state in
// O(2^n) per term: a Pauli string maps each basis state to one other basis
// state times a phase, so no matrix is ever formed.

#ifndef NEQSIM_SIMULATOR_BACKEND_PAULI_SUM_H_
#define NEQSIM_SIMULATOR_BACKEND_PAULI_SUM_H_

#include <string>
#include <vector>

#include "simulator_backend/qubit.h"

namespace quantum {

// One term: coefficient * P_0 ⊗ P_1 ⊗ ... on the listed qubits.
struct PauliTerm {
  double coefficient = 1.0;
  std::string paulis;       // One letter per qubit from {I, X, Y, Z}.
  std::vector<int> qubits;  // Register qubit for each letter.
};

class PauliSum {
 public:
  PauliSum() = default;

  // Adds coefficient * (paulis on qubits), e.g. AddTerm(0.5, "ZZ", {0, 3}).
  // Letters are case-insensitive. Throws Error if the lengths differ, a
  // qubit repeats, or a letter is not I, X, Y or Z.
  void AddTerm(double coefficient, const std::string& paulis,
               const std::vector<int>& qubits);

  const std::vector<PauliTerm>& terms() const { return terms_; }

  // Highest qubit index used, plus one (0 for an empty sum).
  int MinimumNumberOfQubits() const;

  // <psi|H|psi>. Throws Error if a term uses a qubit outside `state`.
  double Expectation(const QuantumState& state) const;

  // Readable form, e.g. "0.5 Z0 Z1 - 1.2 X2".
  std::string ToString() const;

 private:
  std::vector<PauliTerm> terms_;
};

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_PAULI_SUM_H_
