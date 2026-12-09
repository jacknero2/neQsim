#include "app/builder.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <numbers>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "app/platform.h"
#include "simulator_backend/common.h"
#include "simulator_backend/converter.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/observable.h"

namespace neqsim {

namespace {

using quantum::Gate;
using quantum::IsingProblem;
using quantum::Matrix;
using quantum::QuantumSimulator;

constexpr std::size_t kMaximumSweepPoints = 100000;
constexpr int kMaximumLoopIterations = 1000000;
constexpr int kMaximumExpectQubits = 8;
constexpr int kMaximumCustomGateQubits = 10;
constexpr int kDefaultShots = 1000;

std::string Lowercase(std::string text) {
  for (char& character : text) {
    character =
        static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
  }
  return text;
}

// Values start, start + step, ... up to end inclusive.
std::vector<double> RangeValues(double start, double step, double end,
                                SourceLocation location) {
  if (step == 0.0) throw ParseError("A range step cannot be 0", location);
  if ((end - start) / step < -1e-9) {
    throw ParseError("This range is empty: it never reaches its end",
                     location);
  }
  const double count = std::floor((end - start) / step + 1e-9) + 1;
  if (count > static_cast<double>(kMaximumLoopIterations)) {
    throw ParseError("This range has more than " +
                         std::to_string(kMaximumLoopIterations) + " values",
                     location);
  }
  std::vector<double> values;
  for (long long k = 0; k < static_cast<long long>(count); ++k) {
    values.push_back(start + static_cast<double>(k) * step);
  }
  return values;
}

// A qubit register's place in the simulator.
struct RegisterInfo {
  int offset = 0;
  int size = 0;
};

class Builder {
 public:
  Builder(const Experiment& experiment, const SweepPoint& point,
          const BuildOptions& options)
      : experiment_(experiment), point_(point), options_(options) {}

  BuiltExperiment Run() {
    for (const auto& [name, value] : point_) globals_.Set(name, value);
    for (const auto& [name, expression] : experiment_.constants) {
      globals_.Set(name, expression.Evaluate(globals_));
    }
    built_.sweep_point = point_;
    built_.report = experiment_.report;
    ApplyRunSettings();
    built_.simulator =
        built_.seed ? std::make_unique<QuantumSimulator>(*built_.seed)
                    : std::make_unique<QuantumSimulator>();
    if (!built_.seed) built_.seed = built_.simulator->seed();
    if (experiment_.settings.fusion) {
      const long long fusion =
          experiment_.settings.fusion->EvaluateInteger(globals_);
      quantum::ConverterOptions converter;
      converter.fuse_gates = fusion > 0;
      if (fusion > 0) converter.maximum_fused_qubits = static_cast<int>(fusion);
      built_.simulator->set_converter_options(converter);
    }
    if (experiment_.problem.kind != ProblemSpec::Kind::kNone) BuildProblem();
    DeclareRegisters();
    for (const ProgramPart& part : experiment_.program) {
      if (part.is_anneal) {
        AddAnneal(part.anneal);
      } else {
        for (const Statement& statement : part.statements) {
          AddStatement(statement, globals_, nullptr);
        }
      }
    }
    BuildObservables();
    BuildFinalMeasure();
    return std::move(built_);
  }

 private:
  // --------------------------------------------------------- Settings

  void ApplyRunSettings() {
    const RunSettingsSpec& settings = experiment_.settings;
    if (options_.seed_override) {
      built_.seed = options_.seed_override;
    } else if (settings.seed) {
      const long long seed = settings.seed->EvaluateInteger(globals_);
      if (seed < 0) {
        throw ParseError("The seed must be 0 or more",
                         settings.seed->location());
      }
      built_.seed = static_cast<std::uint64_t>(seed);
    }
    if (settings.threads) {
      const long long threads = settings.threads->EvaluateInteger(globals_);
      if (threads < 1) {
        throw ParseError("threads must be at least 1 (or auto)",
                         settings.threads->location());
      }
      built_.threads = static_cast<int>(threads);
    }
    built_.backend = settings.backend;
    if (options_.threads_override) built_.threads = *options_.threads_override;
    if (options_.backend_override) built_.backend = *options_.backend_override;
  }

  // -------------------------------------------------------- Registers

