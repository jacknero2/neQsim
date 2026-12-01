// Low-level state-vector kernels: the only place where operators touch the
// full 2^n amplitude vector. A k-qubit operator is applied by walking the
// 2^(n-k) groups of amplitudes it mixes, so the cost is O(2^n * 2^k) time
// and O(2^k) extra memory; the 2^n x 2^n matrix is never formed.

#ifndef FINAL_PROJECT_KERNELS_H_
#define FINAL_PROJECT_KERNELS_H_

#include <vector>

#include "common.h"
#include "matrix.h"
#include "qubit.h"

namespace quantum {

// Applies the 2^k x 2^k `matrix` to the k listed `qubits` of `state`, in
// place. qubits[0] is the most significant bit of the matrix index. Works
// for any matrix (unitaries, projectors, observables); the caller is
// responsible for renormalizing when the matrix is not unitary.
void ApplyMatrix(const Matrix& matrix, const std::vector<int>& qubits,
                 QuantumState* state);

// Multiplies each amplitude by diagonal[m], where m is the value of the
// listed qubits' bits. Equivalent to ApplyMatrix with a diagonal matrix but
// O(2^n) with no gathering.
void ApplyDiagonal(const std::vector<Complex>& diagonal,
                   const std::vector<int>& qubits, QuantumState* state);

// <left|right>, conjugating `left`. Vectors must have equal length.
Complex InnerProduct(const StateVector& left, const StateVector& right);

}  // namespace quantum

#endif  // FINAL_PROJECT_KERNELS_H_
