// Low-level state-vector kernels: the only place where operators touch the
// full 2^n amplitude vector. A k-qubit operator is applied by walking the
// 2^(n-k) groups of amplitudes it mixes, so the cost is O(2^n * 2^k) time
// and O(2^k) extra memory; the 2^n x 2^n matrix is never formed.
//
// Each kernel has two implementations: portable scalar C++, and AVX2 + FMA
// intrinsics that process two complex amplitudes per instruction. The SIMD
// backend is compiled in when the compiler targets a CPU with AVX2 and FMA
// (release builds use -march=native) and is then the default.

#ifndef NEQSIM_SIMULATOR_BACKEND_KERNELS_H_
#define NEQSIM_SIMULATOR_BACKEND_KERNELS_H_

#include <vector>

#include "simulator_backend/common.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/qubit.h"

namespace quantum {

// Implementation used by the kernels below.
enum class KernelBackend {
  kScalar,  // Portable C++; always available.
  kSimd,    // AVX2 + FMA intrinsics; see SimdKernelsAvailable().
};

// True if this build includes the SIMD kernels.
bool SimdKernelsAvailable();

// Selects the implementation for later kernel calls. The default is kSimd
// when available, else kScalar. Throws Error if kSimd is requested but not
// available. Not thread-safe: switch between runs, not during one.
void SetKernelBackend(KernelBackend backend);

// The implementation currently in use.
KernelBackend ActiveKernelBackend();

// Display name of `backend`: "scalar" or "simd".
const char* KernelBackendName(KernelBackend backend);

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

// Sum of |amplitude|^2 over the vector (the squared 2-norm).
double SquaredNorm(const StateVector& amplitudes);

// |amplitude|^2 for every entry, i.e. the Born probabilities of a
// normalized state.
std::vector<double> SquaredMagnitudes(const StateVector& amplitudes);

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_KERNELS_H_