  void DeclareRegisters() {
    QuantumSimulator& simulator = *built_.simulator;
    std::vector<RegisterSpec> registers = experiment_.registers;
    if (registers.empty()) {
      if (!built_.problem) {
        throw ParseError(
            "Declare the qubits first, e.g. 'qubits 3', or define a problem "
            "to anneal",
            SourceLocation{1, 1});
      }
      RegisterSpec automatic;
      automatic.name = "q";
      automatic.size =
          Expression::Number(built_.problem->number_of_spins(), {1, 1});
      registers.push_back(automatic);
    }
    int total = 0;
    for (const RegisterSpec& register_spec : registers) {
      const long long size = register_spec.size.EvaluateInteger(globals_);
      if (size < 1 || size > quantum::kMaximumNumberOfQubits) {
        throw ParseError("A register needs 1 to " +
                             std::to_string(quantum::kMaximumNumberOfQubits) +
                             " qubits",
                         register_spec.location);
      }
      if (registers_.count(register_spec.name)) {
        throw ParseError("Register '" + register_spec.name +
                             "' is declared twice",
                         register_spec.location);
      }
      registers_[register_spec.name] = {total, static_cast<int>(size)};
      built_.registers.emplace_back(register_spec.name,
                                    static_cast<int>(size));
      total += static_cast<int>(size);
    }
    if (total > quantum::kMaximumNumberOfQubits) {
      throw ParseError("The registers hold " + std::to_string(total) +
                           " qubits; the limit is " +
                           std::to_string(quantum::kMaximumNumberOfQubits),
                       registers.front().location);
    }
    number_of_qubits_ = total;
    // Refuse before allocating a state that cannot fit: the run itself
    // holds about 2.5 state vectors (see EstimateCost).
    const std::uint64_t state_bytes =
        sizeof(quantum::Complex) * (std::uint64_t{1} << total);
    const std::uint64_t available = AvailableMemoryBytes();
    if (available > 0 && state_bytes > available) {
      throw ParseError("A " + std::to_string(total) + "-qubit state needs " +
                           FormatBytes(state_bytes) + " but only " +
                           FormatBytes(available) + " of memory is free",
                       registers.front().location);
    }

    std::string initial = experiment_.initial_ket;
    if (initial.empty()) {
      initial = experiment_.registers.empty() ? "plus" : "zero";
    }
    try {
      if (initial == "zero" || initial == "one" || initial == "plus" ||
          initial == "minus" || initial == "random") {
        const quantum::InitialState state =
            initial == "zero"    ? quantum::InitialState::kZero
            : initial == "one"   ? quantum::InitialState::kOne
            : initial == "plus"  ? quantum::InitialState::kPlus
            : initial == "minus" ? quantum::InitialState::kMinus
                                 : quantum::InitialState::kRandom;
        simulator.AddQubits(total, state);
      } else {
        if (static_cast<int>(initial.size()) != total) {
          throw ParseError("The initial state |" + initial + "> has " +
                               std::to_string(initial.size()) +
                               " qubits but the register has " +
                               std::to_string(total),
                           experiment_.initial_location);
        }
        for (char character : initial) {
          simulator.AddQubit(character == '0'   ? quantum::Qubit::Zero()
                             : character == '1' ? quantum::Qubit::One()
                             : character == '+' ? quantum::Qubit::Plus()
                                                : quantum::Qubit::Minus());
        }
      }
    } catch (const quantum::Error& error) {
      throw ParseError(error.message(), experiment_.initial_location);
    }
  }

  // Register qubit for `reference`; whole-register references are
  // expanded by the caller.
  int ResolveQubit(const QubitReference& reference,
                   const Environment& environment,
                   const std::map<std::string, int>* local_qubits) {
    if (local_qubits != nullptr) {
      const auto local = local_qubits->find(reference.register_name);
      if (local != local_qubits->end()) {
        if (reference.index) {
          throw ParseError("Qubit '" + reference.register_name +
                               "' of a gate definition cannot be indexed",
                           reference.location);
        }
        return local->second;
      }
    }
    const auto found = registers_.find(reference.register_name);
    if (found == registers_.end()) {
      throw ParseError("Unknown register '" + reference.register_name +
                           "' (the register is q, as in q[0])",
                       reference.location);
    }
    if (!reference.index) {
      throw ParseError("Expected one qubit, e.g. " + reference.register_name +
                           "[0]",
                       reference.location);
    }
    const long long index = reference.index->EvaluateInteger(environment);
    if (index < 0 || index >= found->second.size) {
      throw ParseError("Qubit " + reference.register_name + "[" +
                           std::to_string(index) + "] is out of range: " +
                           reference.register_name + " has " +
                           std::to_string(found->second.size) + " qubit" +
                           (found->second.size == 1 ? "" : "s"),
                       reference.location);
    }
    return found->second.offset + static_cast<int>(index);
  }

  // Qubit lists for one statement, broadcasting whole registers the way
  // OpenQASM does: `h q` is h on every qubit, `cx a, b` pairs registers.
  std::vector<std::vector<int>> ResolveQubitLists(
      const std::vector<QubitReference>& references,
      const Environment& environment,
      const std::map<std::string, int>* local_qubits,
      SourceLocation location) {
    int broadcast = -1;
    for (const QubitReference& reference : references) {
      const bool is_local = local_qubits != nullptr &&
                            local_qubits->count(reference.register_name);
      if (reference.index || is_local) continue;
      const auto found = registers_.find(reference.register_name);
      if (found == registers_.end()) {
        throw ParseError("Unknown register '" + reference.register_name + "'",
                         reference.location);
      }
      if (broadcast >= 0 && broadcast != found->second.size) {
        throw ParseError("Registers of different sizes cannot be paired",
                         location);
      }
      broadcast = found->second.size;
    }
    std::vector<std::vector<int>> lists;
    const int repetitions = broadcast < 0 ? 1 : broadcast;
    for (int r = 0; r < repetitions; ++r) {
      std::vector<int> qubits;
      for (const QubitReference& reference : references) {
        const bool is_local = local_qubits != nullptr &&
                              local_qubits->count(reference.register_name);
        if (!reference.index && !is_local) {
          qubits.push_back(registers_[reference.register_name].offset + r);
        } else {
          qubits.push_back(ResolveQubit(reference, environment, local_qubits));
        }
      }
      lists.push_back(std::move(qubits));
    }
    return lists;
  }

