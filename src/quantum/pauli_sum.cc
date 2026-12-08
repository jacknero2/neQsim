#include "simulator_backend/pauli_sum.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <set>
#include <sstream>

#include "simulator_backend/common.h"

namespace quantum {

namespace {

// States at least this large are processed by all cores (OpenMP).
constexpr std::size_t kParallelThreshold = std::size_t{1} << 14;

}  // namespace

void PauliSum::AddTerm(double coefficient, const std::string& paulis,
                       const std::vector<int>& qubits) {
  QUANTUM_CHECK(paulis.size() == qubits.size(),
                "A Pauli term needs one qubit per letter: \"" + paulis +
                    "\" has " + std::to_string(paulis.size()) +
                    " letters but " + std::to_string(qubits.size()) +
                    " qubits");
  QUANTUM_CHECK(std::set<int>(qubits.begin(), qubits.end()).size() ==
                    qubits.size(),
                "A Pauli term cannot use the same qubit twice");
  PauliTerm term;
  term.coefficient = coefficient;
  term.qubits = qubits;
  for (char letter : paulis) {
    const char upper =
        static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
    QUANTUM_CHECK(upper == 'I' || upper == 'X' || upper == 'Y' || upper == 'Z',
                  std::string("Unknown Pauli letter '") + letter +
                      "' (use I, X, Y or Z)");
    term.paulis += upper;
  }
  for (int qubit : qubits) {
    QUANTUM_CHECK(qubit >= 0, "Pauli term qubit indices must be >= 0");
  }
  terms_.push_back(std::move(term));
}

int PauliSum::MinimumNumberOfQubits() const {
  int highest = -1;
  for (const PauliTerm& term : terms_) {
    for (int qubit : term.qubits) highest = std::max(highest, qubit);
  }
  return highest + 1;
}

double PauliSum::Expectation(const QuantumState& state) const {
  const int number_of_qubits = state.number_of_qubits();
  QUANTUM_CHECK(MinimumNumberOfQubits() <= number_of_qubits,
                "The observable uses qubit " +
                    std::to_string(MinimumNumberOfQubits() - 1) +
                    " but the register has " +
                    std::to_string(number_of_qubits) + " qubits");
  const StateVector& amplitudes = state.amplitudes();
  const std::size_t dimension = amplitudes.size();
  double total = 0.0;
  for (const PauliTerm& term : terms_) {
    // P|z> = i^(number of Y) * (-1)^popcount(z & phase_mask) |z ^ flip_mask>,
    // with X and Y flipping their bit and Y and Z contributing a sign.
    std::size_t flip_mask = 0;
    std::size_t phase_mask = 0;
    int number_of_y = 0;
    for (std::size_t i = 0; i < term.paulis.size(); ++i) {
      const std::size_t bit =
          std::size_t{1}
          << static_cast<std::size_t>(number_of_qubits - 1 - term.qubits[i]);
      switch (term.paulis[i]) {
        case 'X':
          flip_mask |= bit;
          break;
        case 'Y':
          flip_mask |= bit;
          phase_mask |= bit;
          ++number_of_y;
          break;
        case 'Z':
          phase_mask |= bit;
          break;
        default:
          break;
      }
    }
    const Complex y_phase[4] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    const Complex global = y_phase[number_of_y % 4];
    double real_sum = 0.0;
    double imaginary_sum = 0.0;
#pragma omp parallel for schedule(static) \
    reduction(+ : real_sum, imaginary_sum) if (dimension >= kParallelThreshold)
    for (std::size_t z = 0; z < dimension; ++z) {
      const double sign = (std::popcount(z & phase_mask) & 1) ? -1.0 : 1.0;
      const Complex contribution =
          std::conj(amplitudes[z ^ flip_mask]) * amplitudes[z] * sign;
      real_sum += contribution.real();
      imaginary_sum += contribution.imag();
    }
    // Hermitian, so the result is real up to rounding.
    total += term.coefficient *
             (global * Complex(real_sum, imaginary_sum)).real();
  }
  return total;
}

std::string PauliSum::ToString() const {
  if (terms_.empty()) return "0";
  std::ostringstream text;
  for (std::size_t t = 0; t < terms_.size(); ++t) {
    const PauliTerm& term = terms_[t];
    double coefficient = term.coefficient;
    if (t > 0) {
      text << (coefficient < 0 ? " - " : " + ");
      coefficient = std::abs(coefficient);
    } else if (coefficient < 0) {
      text << "-";
      coefficient = -coefficient;
    }
    if (coefficient != 1.0) text << coefficient << " ";
    bool any = false;
    for (std::size_t i = 0; i < term.paulis.size(); ++i) {
      if (term.paulis[i] == 'I') continue;
      text << (any ? " " : "") << term.paulis[i] << term.qubits[i];
      any = true;
    }
    if (!any) text << "I";
  }
  return text.str();
}

}  // namespace quantum
