#include "app/exporters.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "simulator_backend/gates.h"
#include "simulator_backend/observable.h"

namespace neqsim {

namespace {

using quantum::Gate;
using quantum::Operation;
using quantum::OperationKind;

// OpenQASM / .nqs names of the engine's uncontrolled gates.
const std::map<std::string, std::string>& BaseNames() {
  static const std::map<std::string, std::string> names = {
      {"I", "id"},     {"H", "h"},       {"X", "x"},     {"Y", "y"},
      {"Z", "z"},      {"S", "s"},       {"S†", "sdg"},  {"T", "t"},
      {"T†", "tdg"},   {"√X", "sx"},     {"RX", "rx"},   {"RY", "ry"},
      {"RZ", "rz"},    {"P", "p"},       {"U", "U"},     {"SWAP", "swap"},
      {"RZZ", "rzz"},  {"ISWAP", "iswap"}};
  return names;
}

// Standard names of singly-controlled gates.
const std::map<std::string, std::string>& ControlledNames() {
  static const std::map<std::string, std::string> names = {
      {"x", "cx"},   {"y", "cy"},   {"z", "cz"},   {"h", "ch"},
      {"p", "cp"},   {"rx", "crx"}, {"ry", "cry"}, {"rz", "crz"},
      {"swap", "cswap"}};
  return names;
}

std::string Number(double value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.17g", value);
  return buffer;
}

std::string Qubit(int index) { return "q[" + std::to_string(index) + "]"; }

// "name(args) q[a], q[b]" for a library gate, or empty if the gate is not
// a library gate (a matrix-defined one).
std::string LibraryCall(const Gate& gate, const std::vector<int>& qubits,
                        bool qasm, std::set<std::string>* needed) {
  const int controls = gate.number_of_controls();
  std::string base = controls > 0 ? gate.target_name() : gate.name();
  bool inverse = false;
  if (!BaseNames().count(base) && base.size() > 2 &&
      base.compare(base.size() - 3, 3, "†") == 0) {
    base = base.substr(0, base.size() - 3);  // "U†" -> inv @ U
    inverse = true;
  }
  const auto found = BaseNames().find(base);
  if (found == BaseNames().end()) return "";
  std::string name = found->second;
  if (name == "rzz" || name == "iswap") needed->insert(name);
  std::string prefix;
  if (controls == 1 && ControlledNames().count(name)) {
    name = ControlledNames().at(name);
  } else if (controls == 2 && name == "x") {
    name = "ccx";
  } else if (controls > 0) {
    prefix = controls == 1 ? "ctrl @ "
                           : "ctrl(" + std::to_string(controls) + ") @ ";
  }
  if (inverse) prefix = "inv @ " + prefix;
  std::string call = prefix + name;
  if (!gate.parameters().empty()) {
    call += "(";
    for (std::size_t i = 0; i < gate.parameters().size(); ++i) {
      call += (i > 0 ? ", " : "") + Number(gate.parameters()[i]);
    }
    call += ")";
  }
  call += " ";
  for (std::size_t i = 0; i < qubits.size(); ++i) {
    call += (i > 0 ? ", " : "") + Qubit(qubits[i]);
  }
  (void)qasm;
  return call + ";";
}

// Preparation gates for each named initial label, or an error for random.
std::vector<std::string> InitialKet(const BuiltExperiment& built) {
  std::vector<std::string> ket;
  for (const std::string& label : built.simulator->initial_state_labels()) {
    if (label == "|0⟩") {
      ket.push_back("0");
    } else if (label == "|1⟩") {
      ket.push_back("1");
    } else if (label == "|+⟩") {
      ket.push_back("+");
    } else if (label == "|−⟩") {
      ket.push_back("-");
    } else {
      ket.push_back("?");
    }
  }
  return ket;
}

}  // namespace

std::string ExportOpenQasm3(const BuiltExperiment& built) {
  const quantum::QuantumSimulator& simulator = *built.simulator;
  const int n = simulator.number_of_qubits();
  std::ostringstream body;
  std::set<std::string> needed;
  int bits = 0;

  // OpenQASM starts in |0...0>: prepare the initial state with gates.
  const std::vector<std::string> ket = InitialKet(built);
  for (int qubit = 0; qubit < n; ++qubit) {
    const std::string& state = ket[static_cast<std::size_t>(qubit)];
    if (state == "?") {
      throw std::runtime_error(
          "A random or entangled initial state cannot be written as "
          "OpenQASM; start from |0>, |1>, |+> or |->");
    }
    if (state == "1" || state == "-") body << "x " << Qubit(qubit) << ";\n";
    if (state == "+" || state == "-") body << "h " << Qubit(qubit) << ";\n";
  }

  for (const auto& operation : simulator.operations()) {
    switch (operation->kind()) {
      case OperationKind::kGate: {
        const Gate& gate = static_cast<const Gate&>(*operation);
        const std::string call =
            LibraryCall(gate, operation->qubits(), true, &needed);
        if (call.empty()) {
          throw std::runtime_error(
              "Gate '" + gate.name() +
              "' is defined by a matrix, which OpenQASM cannot express");
        }
        body << call << "\n";
        break;
      }
      case OperationKind::kMeasurement:
        for (int qubit : operation->qubits()) {
          body << "c[" << bits++ << "] = measure " << Qubit(qubit) << ";\n";
        }
        break;
      case OperationKind::kExpectationValue:
        body << "// expectation value " << operation->Label() << " on q"
             << operation->qubits().front() << "... (not in OpenQASM)\n";
        break;
    }
    if (operation->pause_after()) body << "// pause\n";
  }
  for (int qubit : built.final_measure_qubits) {
    body << "c[" << bits++ << "] = measure " << Qubit(qubit) << ";\n";
  }

  std::ostringstream text;
  text << "OPENQASM 3.0;\ninclude \"stdgates.inc\";\n";
  if (needed.count("rzz")) {
    text << "gate rzz(theta) a, b { cx a, b; rz(theta) b; cx a, b; }\n";
  }
  if (needed.count("iswap")) {
    text << "gate iswap a, b { s a; s b; h a; cx a, b; cx b, a; h b; }\n";
  }
  text << "qubit[" << n << "] q;\n";
  if (bits > 0) text << "bit[" << bits << "] c;\n";
  text << body.str();
  return text.str();
}

std::string ExportNeqsim(const BuiltExperiment& built) {
  const quantum::QuantumSimulator& simulator = *built.simulator;
  const int n = simulator.number_of_qubits();
  std::ostringstream text;
  text << "neqsim 1\n";
  const std::vector<std::string> ket = InitialKet(built);
  bool random = false;
  std::string ket_text;
  for (const std::string& state : ket) {
    if (state == "?") random = true;
    ket_text += state;
  }
  text << "qubits " << n << " init " << (random ? "random" : "|" + ket_text + ">")
       << "\n\n";

  // Matrix-defined gates become unitary definitions (one per distinct
  // name and matrix).
  std::map<std::string, std::string> unitary_names;  // name -> written name
  std::ostringstream definitions;
  std::ostringstream circuit;
  std::set<std::string> needed;
  std::size_t pause_index = 0;
  for (const auto& operation : simulator.operations()) {
    switch (operation->kind()) {
      case OperationKind::kGate: {
        const Gate& gate = static_cast<const Gate&>(*operation);
        std::string call = LibraryCall(gate, operation->qubits(), false, &needed);
        if (call.empty()) {
          std::string key = gate.name() + gate.matrix().ToString();
          if (!unitary_names.count(key)) {
            std::string name = "u_";
            for (char character : gate.name()) {
              name += std::isalnum(static_cast<unsigned char>(character))
                          ? character
                          : '_';
            }
            name += "_" + std::to_string(unitary_names.size() + 1);
            unitary_names[key] = name;
            definitions << "unitary " << name << " = [";
            const quantum::Matrix& matrix = gate.matrix();
            for (std::size_t row = 0; row < matrix.rows(); ++row) {
              definitions << (row > 0 ? ",\n  [" : "[");
              for (std::size_t column = 0; column < matrix.columns();
                   ++column) {
                const quantum::Complex value = matrix(row, column);
                definitions << (column > 0 ? ", " : "") << Number(value.real());
                if (value.imag() != 0.0) {
                  definitions << (value.imag() < 0 ? " - " : " + ")
                              << Number(std::abs(value.imag())) << "im";
                }
              }
              definitions << "]";
            }
            definitions << "]\n";
          }
          call = unitary_names[key] + " ";
          for (std::size_t i = 0; i < operation->qubits().size(); ++i) {
            call += (i > 0 ? ", " : "") + Qubit(operation->qubits()[i]);
          }
        } else if (call.back() == ';') {
          call.pop_back();
        }
        circuit << "  " << call << "\n";
        break;
      }
      case OperationKind::kMeasurement: {
        circuit << "  measure ";
        for (std::size_t i = 0; i < operation->qubits().size(); ++i) {
          circuit << (i > 0 ? ", " : "") << Qubit(operation->qubits()[i]);
        }
        circuit << "\n";
        break;
      }
      case OperationKind::kExpectationValue: {
        const auto& expectation =
            static_cast<const quantum::ExpectationValue&>(*operation);
        const std::string& paulis = expectation.observable().name();
        circuit << "  expect";
        for (std::size_t i = 0; i < operation->qubits().size(); ++i) {
          circuit << " " << paulis[i] << operation->qubits()[i];
        }
        circuit << "\n";
        break;
      }
    }
    if (operation->pause_after()) {
      const std::string label = pause_index < built.pause_labels.size()
                                    ? built.pause_labels[pause_index]
                                    : "";
      ++pause_index;
      circuit << "  pause \"" << label << "\"\n";
    }
  }
  text << definitions.str();
  if (!definitions.str().empty()) text << "\n";
  text << "circuit {\n" << circuit.str() << "}\n";
  if (!built.final_measure_qubits.empty()) {
    text << "\nmeasure ";
    for (std::size_t i = 0; i < built.final_measure_qubits.size(); ++i) {
      text << (i > 0 ? ", " : "") << Qubit(built.final_measure_qubits[i]);
    }
    text << " shots " << built.shots << "\n";
  }
  for (const auto& [label, sum] : built.observables) {
    text << "observe " << sum.ToString() << "\n";
  }
  if (built.seed) text << "run { seed = " << *built.seed << " }\n";
  return text.str();
}

}  // namespace neqsim