  // ------------------------------------------------------------- Gates

  // The gate a call names, with its arguments and modifiers applied.
  Gate ResolveGate(const Statement& statement,
                   const Environment& environment) {
    std::vector<double> arguments;
    for (const Expression& argument : statement.arguments) {
      arguments.push_back(argument.EvaluateReal(environment));
    }
    Gate gate = ResolveBaseGate(statement, arguments, environment);
    try {
      if (statement.inverse) gate = gate.Adjoint();
      if (statement.control_count > 0) {
        gate = Gate::Controlled(gate, statement.control_count);
      }
    } catch (const quantum::Error& error) {
      throw ParseError(error.message(), statement.location);
    }
    return gate;
  }

  Gate ResolveBaseGate(const Statement& statement,
                       const std::vector<double>& arguments,
                       const Environment& environment) {
    // User definitions first: they may shadow built-in names.
    const auto unitary = experiment_.unitaries.find(statement.name);
    if (unitary != experiment_.unitaries.end()) {
      if (!arguments.empty()) {
        throw ParseError("Unitary '" + statement.name +
                             "' takes no arguments",
                         statement.location);
      }
      return BuildUnitary(unitary->second, environment);
    }
    const auto definition = experiment_.gates.find(statement.name);
    if (definition != experiment_.gates.end()) {
      return BuildCompositeGate(definition->second, arguments,
                                statement.location);
    }
    std::string name = Lowercase(statement.name);
    std::vector<double> values = arguments;
    // OpenQASM 2 names.
    if (name == "u1") name = "p";
    if (name == "u3") name = "u";
    if (name == "cu1") name = "cp";
    if (name == "u2") {
      if (values.size() != 2) {
        throw ParseError("u2 takes 2 angles (φ, λ)", statement.location);
      }
      name = "u";
      values.insert(values.begin(), std::numbers::pi / 2);
    }
    try {
      return Gate::FromName(name, values);
    } catch (const quantum::Error& error) {
      if (error.message().find("Unknown gate") != std::string::npos) {
        throw ParseError("Unknown gate '" + statement.name +
                             "'. Built-in gates: " + GateList(),
                         statement.location);
      }
      throw ParseError(error.message(), statement.location);
    }
  }

  static std::string GateList() {
    std::string list;
    for (const std::string& name : GateNames()) {
      list += (list.empty() ? "" : ", ") + name;
    }
    return list;
  }

  Gate BuildUnitary(const UnitaryDefinition& definition,
                    const Environment& environment) {
    const std::size_t rows = definition.rows.size();
    for (const auto& row : definition.rows) {
      if (row.size() != rows) {
        throw ParseError("Unitary '" + definition.name +
                             "' must be square: every row needs " +
                             std::to_string(rows) + " entries",
                         definition.location);
      }
    }
    if (!quantum::IsPowerOfTwo(rows) || rows < 2) {
      throw ParseError("Unitary '" + definition.name +
                           "' must be 2x2, 4x4, 8x8, ... (got " +
                           std::to_string(rows) + "x" + std::to_string(rows) +
                           ")",
                       definition.location);
    }
    Matrix matrix(rows, rows);
    for (std::size_t i = 0; i < rows; ++i) {
      for (std::size_t j = 0; j < rows; ++j) {
        matrix(i, j) = definition.rows[i][j].Evaluate(environment);
      }
    }
    try {
      return Gate::Custom(definition.name, matrix);
    } catch (const quantum::Error& error) {
      throw ParseError("Unitary '" + definition.name +
                           "' is not unitary: " + error.message(),
                       definition.location);
    }
  }

  // A `gate` definition, multiplied out into one matrix so it shows as a
  // single box and fuses like any gate.
  Gate BuildCompositeGate(const GateDefinition& definition,
                          const std::vector<double>& arguments,
                          SourceLocation location) {
    if (arguments.size() != definition.parameters.size()) {
      throw ParseError("Gate '" + definition.name + "' takes " +
                           std::to_string(definition.parameters.size()) +
                           " argument" +
                           (definition.parameters.size() == 1 ? "" : "s") +
                           ", got " + std::to_string(arguments.size()),
                       location);
    }
    const int size = static_cast<int>(definition.qubit_names.size());
    if (size > kMaximumCustomGateQubits) {
      throw ParseError("Gate definitions act on at most " +
                           std::to_string(kMaximumCustomGateQubits) +
                           " qubits",
                       definition.location);
    }
    if (++definition_depth_ > 32) {
      throw ParseError("Gate '" + definition.name +
                           "' refers to itself (directly or indirectly)",
                       definition.location);
    }
    Environment scope(&globals_);
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      scope.Set(definition.parameters[i], arguments[i]);
    }
    std::map<std::string, int> local_qubits;
    std::vector<int> block;
    for (int i = 0; i < size; ++i) {
      local_qubits[definition.qubit_names[static_cast<std::size_t>(i)]] = i;
      block.push_back(i);
    }
    Matrix product = Matrix::Identity(std::size_t{1}
                                      << static_cast<std::size_t>(size));
    std::vector<std::pair<Gate, std::vector<int>>> parts;
    for (const Statement& statement : definition.body) {
      CollectGates(statement, scope, local_qubits, &parts);
    }
    for (const auto& [gate, qubits] : parts) {
      product = quantum::Converter::EmbedMatrix(gate.matrix(), qubits, block) *
                product;
    }
    --definition_depth_;
    // Kept for drawing the call expanded (only the outermost definition's
    // parts: nested definitions appear as gates of their own).
    if (definition_depth_ == 0) composite_parts_ = parts;
    std::vector<double> labels(arguments);
    try {
      return Gate(definition.name, product, labels);
    } catch (const quantum::Error& error) {
      throw ParseError(error.message(), definition.location);
    }
  }

