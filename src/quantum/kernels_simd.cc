// AVX2 + FMA implementations of the state-vector kernels.
//
// A 256-bit register holds two complex amplitudes as [real0, imaginary0,
// real1, imaginary1]. For a matrix entry m = a + bi and amplitude
// x = c + di, m * x = (ac - bd) + (ad + bc)i. The dense kernels keep two
// accumulators per output row:
//
//   real_sum      += broadcast(a) * [c, d]
//   imaginary_sum += broadcast(b) * [d, c]   (x with its parts swapped)
//
// and finish with one subtract-add, which yields [Σ(ac - bd), Σ(ad + bc)].
// That is two fused multiply-adds per complex term, and the swapped copy
// of each input amplitude is shared by every row.
//
// Which amplitudes share a register depends on whether the operator acts
// on bit position 0. If not, groups g and g + 1 (g even) start at adjacent
// indices, and each register holds the same element of two groups
// (ApplyDenseAcrossGroups). If it does, a group's own amplitudes pair up
// in memory, and each register holds one such pair (ApplyDenseWithinGroup).

#include "simulator_backend/kernels_internal.h"

#if QUANTUM_SIMD_KERNELS

#include <immintrin.h>

#include <bit>
#include <cstddef>
#include <memory>
#include <new>
#include <vector>

// For a dispatching build, compile every function from here on for AVX2 +
// FMA, but nothing from the headers above: their inline functions may be
// shared with code that runs on CPUs without AVX2. MSVC needs nothing: it
// accepts AVX2 intrinsics without /arch.
#if defined(NEQSIM_SIMD_DISPATCH) && !defined(_MSC_VER)
#if defined(__clang__)
#pragma clang attribute push(__attribute__((target("avx2,fma"))), apply_to = function)
#else
#pragma GCC push_options
#pragma GCC target("avx2,fma")
#endif
#endif

