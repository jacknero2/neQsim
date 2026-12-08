#include "simulator_backend/observable.h"

#include <cctype>
#include <cmath>
#include <sstream>
#include <utility>

#include "simulator_backend/kernels.h"

namespace quantum {

namespace {

// Tolerance for treating two eigenvalues as the same (degenerate).
constexpr double kEigenvalueTolerance = 1e-8;

// Uniform double in [0, 1).
double UniformRandom(std::mt19937_64& generator) {
  return std::uniform_real_distribution<double>(0.0, 1.0)(generator);
}

// Shortest readable text for a real number: "0.5", "-2", "1e-05".
std::string FormatNumber(double value) {
  std::ostringstream stream;
  stream.precision(6);
  stream << value;
  return stream.str();
}

// Throws Error unless `qubits` matches the observable's qubit count.
void CheckQubitCount(const Observable& observable,
                     const std::vector<int>& qubits) {
  QUANTUM_CHECK(static_cast<int>(qubits.size()) ==
                    observable.number_of_qubits(),
                "Observable " + observable.name() + " acts on " +
                    std::to_string(observable.number_of_qubits()) +
                    " qubit(s) but was given " +
                    std::to_string(qubits.size()));
}

}  // namespace

// ----------------------------------------------------------- Observable

Observable::Observable(std::string name, Matrix hermitian)
    : name_(std::move(name)), matrix_(std::move(hermitian)) {
  QUANTUM_CHECK(matrix_.IsSquare() && IsPowerOfTwo(matrix_.rows()) &&
                    matrix_.rows() >= 2,
                "Observable " + name_ + " needs a 2^k x 2^k matrix");
  QUANTUM_CHECK(matrix_.IsHermitian(1e-7),
                "Observable " + name_ + " matrix is not Hermitian");
  number_of_qubits_ = Log2(matrix_.rows());

  // Group eigenvectors with equal eigenvalues into one projector each.
  const EigenDecomposition decomposition = DiagonalizeHermitian(matrix_);
  const std::size_t dimension = matrix_.rows();
  for (std::size_t column = 0; column < dimension; ++column) {
    const double eigenvalue = decomposition.eigenvalues[column];
    if (eigenspaces_.empty() ||
        std::abs(eigenvalue - eigenspaces_.back().eigenvalue) >
            kEigenvalueTolerance) {
      eigenspaces_.push_back({eigenvalue, Matrix(dimension, dimension)});
    }
    Matrix& projector = eigenspaces_.back().projector;
    for (std::size_t row = 0; row < dimension; ++row) {
      for (std::size_t other = 0; other < dimension; ++other) {
        projector(row, other) +=
            decomposition.eigenvectors(row, column) *
            std::conj(decomposition.eigenvectors(other, column));
      }
    }
  }
}

Observable Observable::PauliString(const std::string& paulis) {
  QUANTUM_CHECK(!paulis.empty(), "Pauli string cannot be empty");
  Matrix product = Matrix::Identity(1);
  std::string name;
  for (char letter : paulis) {
    const char upper =
        static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
    Matrix factor;
    switch (upper) {
      case 'I':
        factor = Gate::Identity().matrix();
        break;
      case 'X':
        factor = Gate::PauliX().matrix();
        break;
      case 'Y':
        factor = Gate::PauliY().matrix();
        break;
      case 'Z':
        factor = Gate::PauliZ().matrix();
        break;
      default:
        CheckFailed(__FILE__, __LINE__, "letter in {I, X, Y, Z}",
                    "Invalid Pauli letter '" + std::string(1, letter) +
                        "' in \"" + paulis + "\"");
    }
    product = product.Tensor(factor);
    name += upper;
  }
  return Observable(std::move(name), std::move(product));
}

Observable Observable::FromMatrix(const std::string& name,
                                  const Matrix& hermitian) {
  return Observable(name, hermitian);
}

Observable Observable::FromGate(const Gate& gate) {
  QUANTUM_CHECK(gate.matrix().IsHermitian(1e-7),
                "Gate " + gate.Label() +
                    " is not Hermitian, so it is not an observable");
  return Observable(gate.Label(), gate.matrix());
}

Observable Observable::operator+(const Observable& other) const {
  QUANTUM_CHECK(number_of_qubits_ == other.number_of_qubits_,
                "Cannot add observables on different qubit counts");
  return Observable(name_ + " + " + other.name_, matrix_ + other.matrix_);
}

Observable Observable::operator*(double coefficient) const {
  const bool is_sum = name_.find(' ') != std::string::npos;
  const std::string scaled_name =
      FormatNumber(coefficient) + "·" + (is_sum ? "(" + name_ + ")" : name_);
  return Observable(scaled_name, matrix_ * Complex(coefficient));
}

Observable operator*(double coefficient, const Observable& observable) {
  return observable * coefficient;
}

double Observable::Expectation(const QuantumState& state,
                               const std::vector<int>& qubits) const {
  CheckQubitCount(*this, qubits);
  QuantumState transformed = state;  // O|psi>
  ApplyMatrix(matrix_, qubits, &transformed);
  // Real for Hermitian O; any imaginary part is rounding noise.
  return InnerProduct(state.amplitudes(), transformed.amplitudes()).real();
}

std::vector<double> Observable::OutcomeProbabilities(
    const QuantumState& state, const std::vector<int>& qubits) const {
  CheckQubitCount(*this, qubits);
  std::vector<double> probabilities;
  for (const Eigenspace& eigenspace : eigenspaces_) {
    // p = <psi|P|psi> = || P|psi> ||^2 since P is a projector.
    QuantumState projected = state;
    ApplyMatrix(eigenspace.projector, qubits, &projected);
    const double norm = projected.Norm();
    probabilities.push_back(norm * norm);
  }
  return probabilities;
}

// ---------------------------------------------------- MeasurementResult

std::string MeasurementResult::ToString() const {
  std::string text = label + " on q[";
  for (std::size_t i = 0; i < qubits.size(); ++i) {
    text += (i > 0 ? "," : "") + std::to_string(qubits[i]);
  }
  text += "] -> ";
  switch (type) {
    case Type::kComputationalBasis: {
      std::string bit_text;
      for (int bit : bits) bit_text += static_cast<char>('0' + bit);
      text += "|" + bit_text + ">";
      break;
    }
    case Type::kObservable:
      text += "eigenvalue " + FormatNumber(value);
      break;
    case Type::kExpectationValue:
      return text + FormatNumber(value);
  }
  return text + " (p = " + FormatNumber(probability) + ")";
}

// ---------------------------------------------------------- Measurement

Measurement::Measurement(Observable observable)
    : observable_(std::move(observable)) {}

MeasurementResult Measurement::Perform(QuantumState* state,
                                       std::mt19937_64& generator) const {
  MeasurementResult result;
  result.label = Label();
  result.qubits = qubits();

  if (is_computational_basis()) {
    result.type = MeasurementResult::Type::kComputationalBasis;
    result.bits = state->Measure(qubits(), generator, &result.probability);
    for (int bit : result.bits) result.value = 2.0 * result.value + bit;
    return result;
  }

  // Sample an eigenspace by its Born probability, then project onto it.
  result.type = MeasurementResult::Type::kObservable;
  const std::vector<Eigenspace>& eigenspaces = observable_->eigenspaces();
  const std::vector<double> probabilities =
      observable_->OutcomeProbabilities(*state, qubits());
  double threshold = UniformRandom(generator);
  std::size_t chosen = eigenspaces.size() - 1;
  for (std::size_t i = 0; i < eigenspaces.size(); ++i) {
    threshold -= probabilities[i];
    if (threshold < 0.0) {
      chosen = i;
      break;
    }
  }
  ApplyMatrix(eigenspaces[chosen].projector, qubits(), state);
  state->Normalize();
  result.value = eigenspaces[chosen].eigenvalue;
  result.probability = probabilities[chosen];
  return result;
}

std::string Measurement::Label() const {
  return is_computational_basis() ? "M" : "M[" + observable_->name() + "]";
}

int Measurement::RequiredNumberOfQubits() const {
  return is_computational_basis() ? 0 : observable_->number_of_qubits();
}

std::unique_ptr<Operation> Measurement::Clone() const {
  return std::make_unique<Measurement>(*this);
}

// ----------------------------------------------------- ExpectationValue

ExpectationValue::ExpectationValue(Observable observable)
    : observable_(std::move(observable)) {}

MeasurementResult ExpectationValue::Evaluate(const QuantumState& state) const {
  MeasurementResult result;
  result.type = MeasurementResult::Type::kExpectationValue;
  result.label = Label();
  result.qubits = qubits();
  result.value = observable_.Expectation(state, qubits());
  return result;
}

std::string ExpectationValue::Label() const {
  return "<" + observable_.name() + ">";
}

std::unique_ptr<Operation> ExpectationValue::Clone() const {
  return std::make_unique<ExpectationValue>(*this);
}

}  // namespace quantum