  // Gates of a definition body (gate calls and loops only).
  void CollectGates(const Statement& statement, const Environment& environment,
                    const std::map<std::string, int>& local_qubits,
                    std::vector<std::pair<Gate, std::vector<int>>>* parts) {
    switch (statement.kind) {
      case Statement::Kind::kGateCall: {
        const Gate gate = ResolveGate(statement, environment);
        for (const std::vector<int>& qubits :
             ResolveQubitLists(statement.qubits, environment, &local_qubits,
                               statement.location)) {
          CheckGateQubits(gate, qubits, statement);
          parts->emplace_back(gate, qubits);
        }
        return;
      }
      case Statement::Kind::kFor: {
        for (double value : LoopValues(statement, environment)) {
          Environment scope(&environment);
          scope.Set(statement.variable, value);
          for (const Statement& inner : statement.body) {
            CollectGates(inner, scope, local_qubits, parts);
          }
        }
        return;
      }
      case Statement::Kind::kBarrier:
        return;
      default:
        throw ParseError(
            "A gate definition may contain only gates and for loops",
            statement.location);
    }
  }

  void CheckGateQubits(const Gate& gate, const std::vector<int>& qubits,
                       const Statement& statement) {
    if (static_cast<int>(qubits.size()) != gate.number_of_qubits()) {
      throw ParseError("'" + statement.name + "' acts on " +
                           std::to_string(gate.number_of_qubits()) +
                           " qubit" + (gate.number_of_qubits() == 1 ? "" : "s") +
                           " but " + std::to_string(qubits.size()) +
                           (qubits.size() == 1 ? " is" : " are") + " given",
                       statement.location);
    }
    if (std::set<int>(qubits.begin(), qubits.end()).size() != qubits.size()) {
      throw ParseError("'" + statement.name +
                           "' cannot act on the same qubit twice",
                       statement.location);
    }
  }

  std::vector<double> LoopValues(const Statement& statement,
                                 const Environment& environment) {
    return RangeValues(statement.start.EvaluateReal(environment),
                       statement.step.EvaluateReal(environment),
                       statement.end.EvaluateReal(environment),
                       statement.location);
  }

  // -------------------------------------------------------- Statements

  void Record(SourceLocation location, int length, int previous_count) {
    const int now = built_.simulator->number_of_operations();
    for (int i = previous_count; i < now; ++i) {
      built_.origins.push_back({location, length, false, {}});
    }
  }

  void AddStatement(const Statement& statement, const Environment& environment,
                    const std::map<std::string, int>* local_qubits) {
    QuantumSimulator& simulator = *built_.simulator;
    const int before = simulator.number_of_operations();
    std::vector<std::vector<Gate>> pending_parts;  // Per gate added.
    try {
      switch (statement.kind) {
        case Statement::Kind::kGateCall: {
          composite_parts_.clear();
          const Gate gate = ResolveGate(statement, environment);
          const bool expandable = !statement.inverse &&
                                  statement.control_count == 0 &&
                                  !composite_parts_.empty();
          for (const std::vector<int>& qubits :
               ResolveQubitLists(statement.qubits, environment, local_qubits,
                                 statement.location)) {
            CheckGateQubits(gate, qubits, statement);
            simulator.AddGate(gate, qubits);
            std::vector<Gate> parts;
            if (expandable) {
              for (const auto& [part, local] : composite_parts_) {
                std::vector<int> placed;
                for (int index : local) {
                  placed.push_back(qubits[static_cast<std::size_t>(index)]);
                }
                Gate placed_part = part;
                placed_part.set_qubits(std::move(placed));
                parts.push_back(std::move(placed_part));
              }
            }
            pending_parts.push_back(std::move(parts));
          }
          break;
        }
        case Statement::Kind::kPause:
          if (simulator.number_of_operations() == 0) {
            throw ParseError("'pause' needs an operation before it",
                             statement.location);
          }
          simulator.AddPause();
          built_.pause_labels.push_back(
              statement.label.empty()
                  ? "pause " + std::to_string(built_.pause_labels.size() + 1)
                  : statement.label);
          break;
        case Statement::Kind::kMeasure: {
          std::vector<int> qubits;
          for (const QubitReference& reference : statement.qubits) {
            if (!reference.index) {
              const RegisterInfo& info = RegisterOf(reference);
              for (int i = 0; i < info.size; ++i) qubits.push_back(info.offset + i);
            } else {
              qubits.push_back(ResolveQubit(reference, environment, nullptr));
            }
          }
          simulator.AddMeasurement(qubits);
          break;
        }
        case Statement::Kind::kExpect:
          AddExpect(statement, environment);
          break;
        case Statement::Kind::kFor: {
          const bool outermost = loop_depth_ == 0;
          LoopInfo loop;
          loop.location = statement.location;
          loop.variable = statement.variable;
          ++loop_depth_;
          for (double value : LoopValues(statement, environment)) {
            const int first = simulator.number_of_operations();
            Environment scope(&environment);
            scope.Set(statement.variable, value);
            for (const Statement& inner : statement.body) {
              AddStatement(inner, scope, local_qubits);
            }
            loop.values.push_back(value);
            loop.passes.emplace_back(first, simulator.number_of_operations());
          }
          --loop_depth_;
          if (outermost) built_.loops.push_back(std::move(loop));
          return;  // Inner statements recorded their own origins.
        }
        case Statement::Kind::kBarrier:
          break;
      }
    } catch (const quantum::Error& error) {
      throw ParseError(error.message(), statement.location);
    }
    Record(statement.location, statement.length, before);
    for (std::size_t i = 0; i < pending_parts.size(); ++i) {
      built_.origins[static_cast<std::size_t>(before) + i].parts =
          std::move(pending_parts[i]);
    }
  }

