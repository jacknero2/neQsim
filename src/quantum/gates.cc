#include "simulator_backend/gates.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>

#include "simulator_backend/observable.h"

namespace quantum {

namespace {

const Complex kImaginaryUnit(0.0, 1.0);

// Upper-cases ASCII so gate lookup is case-insensitive.
std::string ToUpper(std::string text) {
  for (char& character : text) {
    character = static_cast<char>(
        std::toupper(static_cast<unsigned char>(character)));
  }
  return text;
}

// Throws Error unless `parameters` has exactly `expected` entries.
void CheckParameterCount(const std::string& name,
                         const std::vector<double>& parameters,
                         std::size_t expected) {
  QUANTUM_CHECK(parameters.size() == expected,
                "Gate " + name + " takes " + std::to_string(expected) +
                    " parameter(s), got " +
                    std::to_string(parameters.size()));
}

}  // namespace

std::string FormatAngle(double angle) {
  if (std::abs(angle) < kTolerance) return "0";
  const double multiple_of_pi = angle / kPi;
  for (int denominator = 1; denominator <= 8; ++denominator) {
    const double numerator = multiple_of_pi * denominator;
    const double rounded = std::round(numerator);
    if (std::abs(numerator - rounded) > 1e-9) continue;
    const long whole = std::lround(rounded);
    std::string text = whole < 0 ? "-" : "";
    if (std::labs(whole) != 1) text += std::to_string(std::labs(whole));
    text += "π";
    if (denominator != 1) text += "/" + std::to_string(denominator);
    return text;
  }
  std::ostringstream stream;
  stream.precision(4);
  stream << angle;
  return stream.str();
}

Gate::Gate(std::string name, Matrix matrix, std::vector<double> parameters,
           int number_of_controls, std::string target_name)
    : name_(std::move(name)),
      target_name_(target_name.empty() ? name_ : std::move(target_name)),
      matrix_(std::move(matrix)),
      parameters_(std::move(parameters)),
      number_of_controls_(number_of_controls) {
  QUANTUM_CHECK(matrix_.IsSquare() && IsPowerOfTwo(matrix_.rows()) &&
                    matrix_.rows() >= 2,
                "Gate " + name_ + " needs a 2^k x 2^k matrix with k >= 1");
  QUANTUM_CHECK(matrix_.IsUnitary(1e-7),
                "Gate " + name_ + " matrix is not unitary");
  number_of_qubits_ = Log2(matrix_.rows());
  QUANTUM_CHECK(number_of_controls_ >= 0 &&
                    number_of_controls_ < number_of_qubits_,
                "Gate " + name_ + " has an invalid number of controls");
}

// ------------------------------------------------- Single-qubit gates

Gate Gate::Identity() { return Gate("I", Matrix::Identity(2)); }

Gate Gate::Hadamard() {
  const double scale = 1.0 / std::sqrt(2.0);
  return Gate("H", Matrix(2, 2, {scale, scale, scale, -scale}));
}

Gate Gate::PauliX() { return Gate("X", Matrix(2, 2, {0, 1, 1, 0})); }

Gate Gate::PauliY() {
  return Gate("Y", Matrix(2, 2, {0, -kImaginaryUnit, kImaginaryUnit, 0}));
}

Gate Gate::PauliZ() { return Gate("Z", Matrix(2, 2, {1, 0, 0, -1})); }

Gate Gate::S() { return Gate("S", Matrix::Diagonal({1, kImaginaryUnit})); }

Gate Gate::SDagger() {
  return Gate("S†", Matrix::Diagonal({1, -kImaginaryUnit}));
}

Gate Gate::T() {
  return Gate("T", Matrix::Diagonal({1, std::polar(1.0, kPi / 4)}));
}

Gate Gate::TDagger() {
  return Gate("T†", Matrix::Diagonal({1, std::polar(1.0, -kPi / 4)}));
}

Gate Gate::SqrtX() {
  const Complex plus = 0.5 * (1.0 + kImaginaryUnit);
  const Complex minus = 0.5 * (1.0 - kImaginaryUnit);
  return Gate("√X", Matrix(2, 2, {plus, minus, minus, plus}));
}

Gate Gate::RotationX(double angle) {
  const double cosine = std::cos(angle / 2);
  const Complex sine = -kImaginaryUnit * std::sin(angle / 2);
  return Gate("RX", Matrix(2, 2, {cosine, sine, sine, cosine}), {angle});
}

Gate Gate::RotationY(double angle) {
  const double cosine = std::cos(angle / 2);
  const double sine = std::sin(angle / 2);
  return Gate("RY", Matrix(2, 2, {cosine, -sine, sine, cosine}), {angle});
}

Gate Gate::RotationZ(double angle) {
  return Gate("RZ",
              Matrix::Diagonal({std::polar(1.0, -angle / 2),
                                std::polar(1.0, angle / 2)}),
              {angle});
}

Gate Gate::Phase(double angle) {
  return Gate("P", Matrix::Diagonal({1, std::polar(1.0, angle)}), {angle});
}

Gate Gate::U(double theta, double phi, double lambda) {
  const double cosine = std::cos(theta / 2);
  const double sine = std::sin(theta / 2);
  return Gate("U",
              Matrix(2, 2,
                     {cosine, -std::polar(1.0, lambda) * sine,
                      std::polar(1.0, phi) * sine,
                      std::polar(1.0, phi + lambda) * cosine}),
              {theta, phi, lambda});
}

// -------------------------------------------------- Multi-qubit gates

Gate Gate::CNOT() {
  Gate gate = Controlled(PauliX());
  gate.name_ = "CNOT";
  return gate;
}

Gate Gate::CY() { return Controlled(PauliY()); }

Gate Gate::CZ() { return Controlled(PauliZ()); }

Gate Gate::ControlledPhase(double angle) { return Controlled(Phase(angle)); }

Gate Gate::Swap() {
  return Gate("SWAP", Matrix(4, 4, {1, 0, 0, 0,  //
                                    0, 0, 1, 0,  //
                                    0, 1, 0, 0,  //
                                    0, 0, 0, 1}));
}

Gate Gate::RotationZZ(double angle) {
  const Complex same = std::polar(1.0, -angle / 2);      // |00>, |11>
  const Complex different = std::polar(1.0, angle / 2);  // |01>, |10>
  return Gate("RZZ", Matrix::Diagonal({same, different, different, same}),
              {angle});
}

Gate Gate::ISwap() {
  const Complex i = kImaginaryUnit;
  return Gate("ISWAP", Matrix(4, 4, {1, 0, 0, 0,  //
                                     0, 0, i, 0,  //
                                     0, i, 0, 0,  //
                                     0, 0, 0, 1}));
}

Gate Gate::Toffoli() {
  Gate gate = Controlled(PauliX(), 2);
  gate.name_ = "TOFFOLI";
  return gate;
}

Gate Gate::Fredkin() {
  Gate gate = Controlled(Swap());
  gate.name_ = "FREDKIN";
  return gate;
}

Gate Gate::Controlled(const Gate& target, int number_of_controls) {
  QUANTUM_CHECK(number_of_controls >= 1, "Need at least one control qubit");
  // Block-diagonal: identity everywhere except the final block, which is
  // reached only when every control bit (the leading bits) is 1.
  const std::size_t target_dimension = target.matrix_.rows();
  const std::size_t dimension =
      target_dimension << static_cast<std::size_t>(number_of_controls);
  Matrix matrix = Matrix::Identity(dimension);
  const std::size_t offset = dimension - target_dimension;
  for (std::size_t row = 0; row < target_dimension; ++row) {
    for (std::size_t column = 0; column < target_dimension; ++column) {
      matrix(offset + row, offset + column) = target.matrix_(row, column);
    }
  }
  return Gate(std::string(static_cast<std::size_t>(number_of_controls), 'C') +
                  target.name_,
              std::move(matrix), target.parameters_,
              target.number_of_controls_ + number_of_controls,
              target.target_name_);
}

Gate Gate::Custom(const std::string& name, const Matrix& unitary) {
  return Gate(name, unitary);
}

Gate Gate::Evolution(const Observable& hamiltonian, double time) {
  // e^{-iHt} = sum over eigenspaces of e^{-i λ t} P_λ.
  const std::size_t dimension = hamiltonian.matrix().rows();
  Matrix unitary(dimension, dimension);
  for (const Eigenspace& eigenspace : hamiltonian.eigenspaces()) {
    unitary = unitary + eigenspace.projector *
                            std::polar(1.0, -eigenspace.eigenvalue * time);
  }
  return Gate("Evolve[" + hamiltonian.name() + "]", std::move(unitary),
              {time});
}

namespace {

// One row of the name lookup table used by Gate::FromName().
struct GateEntry {
  const char* name;
  const char* alias;  // Alternative spelling, or nullptr.
  std::size_t parameter_count;
  Gate (*factory)(const std::vector<double>& parameters);
};

// Every gate reachable by name. Captureless lambdas convert to function
// pointers, so the table is a constant with no static initialization cost.
constexpr GateEntry kGateTable[] = {
    {"I", "ID", 0, [](const std::vector<double>&) { return Gate::Identity(); }},
    {"H", nullptr, 0,
     [](const std::vector<double>&) { return Gate::Hadamard(); }},
    {"X", nullptr, 0,
     [](const std::vector<double>&) { return Gate::PauliX(); }},
    {"Y", nullptr, 0,
     [](const std::vector<double>&) { return Gate::PauliY(); }},
    {"Z", nullptr, 0,
     [](const std::vector<double>&) { return Gate::PauliZ(); }},
    {"S", nullptr, 0, [](const std::vector<double>&) { return Gate::S(); }},
    {"SDG", "SDAGGER", 0,
     [](const std::vector<double>&) { return Gate::SDagger(); }},
    {"T", nullptr, 0, [](const std::vector<double>&) { return Gate::T(); }},
    {"TDG", "TDAGGER", 0,
     [](const std::vector<double>&) { return Gate::TDagger(); }},
    {"SX", "SQRTX", 0,
     [](const std::vector<double>&) { return Gate::SqrtX(); }},
    {"RX", nullptr, 1,
     [](const std::vector<double>& angles) {
       return Gate::RotationX(angles[0]);
     }},
    {"RY", nullptr, 1,
     [](const std::vector<double>& angles) {
       return Gate::RotationY(angles[0]);
     }},
    {"RZ", nullptr, 1,
     [](const std::vector<double>& angles) {
       return Gate::RotationZ(angles[0]);
     }},
    {"P", "PHASE", 1,
     [](const std::vector<double>& angles) { return Gate::Phase(angles[0]); }},
    {"U", "U3", 3,
     [](const std::vector<double>& angles) {
       return Gate::U(angles[0], angles[1], angles[2]);
     }},
    {"CNOT", "CX", 0, [](const std::vector<double>&) { return Gate::CNOT(); }},
    {"CY", nullptr, 0, [](const std::vector<double>&) { return Gate::CY(); }},
    {"CZ", nullptr, 0, [](const std::vector<double>&) { return Gate::CZ(); }},
    {"CH", nullptr, 0,
     [](const std::vector<double>&) {
       return Gate::Controlled(Gate::Hadamard());
     }},
    {"CP", "CPHASE", 1,
     [](const std::vector<double>& angles) {
       return Gate::ControlledPhase(angles[0]);
     }},
    {"CRX", nullptr, 1,
     [](const std::vector<double>& angles) {
       return Gate::Controlled(Gate::RotationX(angles[0]));
     }},
    {"CRY", nullptr, 1,
     [](const std::vector<double>& angles) {
       return Gate::Controlled(Gate::RotationY(angles[0]));
     }},
    {"CRZ", nullptr, 1,
     [](const std::vector<double>& angles) {
       return Gate::Controlled(Gate::RotationZ(angles[0]));
     }},
    {"SWAP", nullptr, 0,
     [](const std::vector<double>&) { return Gate::Swap(); }},
    {"ISWAP", nullptr, 0,
     [](const std::vector<double>&) { return Gate::ISwap(); }},
    {"RZZ", nullptr, 1,
     [](const std::vector<double>& angles) {
       return Gate::RotationZZ(angles[0]);
     }},
    {"CCX", "TOFFOLI", 0,
     [](const std::vector<double>&) { return Gate::Toffoli(); }},
    {"CCZ", nullptr, 0,
     [](const std::vector<double>&) {
       return Gate::Controlled(Gate::PauliZ(), 2);
     }},
    {"CSWAP", "FREDKIN", 0,
     [](const std::vector<double>&) { return Gate::Fredkin(); }},
};

}  // namespace

Gate Gate::FromName(const std::string& name,
                    const std::vector<double>& parameters) {
  const std::string key = ToUpper(name);
  for (const GateEntry& entry : kGateTable) {
    const bool matches =
        key == entry.name || (entry.alias != nullptr && key == entry.alias);
    if (!matches) continue;
    CheckParameterCount(key, parameters, entry.parameter_count);
    return entry.factory(parameters);
  }
  CheckFailed(__FILE__, __LINE__, "known gate name",
              "Unknown gate \"" + name + "\". Available gates:\n" +
                  AvailableGateNames());
}

std::string Gate::AvailableGateNames() {
  std::string text;
  for (const GateEntry& entry : kGateTable) {
    text += "  " + std::string(entry.name);
    if (entry.alias != nullptr) text += "/" + std::string(entry.alias);
    if (entry.parameter_count > 0) {
      text += " (" + std::to_string(entry.parameter_count) + " angle" +
              (entry.parameter_count > 1 ? "s" : "") + ")";
    }
    text += "\n";
  }
  return text;
}

// ------------------------------------------------------ Gate methods

Gate Gate::Adjoint() const {
  Gate adjoint = *this;
  adjoint.matrix_ = matrix_.Adjoint();
  // Parameterized rotations invert by negating their angles.
  if (!parameters_.empty() && name_ != "U") {
    for (double& parameter : adjoint.parameters_) parameter = -parameter;
  } else {
    adjoint.name_ += "†";
    adjoint.target_name_ += "†";
  }
  return adjoint;
}

std::string Gate::Label() const {
  std::string label = name_;
  if (!parameters_.empty()) {
    label += "(";
    for (std::size_t i = 0; i < parameters_.size(); ++i) {
      if (i > 0) label += ", ";
      label += FormatAngle(parameters_[i]);
    }
    label += ")";
  }
  return label;
}

std::string Gate::TargetLabel() const {
  Gate target_only = *this;
  target_only.name_ = target_name_;
  return target_only.Label();
}

std::unique_ptr<Operation> Gate::Clone() const {
  return std::make_unique<Gate>(*this);
}

}  // namespace quantum