namespace quantum::internal {

namespace {

// std::complex<double> is laid out as double[2] = {real, imaginary}, and
// the standard allows accessing it through this cast.
inline const double* AsDoubles(const Complex* value) {
  return reinterpret_cast<const double*>(value);
}
inline double* AsDoubles(Complex* value) {
  return reinterpret_cast<double*>(value);
}

inline __m256d LoadPair(const Complex* source) {
  return _mm256_loadu_pd(AsDoubles(source));
}
inline void StorePair(Complex* destination, __m256d value) {
  _mm256_storeu_pd(AsDoubles(destination), value);
}
// Swaps the real and imaginary part of each amplitude.
inline __m256d SwapParts(__m256d value) {
  return _mm256_permute_pd(value, 0b0101);
}

// A register wrapped in a struct, for scratch arrays: GCC drops the
// attributes of __m256d when it is used directly as a template argument.
// The kernels keep fixed-size scratch in plain local arrays, which GCC
// promotes to registers (wrapping them in a class defeats that).
struct Slot {
  __m256d value;
};

// Scratch registers on the heap, for operators too large for the stack
// arrays, aligned for __m256d. (A std::vector<Slot> is not always: inside
// `#pragma GCC target` code, GCC allocates it with 16-byte alignment.)
struct AlignedSlotDeleter {
  void operator()(Slot* slots) const {
    ::operator delete[](slots, std::align_val_t{alignof(Slot)});
  }
};
using HeapSlots = std::unique_ptr<Slot[], AlignedSlotDeleter>;
inline HeapSlots AllocateSlots(std::size_t count) {
  if (count == 0) return HeapSlots(nullptr);
  return HeapSlots(static_cast<Slot*>(
      ::operator new[](count * sizeof(Slot), std::align_val_t{alignof(Slot)})));
}

// Base index of amplitude group `counter`: InsertZeroBits, unrolled when
// the qubit count is known at compile time.
template <std::size_t kFixedQubits>
inline std::size_t GroupBase(std::size_t counter,
                             const std::size_t* fixed_positions,
                             const QubitLayout& layout) {
  if constexpr (kFixedQubits != 0) {
    for (std::size_t j = 0; j < kFixedQubits; ++j) {
      counter = InsertZeroBit(counter, fixed_positions[j]);
    }
    return counter;
  } else {
    return InsertZeroBits(counter, layout.sorted_positions);
  }
}

// Displacement from a group's base index to the amplitude whose
// operator-local index is `local_index` (qubits[0] is its top bit).
std::size_t LocalOffset(std::size_t local_index, const QubitLayout& layout) {
  const std::size_t qubit_count = layout.bit_values.size();
  std::size_t offset = 0;
  for (std::size_t j = 0; j < qubit_count; ++j) {
    if ((local_index >> (qubit_count - 1 - j)) & 1U) {
      offset |= layout.bit_values[j];
    }
  }
  return offset;
}

// Dense k-qubit kernel for operators that do not act on bit position 0.
// Each iteration processes two adjacent groups, one per register half.
// kFixedQubits is k when known at compile time (1 to 4), or 0 for any k;
// a nonzero value gives every loop a constant trip count, so it unrolls.
template <std::size_t kFixedQubits>
void ApplyDenseAcrossGroups(const Matrix& matrix, const QubitLayout& layout,
                            StateVector* amplitudes) {
  constexpr std::size_t kFixedSize =
      kFixedQubits == 0 ? 0 : std::size_t{1} << kFixedQubits;
  const std::size_t dynamic_size = matrix.rows();

  std::vector<std::size_t> offsets(dynamic_size);
  for (std::size_t m = 0; m < dynamic_size; ++m) {
    offsets[m] = LocalOffset(m, layout);
  }
  std::size_t fixed_positions[kFixedQubits == 0 ? 1 : kFixedQubits] = {};
  for (std::size_t j = 0; j < kFixedQubits; ++j) {
    fixed_positions[j] = static_cast<std::size_t>(layout.sorted_positions[j]);
  }

  const double* entries = AsDoubles(matrix.entries().data());
  const std::size_t* offset_data = offsets.data();
  Complex* data = amplitudes->data();
  const std::size_t groups = amplitudes->size() / dynamic_size;
  const std::size_t group_pairs = groups / 2;

#pragma omp parallel if (groups >= kParallelThreshold)
  {
    // Set inside the parallel region: OpenMP passes outside variables by
    // pointer, so this keeps the trip count visible as a constant.
    const std::size_t size = kFixedSize != 0 ? kFixedSize : dynamic_size;
    constexpr std::size_t kStackSlots = kFixedSize == 0 ? 1 : kFixedSize;
    Slot stack_inputs[kStackSlots];
    Slot stack_swapped[kStackSlots];
    const HeapSlots heap_slots = AllocateSlots(kFixedSize == 0 ? 2 * size : 0);
    Slot* inputs = kFixedSize == 0 ? heap_slots.get() : stack_inputs;
    Slot* swapped = kFixedSize == 0 ? heap_slots.get() + size : stack_swapped;

#pragma omp for schedule(static)
    for (std::size_t group_pair = 0; group_pair < group_pairs; ++group_pair) {
      Complex* base =
          data + GroupBase<kFixedQubits>(2 * group_pair, fixed_positions,
                                         layout);
      for (std::size_t column = 0; column < size; ++column) {
        inputs[column].value = LoadPair(base + offset_data[column]);
        swapped[column].value = SwapParts(inputs[column].value);
      }
      for (std::size_t row = 0; row < size; ++row) {
        const double* row_entries = entries + 2 * row * size;
        __m256d real_sum = _mm256_setzero_pd();
        __m256d imaginary_sum = _mm256_setzero_pd();
        for (std::size_t column = 0; column < size; ++column) {
          real_sum =
              _mm256_fmadd_pd(_mm256_broadcast_sd(row_entries + 2 * column),
                              inputs[column].value, real_sum);
          imaginary_sum = _mm256_fmadd_pd(
              _mm256_broadcast_sd(row_entries + 2 * column + 1),
              swapped[column].value, imaginary_sum);
        }
        StorePair(base + offset_data[row],
                  _mm256_addsub_pd(real_sum, imaginary_sum));
      }
    }
  }
}

// Dense k-qubit kernel for operators that act on bit position 0. Within a
// group, amplitudes whose operator-local indices differ only in the bit-0
// qubit sit next to each other, so each register holds such a pair
// [x_m, x_m'] (a "column pair"). For an output row r, multiplying by
// [M(r, m), M(r, m')] element-wise and summing over column pairs leaves
// y_r split across the two halves of an accumulator. Rows are handled in
// the same pairs (r, r'), whose outputs are adjacent: two 128-bit
// shuffles and an add turn the accumulators of r and r' into [y_r, y_r'],
// stored with one full-width write.
template <std::size_t kFixedQubits>
void ApplyDenseWithinGroup(const Matrix& matrix, const QubitLayout& layout,
                           StateVector* amplitudes) {
  constexpr std::size_t kFixedHalf =
      kFixedQubits == 0 ? 0 : std::size_t{1} << (kFixedQubits - 1);
  const std::size_t qubit_count = layout.bit_values.size();
  const std::size_t size = matrix.rows();
  const std::size_t dynamic_half = size / 2;

  // Operator-local bit of the qubit at bit position 0.
  std::size_t pair_bit = 0;
  for (std::size_t j = 0; j < qubit_count; ++j) {
    if (layout.bit_values[j] == 1) {
      pair_bit = std::size_t{1} << (qubit_count - 1 - j);
    }
  }
  // first_of_pair[h]: local index of pair h's first element (bit-0 qubit
  // clear); offsets[h]: its displacement from the group base. The second
  // element is the next amplitude in memory.
  std::vector<std::size_t> first_of_pair(dynamic_half);
  std::vector<std::size_t> offsets(dynamic_half);
  for (std::size_t h = 0; h < dynamic_half; ++h) {
    const std::size_t low_bits = h & (pair_bit - 1);
    first_of_pair[h] = ((h - low_bits) << 1) | low_bits;
    offsets[h] = LocalOffset(first_of_pair[h], layout);
  }
  // coefficients[row * half + c]: the entries M(row, m) = a + bi and
  // M(row, m') = a' + b'i that multiply column pair c, laid out to match
  // a register holding [x_m, x_m'].
  struct alignas(32) PairCoefficients {
    double real[4];       // [a, a, a', a']
    double imaginary[4];  // [b, b, b', b']
  };
  std::vector<PairCoefficients> coefficients(size * dynamic_half);
  for (std::size_t row = 0; row < size; ++row) {
    for (std::size_t c = 0; c < dynamic_half; ++c) {
      const Complex first = matrix(row, first_of_pair[c]);
      const Complex second = matrix(row, first_of_pair[c] | pair_bit);
      coefficients[row * dynamic_half + c] = {
          {first.real(), first.real(), second.real(), second.real()},
          {first.imag(), first.imag(), second.imag(), second.imag()}};
    }
  }
  std::size_t fixed_positions[kFixedQubits == 0 ? 1 : kFixedQubits] = {};
  for (std::size_t j = 0; j < kFixedQubits; ++j) {
    fixed_positions[j] = static_cast<std::size_t>(layout.sorted_positions[j]);
  }

  const PairCoefficients* coefficient_data = coefficients.data();
  const std::size_t* offset_data = offsets.data();
  const std::size_t* first_data = first_of_pair.data();
  Complex* data = amplitudes->data();
  const std::size_t groups = amplitudes->size() / size;

#pragma omp parallel if (groups >= kParallelThreshold)
  {
    // Set inside the parallel region, as in ApplyDenseAcrossGroups.
    const std::size_t half = kFixedHalf != 0 ? kFixedHalf : dynamic_half;
    constexpr std::size_t kStackSlots = kFixedHalf == 0 ? 1 : kFixedHalf;
    Slot stack_inputs[kStackSlots];
    Slot stack_swapped[kStackSlots];
    const HeapSlots heap_slots = AllocateSlots(kFixedHalf == 0 ? 2 * half : 0);
    Slot* inputs = kFixedHalf == 0 ? heap_slots.get() : stack_inputs;
    Slot* swapped = kFixedHalf == 0 ? heap_slots.get() + half : stack_swapped;

    // Row `row` summed over all column pairs, still split across halves.
    auto row_sum = [&](std::size_t row) {
      const PairCoefficients* row_coefficients =
          coefficient_data + row * half;
      __m256d real_sum = _mm256_setzero_pd();
      __m256d imaginary_sum = _mm256_setzero_pd();
      for (std::size_t c = 0; c < half; ++c) {
        real_sum = _mm256_fmadd_pd(_mm256_load_pd(row_coefficients[c].real),
                                   inputs[c].value, real_sum);
        imaginary_sum =
            _mm256_fmadd_pd(_mm256_load_pd(row_coefficients[c].imaginary),
                            swapped[c].value, imaginary_sum);
      }
      return _mm256_addsub_pd(real_sum, imaginary_sum);
    };

#pragma omp for schedule(static)
    for (std::size_t group = 0; group < groups; ++group) {
      Complex* base =
          data + GroupBase<kFixedQubits>(group, fixed_positions, layout);
      for (std::size_t c = 0; c < half; ++c) {
        inputs[c].value = LoadPair(base + offset_data[c]);
        swapped[c].value = SwapParts(inputs[c].value);
      }
      for (std::size_t h = 0; h < half; ++h) {
        const __m256d first = row_sum(first_data[h]);
        const __m256d second = row_sum(first_data[h] | pair_bit);
        StorePair(base + offset_data[h],
                  _mm256_add_pd(_mm256_permute2f128_pd(first, second, 0x20),
                                _mm256_permute2f128_pd(first, second, 0x31)));
      }
    }
  }
}

// Dense kernel for kFixedQubits qubits (0: any count), by memory layout.
template <std::size_t kFixedQubits>
void ApplyDense(const Matrix& matrix, const QubitLayout& layout,
                StateVector* amplitudes) {
  if (layout.sorted_positions[0] == 0) {
    ApplyDenseWithinGroup<kFixedQubits>(matrix, layout, amplitudes);
  } else {
    ApplyDenseAcrossGroups<kFixedQubits>(matrix, layout, amplitudes);
  }
}

// Element-wise complex product of two registers: [a0 * b0, a1 * b1].
inline __m256d MultiplyComplex(__m256d a, __m256d b) {
  const __m256d b_real = _mm256_movedup_pd(b);          // [br0 br0 br1 br1]
  const __m256d b_imaginary = _mm256_permute_pd(b, 0b1111);  // [bi0 ...]
  return _mm256_fmaddsub_pd(
      b_real, a, _mm256_mul_pd(b_imaginary, _mm256_permute_pd(a, 0b0101)));
}

// Gathers the bits of `value` selected by `mask` into the low bits, in
// ascending position order (BMI2 PEXT when available).
inline std::size_t ExtractBits(std::size_t value, std::size_t mask) {
#ifdef __BMI2__
  return static_cast<std::size_t>(
      _pext_u64(static_cast<unsigned long long>(value),
                static_cast<unsigned long long>(mask)));
#else
  std::size_t result = 0;
  std::size_t output_bit = 1;
  for (std::size_t remaining = mask; remaining != 0;
       remaining &= remaining - 1) {
    const std::size_t lowest_bit = remaining & (~remaining + 1);
    if (value & lowest_bit) result |= output_bit;
    output_bit <<= 1;
  }
  return result;
#endif
}

// Diagonal kernel body. With kTouchesBitZero, amplitudes 2i and 2i + 1
// have different phases, at adjacent packed indices; otherwise they share
// one phase, which is broadcast to both halves of the register.
template <bool kTouchesBitZero>
void ApplyPackedDiagonal(const std::vector<Complex>& packed_phases,
                         std::size_t mask, StateVector* amplitudes) {
  const Complex* phases = packed_phases.data();
  double* data = AsDoubles(amplitudes->data());
  const std::size_t pairs = amplitudes->size() / 2;

#pragma omp parallel for schedule(static) if (pairs >= kParallelThreshold)
  for (std::size_t pair = 0; pair < pairs; ++pair) {
    const std::size_t packed = ExtractBits(2 * pair, mask);
    __m256d phase;
    if constexpr (kTouchesBitZero) {
      phase = _mm256_loadu_pd(AsDoubles(phases + packed));
    } else {
      phase = _mm256_broadcast_pd(
          reinterpret_cast<const __m128d*>(phases + packed));
    }
    double* address = data + 4 * pair;
    _mm256_storeu_pd(address,
                     MultiplyComplex(_mm256_loadu_pd(address), phase));
  }
}

// Sum of the four elements of `value`.
inline double SumElements(__m256d value) {
  alignas(32) double elements[4];
  _mm256_store_pd(elements, value);
  return (elements[0] + elements[1]) + (elements[2] + elements[3]);
}

}  // namespace

void SimdApplyMatrix(const Matrix& matrix, const QubitLayout& layout,
                     StateVector* amplitudes) {
  switch (layout.bit_values.size()) {
    case 1:
      ApplyDense<1>(matrix, layout, amplitudes);
      break;
    case 2:
      ApplyDense<2>(matrix, layout, amplitudes);
      break;
    case 3:
      ApplyDense<3>(matrix, layout, amplitudes);
      break;
    case 4:
      ApplyDense<4>(matrix, layout, amplitudes);
      break;
    default:
      ApplyDense<0>(matrix, layout, amplitudes);
  }
}

void SimdApplyDiagonal(const std::vector<Complex>& diagonal,
                       const QubitLayout& layout, StateVector* amplitudes) {
  const std::size_t qubit_count = layout.bit_values.size();
  std::size_t mask = 0;
  for (std::size_t bit_value : layout.bit_values) mask |= bit_value;

  // The kernel indexes phases by the selected bits packed in ascending
  // position order (what ExtractBits returns). Reorder the diagonal, which
  // is indexed with qubits[0] as the top bit, to match.
  std::vector<Complex> packed_phases(diagonal.size());
  for (std::size_t packed = 0; packed < diagonal.size(); ++packed) {
    std::size_t local_index = 0;
    for (std::size_t j = 0; j < qubit_count; ++j) {
      // Qubit j's bit lands at this rank: the number of selected bits
      // below it.
      const auto rank = static_cast<std::size_t>(
          std::popcount(mask & (layout.bit_values[j] - 1)));
      local_index = (local_index << 1) | ((packed >> rank) & 1U);
    }
    packed_phases[packed] = diagonal[local_index];
  }

  if ((mask & 1U) != 0) {
    ApplyPackedDiagonal<true>(packed_phases, mask, amplitudes);
  } else {
    ApplyPackedDiagonal<false>(packed_phases, mask, amplitudes);
  }
}

Complex SimdInnerProduct(const StateVector& left, const StateVector& right) {
  const std::size_t size = left.size();
  const std::size_t pairs = size / 2;
  const double* left_data = AsDoubles(left.data());
  const double* right_data = AsDoubles(right.data());
  double real_sum = 0.0;
  double imaginary_sum = 0.0;

  // conj(l) * r = (lr rr + li ri) + (lr ri - li rr)i. `direct` collects
  // l * r element-wise and `crossed` collects l * swap(r).
#pragma omp parallel if (size >= kParallelThreshold) \
    reduction(+ : real_sum, imaginary_sum)
  {
    __m256d direct = _mm256_setzero_pd();
    __m256d crossed = _mm256_setzero_pd();
#pragma omp for schedule(static)
    for (std::size_t pair = 0; pair < pairs; ++pair) {
      const __m256d l = _mm256_loadu_pd(left_data + 4 * pair);
      const __m256d r = _mm256_loadu_pd(right_data + 4 * pair);
      direct = _mm256_fmadd_pd(l, r, direct);
      crossed = _mm256_fmadd_pd(l, _mm256_permute_pd(r, 0b0101), crossed);
    }
    alignas(32) double crossed_elements[4];
    _mm256_store_pd(crossed_elements, crossed);
    real_sum += SumElements(direct);
    imaginary_sum += (crossed_elements[0] - crossed_elements[1]) +
                     (crossed_elements[2] - crossed_elements[3]);
  }
  if (size % 2 != 0) {
    const Complex term = std::conj(left[size - 1]) * right[size - 1];
    real_sum += term.real();
    imaginary_sum += term.imag();
  }
  return {real_sum, imaginary_sum};
}

double SimdSquaredNorm(const StateVector& amplitudes) {
  const std::size_t size = amplitudes.size();
  const std::size_t pairs = size / 2;
  const double* data = AsDoubles(amplitudes.data());
  double sum = 0.0;
#pragma omp parallel if (size >= kParallelThreshold) reduction(+ : sum)
  {
    __m256d squares = _mm256_setzero_pd();
#pragma omp for schedule(static)
    for (std::size_t pair = 0; pair < pairs; ++pair) {
      const __m256d value = _mm256_loadu_pd(data + 4 * pair);
      squares = _mm256_fmadd_pd(value, value, squares);
    }
    sum += SumElements(squares);
  }
  if (size % 2 != 0) sum += std::norm(amplitudes[size - 1]);
  return sum;
}

std::vector<double> SimdSquaredMagnitudes(const StateVector& amplitudes) {
  const std::size_t size = amplitudes.size();
  const std::size_t quads = size / 4;
  const double* data = AsDoubles(amplitudes.data());
  std::vector<double> magnitudes(size);
  double* output = magnitudes.data();

#pragma omp parallel for schedule(static) if (size >= kParallelThreshold)
  for (std::size_t quad = 0; quad < quads; ++quad) {
    const __m256d first = _mm256_loadu_pd(data + 8 * quad);
    const __m256d second = _mm256_loadu_pd(data + 8 * quad + 4);
    // hadd gives [|x0|², |x2|², |x1|², |x3|²]; the permute restores order.
    const __m256d sums = _mm256_hadd_pd(_mm256_mul_pd(first, first),
                                        _mm256_mul_pd(second, second));
    _mm256_storeu_pd(output + 4 * quad, _mm256_permute4x64_pd(sums, 0xD8));
  }
  for (std::size_t i = 4 * quads; i < size; ++i) {
    magnitudes[i] = std::norm(amplitudes[i]);
  }
  return magnitudes;
}

}  // namespace quantum::internal

#if defined(NEQSIM_SIMD_DISPATCH) && !defined(_MSC_VER)
#if defined(__clang__)
#pragma clang attribute pop
#else
#pragma GCC pop_options
#endif
#endif

#endif  // QUANTUM_SIMD_KERNELS