  const RegisterInfo& RegisterOf(const QubitReference& reference) {
    const auto found = registers_.find(reference.register_name);
    if (found == registers_.end()) {
      throw ParseError("Unknown register '" + reference.register_name + "'",
                       reference.location);
    }
    return found->second;
  }

  void AddExpect(const Statement& statement, const Environment& environment) {
    ExpectGroup group;
    group.location = statement.location;
    group.label = statement.observable.label;
    std::string text;
    for (const PauliTermSpec& term : statement.observable.terms) {
      const double coefficient = term.coefficient.EvaluateReal(environment);
      std::string paulis;
      std::vector<int> qubits;
      for (const PauliFactor& factor : term.factors) {
        const long long index = factor.qubit.EvaluateInteger(environment);
        if (index < 0 || index >= number_of_qubits_) {
          throw ParseError("Qubit " + std::to_string(index) +
                               " is out of range (the register has " +
                               std::to_string(number_of_qubits_) + ")",
                           term.location);
        }
        paulis += factor.pauli;
        qubits.push_back(static_cast<int>(index));
      }
      std::ostringstream term_text;
      if (!text.empty()) term_text << (coefficient < 0 ? " - " : " + ");
      else if (coefficient < 0) term_text << "-";
      const double magnitude = std::abs(coefficient);
      if (magnitude != 1.0 || paulis.empty()) term_text << magnitude;
      for (std::size_t i = 0; i < paulis.size(); ++i) {
        term_text << (i > 0 || magnitude != 1.0 ? " " : "") << paulis[i]
                  << qubits[i];
      }
      text += term_text.str();
      if (paulis.empty()) {
        group.constant += coefficient;
        continue;
      }
      if (static_cast<int>(paulis.size()) > kMaximumExpectQubits) {
        throw ParseError("An expect term acts on at most " +
                             std::to_string(kMaximumExpectQubits) +
                             " qubits; use 'observe' on the final state for "
                             "larger terms",
                         term.location);
      }
      built_.simulator->AddExpectationValue(
          quantum::Observable::PauliString(paulis), qubits);
      group.parts.emplace_back(next_expectation_index_++, coefficient);
    }
    if (group.label.empty()) group.label = "<" + text + ">";
    built_.expect_groups.push_back(std::move(group));
  }

  // ----------------------------------------------------------- Problem

