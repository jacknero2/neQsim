// Internal definitions shared by the scalar kernels (kernels.cc) and the
// SIMD kernels (kernels_simd.cc). Not part of the public API: include
// kernels.h instead.

#ifndef NEQSIM_SIMULATOR_BACKEND_KERNELS_INTERNAL_H_
#define NEQSIM_SIMULATOR_BACKEND_KERNELS_INTERNAL_H_

#include <cstddef>
#include <vector>

#include "simulator_backend/common.h"
#include "simulator_backend/matrix.h"

// The SIMD kernels need AVX2 and FMA. Release builds use -march=native (or
// the CMake option NEQSIM_CPU_TARGET), so they get them on any CPU that has
// them; debug builds do not, and use the scalar kernels only. MSVC defines
// __AVX2__ for /arch:AVX2 but never __FMA__, although every AVX2 CPU has FMA.
//
// With NEQSIM_SIMD_DISPATCH (CMake: NEQSIM_CPU_TARGET=dispatch, used for
// installers), everything is built for any x86-64 CPU except the SIMD
// kernels, which are compiled for AVX2 + FMA on their own and used only if
// the CPU running the program has them (see SimdKernelsAvailable()).
#if defined(NEQSIM_SIMD_DISPATCH)
#define QUANTUM_SIMD_KERNELS 1
#elif defined(__AVX2__) && (defined(__FMA__) || defined(_MSC_VER))
#define QUANTUM_SIMD_KERNELS 1
#else
#define QUANTUM_SIMD_KERNELS 0
#endif

namespace quantum::internal {

// States at least this large are processed by all cores (OpenMP). Smaller
// ones run serially, since thread startup would cost more than it saves.
inline constexpr std::size_t kParallelThreshold = std::size_t{1} << 14;

// Validated layout of the qubits an operator acts on.
struct QubitLayout {
  std::vector<std::size_t> bit_values;  // 1 << position, per listed qubit.
  std::vector<int> sorted_positions;    // Bit positions, ascending.
};

// Inserts a zero bit at `position` into `value`, shifting higher bits up.
inline std::size_t InsertZeroBit(std::size_t value, std::size_t position) {
  const std::size_t low_mask = (std::size_t{1} << position) - 1;
  return ((value & ~low_mask) << 1) | (value & low_mask);
}

// Spreads `counter` over the bit positions NOT in `sorted_positions`,
// leaving zeros at the operator's positions. Enumerating counter from 0 to
// 2^(n-k) - 1 visits the base index of every amplitude group exactly once.
inline std::size_t InsertZeroBits(std::size_t counter,
                                  const std::vector<int>& sorted_positions) {
  for (int position : sorted_positions) {
    counter = InsertZeroBit(counter, static_cast<std::size_t>(position));
  }
  return counter;
}

#if QUANTUM_SIMD_KERNELS

// AVX2 + FMA versions of the kernels in kernels.h, with the same contracts.
// `layout` has already been validated against the state.
void SimdApplyMatrix(const Matrix& matrix, const QubitLayout& layout,
                     StateVector* amplitudes);
void SimdApplyDiagonal(const std::vector<Complex>& diagonal,
                       const QubitLayout& layout, StateVector* amplitudes);
Complex SimdInnerProduct(const StateVector& left, const StateVector& right);
double SimdSquaredNorm(const StateVector& amplitudes);
std::vector<double> SimdSquaredMagnitudes(const StateVector& amplitudes);

#endif  // QUANTUM_SIMD_KERNELS

}  // namespace quantum::internal

#endif  // NEQSIM_SIMULATOR_BACKEND_KERNELS_INTERNAL_H_
