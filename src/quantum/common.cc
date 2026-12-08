#include "simulator_backend/common.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <sstream>

namespace quantum {

void CheckFailed(const char* file, int line, const char* condition_text,
                 const std::string& message) {
  // Keep only the file name: the build directory is noise to a user.
  std::string path = file;
  const std::size_t slash = path.find_last_of("/\\");
  if (slash != std::string::npos) path = path.substr(slash + 1);
  (void)condition_text;  // The message already says what was expected.
  throw Error(message, path + ":" + std::to_string(line));
}

int Log2(std::size_t power_of_two) {
  QUANTUM_CHECK(IsPowerOfTwo(power_of_two),
                "Log2 expects a power of two, got " +
                    std::to_string(power_of_two));
  int exponent = 0;
  while (power_of_two > 1) {
    power_of_two >>= 1;
    ++exponent;
  }
  return exponent;
}

namespace {

// Formats one real number with fixed precision, trimming trailing zeros.
std::string FormatReal(double value, int precision) {
  std::ostringstream stream;
  stream.setf(std::ios::fixed);
  stream.precision(precision);
  stream << value;
  std::string text = stream.str();
  if (text.find('.') != std::string::npos) {
    while (text.back() == '0') text.pop_back();
    if (text.back() == '.') text.pop_back();
  }
  return text == "-0" ? "0" : text;
}

}  // namespace

std::string FormatComplex(Complex value, int precision) {
  const double rounding = 0.5 * std::pow(10.0, -precision);
  const bool has_real = std::abs(value.real()) >= rounding;
  const bool has_imaginary = std::abs(value.imag()) >= rounding;
  if (!has_real && !has_imaginary) return "0";
  if (!has_imaginary) return FormatReal(value.real(), precision);

  std::string imaginary_text;
  const double imaginary_magnitude = std::abs(value.imag());
  if (std::abs(imaginary_magnitude - 1.0) >= rounding) {
    imaginary_text = FormatReal(imaginary_magnitude, precision);
  }
  imaginary_text += "i";

  if (!has_real) {
    return (value.imag() < 0 ? "-" : "") + imaginary_text;
  }
  return FormatReal(value.real(), precision) +
         (value.imag() < 0 ? "-" : "+") + imaginary_text;
}

std::string FormatKet(std::size_t basis_index, int number_of_qubits) {
  std::string bits;
  for (int qubit = 0; qubit < number_of_qubits; ++qubit) {
    const int shift = number_of_qubits - 1 - qubit;
    bits += ((basis_index >> shift) & 1U) ? '1' : '0';
  }
  return "|" + bits + ">";
}

}  // namespace quantum