  void BuildProblem() {
    const ProblemSpec& spec = experiment_.problem;
    // Collected terms, before the spin count is known.
    std::vector<std::pair<int, double>> fields;
    std::vector<std::tuple<int, int, double>> couplings;
    std::vector<std::tuple<int, int, double>> entries;  // QUBO
    std::vector<double> numbers;
    double offset = 0.0;
    int spins = -1;
    long long seed = 1;
    double field_strength = 0.0;
    int highest = -1;

    std::function<void(const std::vector<ProblemEntry>&, const Environment&)>
        visit = [&](const std::vector<ProblemEntry>& list,
                    const Environment& environment) {
          for (const ProblemEntry& entry : list) {
            auto argument = [&](std::size_t i) {
              return entry.arguments[i].EvaluateReal(environment);
            };
            auto index = [&](std::size_t i) {
              const long long value =
                  entry.arguments[i].EvaluateInteger(environment);
              if (value < 0) {
                throw ParseError("Indices must be 0 or more",
                                 entry.arguments[i].location());
              }
              highest = std::max(highest, static_cast<int>(value));
              return static_cast<int>(value);
            };
            auto require = [&](std::size_t low, std::size_t high,
                               const char* usage) {
              if (entry.arguments.size() < low ||
                  entry.arguments.size() > high) {
                throw ParseError(std::string("Usage: ") + usage,
                                 entry.location);
              }
            };
            switch (entry.kind) {
              case ProblemEntry::Kind::kField:
                require(2, 2, "field i, h");
                fields.emplace_back(index(0), argument(1));
                break;
              case ProblemEntry::Kind::kCoupling:
                require(3, 3, "coupling i, j, J");
                couplings.emplace_back(index(0), index(1), argument(2));
                break;
              case ProblemEntry::Kind::kOffset:
                require(1, 1, "offset c");
                offset += argument(0);
                break;
              case ProblemEntry::Kind::kEdge:
                require(2, 3, "edge i, j [, weight]");
                couplings.emplace_back(index(0), index(1),
                                       entry.arguments.size() == 3
                                           ? argument(2)
                                           : 1.0);
                break;
              case ProblemEntry::Kind::kEdgesFile:
                ReadEdgeFile(entry, &couplings, &highest);
                break;
              case ProblemEntry::Kind::kEntry:
                require(3, 3, "entry i, j, value");
                entries.emplace_back(index(0), index(1), argument(2));
                break;
              case ProblemEntry::Kind::kMatrix:
                ReadMatrixFile(entry, &entries, &highest);
                break;
              case ProblemEntry::Kind::kNumbers:
                for (std::size_t i = 0; i < entry.arguments.size(); ++i) {
                  numbers.push_back(argument(i));
                }
                break;
              case ProblemEntry::Kind::kSpins:
                require(1, 1, "spins n");
                spins = static_cast<int>(
                    entry.arguments[0].EvaluateInteger(environment));
                break;
              case ProblemEntry::Kind::kSeed:
                require(1, 1, "seed k");
                seed = entry.arguments[0].EvaluateInteger(environment);
                break;
              case ProblemEntry::Kind::kFields:
                require(1, 1, "fields sigma");
                field_strength = argument(0);
                break;
              case ProblemEntry::Kind::kFor:
                for (double value :
                     RangeValues(entry.start.EvaluateReal(environment),
                                 entry.step.EvaluateReal(environment),
                                 entry.end.EvaluateReal(environment),
                                 entry.location)) {
                  Environment scope(&environment);
                  scope.Set(entry.variable, value);
                  visit(entry.body, scope);
                }
                break;
            }
          }
        };
    visit(spec.entries, globals_);

    try {
      switch (spec.kind) {
        case ProblemSpec::Kind::kIsing:
        case ProblemSpec::Kind::kMaxCut: {
          const int count = spins > 0 ? spins : highest + 1;
          if (count < 1) {
            throw ParseError("This problem has no spins", spec.location);
          }
          if (highest >= count) {
            throw ParseError("Index " + std::to_string(highest) +
                                 " is beyond 'spins " +
                                 std::to_string(count) + "'",
                             spec.location);
          }
          if (spec.kind == ProblemSpec::Kind::kMaxCut) {
            std::vector<quantum::Edge> edges;
            for (const auto& [i, j, weight] : couplings) {
              edges.push_back({i, j, weight});
            }
            built_.problem = IsingProblem::MaxCut(count, edges);
          } else {
            IsingProblem problem(count);
            for (const auto& [i, h] : fields) problem.AddField(i, h);
            for (const auto& [i, j, coupling] : couplings) {
              problem.AddCoupling(i, j, coupling);
            }
            built_.problem = std::move(problem);
          }
          break;
        }
        case ProblemSpec::Kind::kQubo: {
          const int count = spins > 0 ? spins : highest + 1;
          if (count < 1) {
            throw ParseError("This QUBO has no entries", spec.location);
          }
          std::vector<std::vector<double>> matrix(
              static_cast<std::size_t>(count),
              std::vector<double>(static_cast<std::size_t>(count), 0.0));
          for (const auto& [i, j, value] : entries) {
            matrix[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] +=
                value;
          }
          built_.problem = IsingProblem::FromQubo(matrix);
          break;
        }
        case ProblemSpec::Kind::kPartition:
          if (numbers.empty()) {
            throw ParseError("Partition needs 'numbers a, b, c, ...'",
                             spec.location);
          }
          built_.problem = IsingProblem::NumberPartitioning(numbers);
          break;
        case ProblemSpec::Kind::kSpinGlass: {
          if (spins < 1) {
            throw ParseError("A spin glass needs 'spins n'", spec.location);
          }
          std::mt19937_64 generator(static_cast<std::uint64_t>(seed));
          IsingProblem problem = IsingProblem::RandomSpinGlass(spins, generator);
          if (field_strength > 0.0) {
            std::normal_distribution<double> normal(0.0, field_strength);
            for (int i = 0; i < spins; ++i) problem.AddField(i, normal(generator));
          }
          built_.problem = std::move(problem);
          break;
        }
        case ProblemSpec::Kind::kNone:
          break;
      }
      if (built_.problem && offset != 0.0) built_.problem->AddOffset(offset);
    } catch (const quantum::Error& error) {
      throw ParseError(error.message(), spec.location);
    }
  }

  std::string ResolvePath(const std::string& path) const {
    const std::filesystem::path candidate(path);
    if (candidate.is_absolute()) return path;
    return (std::filesystem::path(options_.base_directory) / candidate)
        .string();
  }

