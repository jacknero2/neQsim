#include "simulator_backend/kernels.h"

#include <algorithm>
#include <cstddef>
#include <set>

#if defined(_MSC_VER)
#include <immintrin.h>
#include <intrin.h>
#endif

#include "simulator_backend/kernels_internal.h"

namespace quantum {

namespace {

using internal::InsertZeroBit;
using internal::InsertZeroBits;
using internal::kParallelThreshold;
using internal::QubitLayout;

// Backend chosen by SetKernelBackend(); SIMD by default when available.
KernelBackend active_backend =
    SimdKernelsAvailable() ? KernelBackend::kSimd : KernelBackend::kScalar;

#if QUANTUM_SIMD_KERNELS
bool UseSimd() { return active_backend == KernelBackend::kSimd; }
#endif

// Complex product without the NaN/infinity recovery std::complex performs
// (a libgcc call per multiply). Amplitudes are always finite.
inline Complex Multiply(Complex left, Complex right) {
  return {left.real() * right.real() - left.imag() * right.imag(),
          left.real() * right.imag() + left.imag() * right.real()};
}

// Converts qubit indices to bit positions, throwing Error on bad indices.
QubitLayout MakeLayout(const std::vector<int>& qubits, std::size_t dimension,
                       int number_of_qubits) {
  QUANTUM_CHECK(dimension == (std::size_t{1} << qubits.size()),
                "Operator dimension " + std::to_string(dimension) +
                    " does not match " + std::to_string(qubits.size()) +
                    " qubit(s)");
  QUANTUM_CHECK(std::set<int>(qubits.begin(), qubits.end()).size() ==
                    qubits.size(),
                "An operator cannot act on the same qubit twice");
  QubitLayout layout;
  for (int qubit : qubits) {
    QUANTUM_CHECK(qubit >= 0 && qubit < number_of_qubits,
                  "Qubit index " + std::to_string(qubit) + " out of range");
    const int position = number_of_qubits - 1 - qubit;
    layout.bit_values.push_back(std::size_t{1}
                                << static_cast<std::size_t>(position));
    layout.sorted_positions.push_back(position);
  }
  std::sort(layout.sorted_positions.begin(), layout.sorted_positions.end());
  return layout;
}

// 1-qubit gate: each amplitude pair (i, i | bit) is mixed by the 2x2
// matrix. One flat loop over pairs, so it parallelizes evenly.
void ApplyOneQubit(const Matrix& matrix, const QubitLayout& layout,
                   StateVector* amplitudes) {
  const std::size_t bit = layout.bit_values[0];
  const std::size_t position =
      static_cast<std::size_t>(layout.sorted_positions[0]);
  const Complex m00 = matrix(0, 0);
  const Complex m01 = matrix(0, 1);
  const Complex m10 = matrix(1, 0);
  const Complex m11 = matrix(1, 1);
  Complex* data = amplitudes->data();
  const std::size_t pairs = amplitudes->size() / 2;

#pragma omp parallel for schedule(static) if (pairs >= kParallelThreshold)
  for (std::size_t pair = 0; pair < pairs; ++pair) {
    const std::size_t zero_index = InsertZeroBit(pair, position);
    const std::size_t one_index = zero_index | bit;
    const Complex zero = data[zero_index];
    const Complex one = data[one_index];
    data[zero_index] = Multiply(m00, zero) + Multiply(m01, one);
    data[one_index] = Multiply(m10, zero) + Multiply(m11, one);
  }
}

// 2-qubit gate: each group of four amplitudes is mixed by the 4x4 matrix,
// fully unrolled.
void ApplyTwoQubit(const Matrix& matrix, const QubitLayout& layout,
                   StateVector* amplitudes) {
  // Matrix index bit 1 is qubits[0], bit 0 is qubits[1].
  const std::size_t offset[4] = {
      0, layout.bit_values[1], layout.bit_values[0],
      layout.bit_values[0] | layout.bit_values[1]};
  const std::size_t low_position =
      static_cast<std::size_t>(layout.sorted_positions[0]);
  const std::size_t high_position =
      static_cast<std::size_t>(layout.sorted_positions[1]);
  Complex m[16];
  std::copy(matrix.entries().begin(), matrix.entries().end(), m);
  Complex* data = amplitudes->data();
  const std::size_t groups = amplitudes->size() / 4;

#pragma omp parallel for schedule(static) if (groups >= kParallelThreshold)
  for (std::size_t group = 0; group < groups; ++group) {
    const std::size_t base =
        InsertZeroBit(InsertZeroBit(group, low_position), high_position);
    const Complex a0 = data[base + offset[0]];
    const Complex a1 = data[base + offset[1]];
    const Complex a2 = data[base + offset[2]];
    const Complex a3 = data[base + offset[3]];
    for (std::size_t row = 0; row < 4; ++row) {
      const Complex* r = &m[row * 4];
      data[base + offset[row]] = Multiply(r[0], a0) + Multiply(r[1], a1) +
                                 Multiply(r[2], a2) + Multiply(r[3], a3);
    }
  }
}

// k-qubit gate for k >= 3: gather each group of 2^k amplitudes into a
// per-thread buffer, multiply, and scatter back.
void ApplyGeneral(const Matrix& matrix, const QubitLayout& layout,
                  StateVector* amplitudes) {
  const std::size_t qubit_count = layout.bit_values.size();
  const std::size_t group_size = matrix.rows();
  const std::size_t groups = amplitudes->size() / group_size;

  // offsets[m]: displacement from a group's base index to the amplitude
  // whose operator-local index is m.
  std::vector<std::size_t> offsets(group_size, 0);
  for (std::size_t m = 0; m < group_size; ++m) {
    for (std::size_t j = 0; j < qubit_count; ++j) {
      const std::size_t local_bit = qubit_count - 1 - j;
      if ((m >> local_bit) & 1U) offsets[m] |= layout.bit_values[j];
    }
  }
  const Complex* entries = matrix.entries().data();
  Complex* data = amplitudes->data();

#pragma omp parallel if (groups >= kParallelThreshold)
  {
    std::vector<Complex> gathered(group_size);  // One buffer per thread.
#pragma omp for schedule(static)
    for (std::size_t group = 0; group < groups; ++group) {
      const std::size_t base = InsertZeroBits(group, layout.sorted_positions);
      for (std::size_t m = 0; m < group_size; ++m) {
        gathered[m] = data[base + offsets[m]];
      }
      for (std::size_t row = 0; row < group_size; ++row) {
        Complex sum = 0.0;
        const Complex* matrix_row = &entries[row * group_size];
        for (std::size_t column = 0; column < group_size; ++column) {
          sum += Multiply(matrix_row[column], gathered[column]);
        }
        data[base + offsets[row]] = sum;
      }
    }
  }
}

// Multiplies each amplitude by the phase its operator-local index selects.
void ScalarApplyDiagonal(const std::vector<Complex>& diagonal,
                         const QubitLayout& layout, StateVector* amplitudes) {
  Complex* data = amplitudes->data();
  const std::size_t size = amplitudes->size();
  const std::size_t* bit_values = layout.bit_values.data();
  const std::size_t qubit_count = layout.bit_values.size();
  const Complex* phases = diagonal.data();

#pragma omp parallel for schedule(static) if (size >= kParallelThreshold)
  for (std::size_t i = 0; i < size; ++i) {
    // Read this amplitude's operator-local index from the listed bits.
    std::size_t local_index = 0;
    for (std::size_t j = 0; j < qubit_count; ++j) {
      local_index = (local_index << 1) | ((i & bit_values[j]) ? 1U : 0U);
    }
    data[i] = Multiply(data[i], phases[local_index]);
  }
}

Complex ScalarInnerProduct(const StateVector& left, const StateVector& right) {
  const std::size_t size = left.size();
  double real_sum = 0.0;
  double imaginary_sum = 0.0;
#pragma omp parallel for schedule(static) if (size >= kParallelThreshold) \
    reduction(+ : real_sum, imaginary_sum)
  for (std::size_t i = 0; i < size; ++i) {
    const Complex term = Multiply(std::conj(left[i]), right[i]);
    real_sum += term.real();
    imaginary_sum += term.imag();
  }
  return {real_sum, imaginary_sum};
}

double ScalarSquaredNorm(const StateVector& amplitudes) {
  const std::size_t size = amplitudes.size();
  double sum = 0.0;
#pragma omp parallel for schedule(static) if (size >= kParallelThreshold) \
    reduction(+ : sum)
  for (std::size_t i = 0; i < size; ++i) sum += std::norm(amplitudes[i]);
  return sum;
}

std::vector<double> ScalarSquaredMagnitudes(const StateVector& amplitudes) {
  const std::size_t size = amplitudes.size();
  std::vector<double> magnitudes(size);
#pragma omp parallel for schedule(static) if (size >= kParallelThreshold)
  for (std::size_t i = 0; i < size; ++i) {
    magnitudes[i] = std::norm(amplitudes[i]);
  }
  return magnitudes;
}

}  // namespace

bool SimdKernelsAvailable() {
#if !QUANTUM_SIMD_KERNELS
  return false;
#elif !defined(NEQSIM_SIMD_DISPATCH)
  return true;  // Built for AVX2 + FMA throughout: it cannot run without them.
#else
  // Dispatching build: ask the CPU (and the operating system, which must
  // save the 256-bit registers) once.
  static const bool available = [] {
#if defined(_MSC_VER)
    int registers[4];
    __cpuid(registers, 1);
    const bool fma = (registers[2] & (1 << 12)) != 0;
    const bool os_saves_registers = (registers[2] & (1 << 27)) != 0;
    const bool avx = (registers[2] & (1 << 28)) != 0;
    if (!fma || !os_saves_registers || !avx) return false;
    if ((_xgetbv(0) & 6) != 6) return false;
    __cpuidex(registers, 7, 0);
    return (registers[1] & (1 << 5)) != 0;  // AVX2.
#else
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#endif
  }();
  return available;
#endif
}

void SetKernelBackend(KernelBackend backend) {
  QUANTUM_CHECK(backend != KernelBackend::kSimd || SimdKernelsAvailable(),
                "SIMD kernels are not available: they need a CPU with AVX2 "
                "and FMA, and a build that includes them (MODE=release)");
  active_backend = backend;
}

KernelBackend ActiveKernelBackend() { return active_backend; }

const char* KernelBackendName(KernelBackend backend) {
  return backend == KernelBackend::kSimd ? "simd" : "scalar";
}

void ApplyMatrix(const Matrix& matrix, const std::vector<int>& qubits,
                 QuantumState* state) {
  QUANTUM_CHECK(matrix.IsSquare(), "ApplyMatrix needs a square matrix");
  const QubitLayout layout =
      MakeLayout(qubits, matrix.rows(), state->number_of_qubits());
  StateVector* amplitudes = &state->mutable_amplitudes();
#if QUANTUM_SIMD_KERNELS
  if (UseSimd()) {
    internal::SimdApplyMatrix(matrix, layout, amplitudes);
    return;
  }
#endif
  switch (qubits.size()) {
    case 1:
      ApplyOneQubit(matrix, layout, amplitudes);
      break;
    case 2:
      ApplyTwoQubit(matrix, layout, amplitudes);
      break;
    default:
      ApplyGeneral(matrix, layout, amplitudes);
  }
}

void ApplyDiagonal(const std::vector<Complex>& diagonal,
                   const std::vector<int>& qubits, QuantumState* state) {
  const QubitLayout layout =
      MakeLayout(qubits, diagonal.size(), state->number_of_qubits());
  StateVector* amplitudes = &state->mutable_amplitudes();
#if QUANTUM_SIMD_KERNELS
  if (UseSimd()) {
    internal::SimdApplyDiagonal(diagonal, layout, amplitudes);
    return;
  }
#endif
  ScalarApplyDiagonal(diagonal, layout, amplitudes);
}

Complex InnerProduct(const StateVector& left, const StateVector& right) {
  QUANTUM_CHECK(left.size() == right.size(),
                "InnerProduct needs vectors of equal length");
#if QUANTUM_SIMD_KERNELS
  if (UseSimd()) return internal::SimdInnerProduct(left, right);
#endif
  return ScalarInnerProduct(left, right);
}

double SquaredNorm(const StateVector& amplitudes) {
#if QUANTUM_SIMD_KERNELS
  if (UseSimd()) return internal::SimdSquaredNorm(amplitudes);
#endif
  return ScalarSquaredNorm(amplitudes);
}

std::vector<double> SquaredMagnitudes(const StateVector& amplitudes) {
#if QUANTUM_SIMD_KERNELS
  if (UseSimd()) return internal::SimdSquaredMagnitudes(amplitudes);
#endif
  return ScalarSquaredMagnitudes(amplitudes);
}

}  // namespace quantum
