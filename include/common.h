// Shared definitions used throughout the quantum library: numeric types,
// constants, error checking, and small formatting helpers.

#ifndef FINAL_PROJECT_COMMON_H_
#define FINAL_PROJECT_COMMON_H_

#include <complex>
#include <cstddef>
#include <string>
#include <vector>

namespace quantum {

// Complex amplitude type used for every state vector and matrix entry.
using Complex = std::complex<double>;

// Full register state: 2^n amplitudes indexed by computational basis state.
using StateVector = std::vector<Complex>;

inline constexpr double kPi = 3.14159265358979323846;

// Absolute tolerance for floating-point comparisons (unitarity, norms, ...).
inline constexpr double kTolerance = 1e-9;

// Prints "file:line: Check failed: condition_text: message" to stderr and
// aborts. Called by QUANTUM_CHECK; not meant to be used directly.
[[noreturn]] void CheckFailed(const char* file, int line,
                              const char* condition_text,
                              const std::string& message);

// Aborts with a descriptive message when `condition` is false. Used for API
// misuse (bad qubit index, non-unitary gate, ...) in place of exceptions
#define QUANTUM_CHECK(condition, message)                              \
  do {                                                                 \
    if (!(condition)) {                                                \
      ::quantum::CheckFailed(__FILE__, __LINE__, #condition, message); \
    }                                                                  \
  } while (false)

// True if `value` is a positive power of two.
inline bool IsPowerOfTwo(std::size_t value) {
  return value != 0 && (value & (value - 1)) == 0;
}

// Base-2 logarithm of a power of two, e.g. the qubit count of a dimension.
int Log2(std::size_t power_of_two);

// Formats a complex number compactly: "0.7071", "-0.5i", "0.5+0.5i", "0".
// Parts smaller than kTolerance are dropped.
std::string FormatComplex(Complex value, int precision = 4);

// Formats basis index `basis_index` as a ket over `number_of_qubits`
// qubits, qubit 0 first, e.g. (5, 3) -> "|101>".
std::string FormatKet(std::size_t basis_index, int number_of_qubits);

}  // namespace quantum

#endif  // FINAL_PROJECT_COMMON_H_