  // Lines "i j [weight]"; '#' starts a comment.
  void ReadEdgeFile(const ProblemEntry& entry,
                    std::vector<std::tuple<int, int, double>>* couplings,
                    int* highest) {
    std::ifstream file(ResolvePath(entry.path));
    if (!file) {
      throw ParseError("Cannot open edge file '" + entry.path + "'",
                       entry.location);
    }
    std::string line;
    int line_number = 0;
    while (std::getline(file, line)) {
      ++line_number;
      line = line.substr(0, line.find('#'));
      std::istringstream fields(line);
      int i = 0;
      int j = 0;
      double weight = 1.0;
      if (!(fields >> i)) continue;  // Blank or comment line.
      if (!(fields >> j) || i < 0 || j < 0) {
        throw ParseError("Line " + std::to_string(line_number) + " of '" +
                             entry.path + "' is not 'i j [weight]'",
                         entry.location);
      }
      fields >> weight;
      couplings->emplace_back(i, j, weight);
      *highest = std::max({*highest, i, j});
    }
  }

  // Rows of numbers separated by spaces or commas.
  void ReadMatrixFile(const ProblemEntry& entry,
                      std::vector<std::tuple<int, int, double>>* entries,
                      int* highest) {
    std::ifstream file(ResolvePath(entry.path));
    if (!file) {
      throw ParseError("Cannot open matrix file '" + entry.path + "'",
                       entry.location);
    }
    std::string line;
    int row = 0;
    while (std::getline(file, line)) {
      line = line.substr(0, line.find('#'));
      std::replace(line.begin(), line.end(), ',', ' ');
      std::istringstream values(line);
      double value = 0.0;
      int column = 0;
      while (values >> value) {
        if (value != 0.0) entries->emplace_back(row, column, value);
        *highest = std::max({*highest, row, column});
        ++column;
      }
      if (column > 0) ++row;
    }
  }

  // ------------------------------------------------------------ Anneal

  void AddAnneal(const AnnealSpec& spec) {
    if (!built_.problem) {
      throw ParseError("'anneal' needs a problem block to anneal",
                       spec.location);
    }
    const IsingProblem& problem = *built_.problem;
    if (problem.number_of_spins() > number_of_qubits_) {
      throw ParseError("The problem has " +
                           std::to_string(problem.number_of_spins()) +
                           " spins but the register has only " +
                           std::to_string(number_of_qubits_) + " qubits",
                       spec.location);
    }
    quantum::AnnealingSchedule schedule;
    schedule.total_time = spec.time ? spec.time->EvaluateReal(globals_) : 10.0;
    if (schedule.total_time <= 0.0) {
      throw ParseError("The anneal time must be positive", spec.location);
    }
    double steps = 0.0;
    if (spec.steps) {
      steps = spec.steps->EvaluateReal(globals_);
    } else {
      const double per_unit_time =
          spec.steps_per_unit_time
              ? spec.steps_per_unit_time->EvaluateReal(globals_)
              : 10.0;
      steps = std::max(20.0, std::ceil(per_unit_time * schedule.total_time));
    }
    steps = std::round(steps * options_.steps_multiplier);
    if (steps < 1 || steps > 1e7) {
      throw ParseError("The step count must be between 1 and 10,000,000",
                       spec.location);
    }
    schedule.number_of_steps = static_cast<int>(steps);
    if (spec.trotter_order) {
      const long long order = spec.trotter_order->EvaluateInteger(globals_);
      if (order != 1 && order != 2) {
        throw ParseError("trotter must be 1 or 2", spec.location);
      }
      schedule.trotter_order = order == 1 ? quantum::TrotterOrder::kFirst
                                          : quantum::TrotterOrder::kSecond;
    }
    const Environment captured = globals_.Flatten();
    auto make_function = [&](const std::optional<Expression>& expression,
                             double (*fallback)(double)) {
      if (!expression) return std::function<double(double)>(fallback);
      // Evaluate once now so errors surface at build time, with location.
      Environment probe(&captured);
      probe.Set("s", 0.5);
      expression->EvaluateReal(probe);
      return std::function<double(double)>(
          [function = *expression, captured](double s) {
            Environment scope(&captured);
            scope.Set("s", s);
            return function.EvaluateReal(scope);
          });
    };
    schedule.driver_strength = make_function(
        spec.driver, [](double s) { return 1.0 - s; });
    schedule.problem_strength =
        make_function(spec.problem, [](double s) { return s; });
    int pause_every = 0;
    if (spec.pause_every) {
      pause_every = static_cast<int>(spec.pause_every->EvaluateInteger(globals_));
      if (pause_every < 0) {
        throw ParseError("pause_every must be 0 or more", spec.location);
      }
    } else if (options_.anneal_stops > 0 && schedule.number_of_steps > 1) {
      // Stepping: evenly spaced stops (at most one per Trotter step).
      pause_every = std::max(1, (schedule.number_of_steps + options_.anneal_stops - 1) /
                                    options_.anneal_stops);
    }
    std::vector<int> qubits;
    for (int i = 0; i < problem.number_of_spins(); ++i) qubits.push_back(i);
    const int before = built_.simulator->number_of_operations();
    try {
      quantum::AddAnnealingCircuit(problem, schedule, qubits,
                                   built_.simulator.get(), pause_every);
    } catch (const quantum::Error& error) {
      throw ParseError(error.message(), spec.location);
    }
    const int now = built_.simulator->number_of_operations();
    for (int i = before; i < now; ++i) {
      built_.origins.push_back({spec.location, 6, true, {}});
    }
    if (pause_every > 0) {
      for (int step = pause_every; step < schedule.number_of_steps;
           step += pause_every) {
        built_.pause_labels.push_back("s = " +
                                      FormatShort(static_cast<double>(step) /
                                                  schedule.number_of_steps));
      }
    }
    built_.schedule = schedule;
  }

  static std::string FormatShort(double value) {
    std::ostringstream text;
    text.precision(3);
    text << value;
    return text.str();
  }

  // ------------------------------------------------- Final measurements

  void BuildObservables() {
    for (const PauliSumSpec& spec : experiment_.observables) {
      quantum::PauliSum sum;
      for (const PauliTermSpec& term : spec.terms) {
        std::string paulis;
        std::vector<int> qubits;
        for (const PauliFactor& factor : term.factors) {
          const long long index = factor.qubit.EvaluateInteger(globals_);
          if (index < 0 || index >= number_of_qubits_) {
            throw ParseError("Qubit " + std::to_string(index) +
                                 " is out of range (the register has " +
                                 std::to_string(number_of_qubits_) + ")",
                             term.location);
          }
          paulis += factor.pauli;
          qubits.push_back(static_cast<int>(index));
        }
        try {
          sum.AddTerm(term.coefficient.EvaluateReal(globals_), paulis, qubits);
        } catch (const quantum::Error& error) {
          throw ParseError(error.message(), term.location);
        }
      }
      built_.observables.emplace_back(
          spec.label.empty() ? sum.ToString() : spec.label, std::move(sum));
    }
  }

  void BuildFinalMeasure() {
    if (!experiment_.final_measure) return;
    const FinalMeasureSpec& spec = *experiment_.final_measure;
    for (const QubitReference& reference : spec.qubits) {
      if (!reference.index) {
        const RegisterInfo& info = RegisterOf(reference);
        for (int i = 0; i < info.size; ++i) {
          built_.final_measure_qubits.push_back(info.offset + i);
        }
      } else {
        built_.final_measure_qubits.push_back(
            ResolveQubit(reference, globals_, nullptr));
      }
    }
    std::set<int> unique(built_.final_measure_qubits.begin(),
                         built_.final_measure_qubits.end());
    if (unique.size() != built_.final_measure_qubits.size()) {
      throw ParseError("A qubit is listed twice in the measurement",
                       spec.location);
    }
    built_.shots = kDefaultShots;
    if (spec.shots) {
      const long long shots = spec.shots->EvaluateInteger(globals_);
      if (shots < 1 || shots > 100000000) {
        throw ParseError("shots must be between 1 and 100,000,000",
                         spec.location);
      }
      built_.shots = static_cast<int>(shots);
    }
  }

  const Experiment& experiment_;
  const SweepPoint& point_;
  const BuildOptions& options_;
  BuiltExperiment built_;
  Environment globals_;
  std::map<std::string, RegisterInfo> registers_;
  int number_of_qubits_ = 0;
  int next_expectation_index_ = 0;
  int definition_depth_ = 0;
  // Nesting depth of circuit `for` loops being built.
  int loop_depth_ = 0;
  // Parts of the last top-level custom gate built (local qubit indices).
  std::vector<std::pair<Gate, std::vector<int>>> composite_parts_;
};

}  // namespace

std::vector<SweepPoint> ExpandSweeps(const Experiment& experiment) {
  std::vector<SweepPoint> points = {SweepPoint{}};
  const Environment empty;
  for (const SweepSpec& sweep : experiment.sweeps) {
    std::vector<double> values;
    if (sweep.is_range) {
      values = RangeValues(sweep.start.EvaluateReal(empty),
                           sweep.step.EvaluateReal(empty),
                           sweep.end.EvaluateReal(empty), sweep.location);
    } else {
      for (const Expression& value : sweep.values) {
        values.push_back(value.EvaluateReal(empty));
      }
    }
    std::vector<SweepPoint> expanded;
    for (const SweepPoint& point : points) {
      for (double value : values) {
        SweepPoint next = point;
        next.emplace_back(sweep.name, value);
        expanded.push_back(std::move(next));
        if (expanded.size() > kMaximumSweepPoints) {
          throw ParseError("The sweeps make more than " +
                               std::to_string(kMaximumSweepPoints) + " runs",
                           sweep.location);
        }
      }
    }
    points = std::move(expanded);
  }
  return points;
}

BuiltExperiment BuildExperiment(const Experiment& experiment,
                                const SweepPoint& point,
                                const BuildOptions& options) {
  return Builder(experiment, point, options).Run();
}

std::vector<std::string> GateNames() {
  return {"i",   "id",   "h",    "x",    "y",     "z",    "s",    "sdg",
          "t",   "tdg",  "sx",   "rx",   "ry",    "rz",   "p",    "phase",
          "u",   "u1",   "u2",   "u3",   "cx",    "cnot", "cy",   "cz",
          "ch",  "cp",   "cphase", "cu1", "crx",  "cry",  "crz",  "swap",
          "iswap", "rzz", "ccx", "toffoli", "cswap", "fredkin"};
}

}  // namespace neqsim
