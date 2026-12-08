#include "simulator_backend/quantum_simulator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <set>
#include <utility>

#include "simulator_backend/circuit_diagram.h"
#include "simulator_backend/kernels.h"

namespace quantum {

namespace {

// Most amplitude rows printed in one state table before truncating.
constexpr std::size_t kMaximumTableRows = 32;

// Width of the probability bar in state tables, in characters.
constexpr int kBarWidth = 24;

// Ket label for a single-qubit state if it is a named one, else "".
std::string NamedStateLabel(const Qubit& qubit) {
  const struct {
    Qubit state;
    const char* label;
  } kNamedStates[] = {{Qubit::Zero(), "|0⟩"},
                      {Qubit::One(), "|1⟩"},
                      {Qubit::Plus(), "|+⟩"},
                      {Qubit::Minus(), "|−⟩"}};
  for (const auto& named : kNamedStates) {
    // Equal up to a global phase: |<named|qubit>| = 1.
    const Complex overlap = std::conj(named.state.alpha()) * qubit.alpha() +
                            std::conj(named.state.beta()) * qubit.beta();
    if (std::abs(std::abs(overlap) - 1.0) < kTolerance) return named.label;
  }
  return "";
}

// Fixed-precision number for tables; tiny values print as 0, not -0.
std::string Fixed(double value, int precision = 4) {
  if (std::abs(value) < 0.5 * std::pow(10.0, -precision)) value = 0.0;
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.*f", precision, value);
  return buffer;
}

// Terminal columns taken by UTF-8 `text` (one per code point).
std::size_t DisplayWidth(const std::string& text) {
  std::size_t width = 0;
  for (char byte : text) {
    if ((static_cast<unsigned char>(byte) & 0xC0) != 0x80) ++width;
  }
  return width;
}

// Pads `text` on the right to `width` terminal columns.
std::string PadRight(const std::string& text, std::size_t width) {
  const std::size_t display_width = DisplayWidth(text);
  return display_width >= width
             ? text
             : text + std::string(width - display_width, ' ');
}

// Horizontal bar proportional to `probability`, e.g. "██████▌".
std::string ProbabilityBar(double probability) {
  const double cells = probability * kBarWidth;
  const int full = static_cast<int>(cells);
  std::string bar;
  for (int i = 0; i < full; ++i) bar += "█";
  if (cells - full >= 0.5) bar += "▌";
  return bar;
}

// Section heading such as "── Step 2 of 5 ────────".
std::string Heading(const std::string& title) {
  std::string line = "── " + title + " ";
  for (std::size_t i = DisplayWidth(line); i < 72; ++i) line += "─";
  return line;
}

// Prints every amplitude with magnitude above tolerance as a table of
// basis state, amplitude, probability, and a bar.
void PrintStateTable(const QuantumState& state, const std::string& indent) {
  const std::size_t basis_width =
      static_cast<std::size_t>(state.number_of_qubits()) + 4;
  std::cout << indent << PadRight("basis", basis_width)
            << PadRight("amplitude", 22) << "probability\n";
  std::size_t printed = 0;
  std::size_t hidden = 0;
  for (std::size_t i = 0; i < state.dimension(); ++i) {
    const Complex amplitude = state.Amplitude(i);
    if (std::abs(amplitude) < 1e-10) continue;
    if (printed == kMaximumTableRows) {
      ++hidden;
      continue;
    }
    const double probability = std::norm(amplitude);
    std::cout << indent
              << PadRight(FormatKet(i, state.number_of_qubits()),
                          basis_width)
              << PadRight(FormatComplex(amplitude), 22)
              << Fixed(probability) << "  " << ProbabilityBar(probability)
              << "\n";
    ++printed;
  }
  if (hidden > 0) {
    std::cout << indent << "... " << hidden
              << " more nonzero amplitude(s) not shown\n";
  }
}

// Prints each qubit's marginal P(1) and Bloch vector. A Bloch vector
// shorter than 1 means the qubit is entangled with the others.
void PrintQubitMarginals(const QuantumState& state,
                         const std::string& indent) {
  const int qubits = state.number_of_qubits();
  for (int q = 0; q < qubits; ++q) {
    // Reduced density matrix entries: rho00, rho11, rho01.
    const std::size_t bit = std::size_t{1}
                            << static_cast<std::size_t>(qubits - 1 - q);
    double probability_zero = 0.0;
    double probability_one = 0.0;
    Complex coherence = 0.0;
    for (std::size_t i = 0; i < state.dimension(); ++i) {
      if (i & bit) {
        probability_one += std::norm(state.Amplitude(i));
      } else {
        probability_zero += std::norm(state.Amplitude(i));
        coherence += state.Amplitude(i) * std::conj(state.Amplitude(i | bit));
      }
    }
    const double x = 2.0 * coherence.real();
    const double y = -2.0 * coherence.imag();
    const double z = probability_zero - probability_one;
    const double length = std::sqrt(x * x + y * y + z * z);
    std::cout << indent << "q" << q << ": P(1) = " << Fixed(probability_one)
              << "   Bloch (x, y, z) = (" << Fixed(x, 3) << ", "
              << Fixed(y, 3) << ", " << Fixed(z, 3) << ")   |r| = "
              << Fixed(length, 3)
              << (length < 1.0 - 1e-6 ? "  (entangled/mixed)" : "") << "\n";
  }
}

// Prints all recorded measurement and expectation results.
void PrintMeasurementResults(const std::vector<MeasurementResult>& results,
                             const std::string& indent) {
  if (results.empty()) {
    std::cout << indent << "(none yet)\n";
    return;
  }
  for (const MeasurementResult& result : results) {
    std::cout << indent << result.ToString() << "\n";
  }
}

// Builds the circuit diagram with each wire labeled by its initial state.
CircuitDiagram MakeDiagram(
    const std::vector<std::unique_ptr<Operation>>& operations,
    int number_of_qubits, const std::vector<std::string>& labels) {
  CircuitDiagram diagram(operations, number_of_qubits);
  diagram.set_initial_state_labels(labels);
  return diagram;
}

}  // namespace

// ======================================================= Construction

QuantumSimulator::QuantumSimulator() {
  std::random_device device;
  // Below 2^53, so the seed is exactly representable as a double and can
  // be written into an experiment file or a JSON record and read back.
  seed_ = ((static_cast<std::uint64_t>(device()) << 32) ^ device()) &
          ((std::uint64_t{1} << 53) - 1);
  random_generator_.seed(seed_);
}

QuantumSimulator::QuantumSimulator(std::uint64_t seed)
    : seed_(seed), random_generator_(seed) {}

// ============================================================= Register

std::vector<int> QuantumSimulator::AddQubits(int count,
                                             InitialState initial_state) {
  QUANTUM_CHECK(count > 0, "AddQubits needs a positive count");
  QuantumState block;  // The new qubits, tensored together.
  std::vector<std::string> labels;
  for (int i = 0; i < count; ++i) {
    Qubit qubit;
    std::string label;
    switch (initial_state) {
      case InitialState::kRandom:
        qubit = Qubit::Random(random_generator_);
        label = "|ψ_{" + std::to_string(number_of_qubits_ + i) + "}⟩";
        break;
      case InitialState::kZero:
        qubit = Qubit::Zero();
        label = "|0⟩";
        break;
      case InitialState::kOne:
        qubit = Qubit::One();
        label = "|1⟩";
        break;
      case InitialState::kPlus:
        qubit = Qubit::Plus();
        label = "|+⟩";
        break;
      case InitialState::kMinus:
        qubit = Qubit::Minus();
        label = "|−⟩";
        break;
    }
    block = block.Tensor(qubit);
    labels.push_back(std::move(label));
  }
  return AppendToRegister(block, std::move(labels));
}

int QuantumSimulator::AddQubit(const Qubit& qubit) {
  std::string label = NamedStateLabel(qubit);
  if (label.empty()) {
    label = "|ψ_{" + std::to_string(number_of_qubits_) + "}⟩";
  }
  return AppendToRegister(QuantumState(qubit), {label})[0];
}

std::vector<int> QuantumSimulator::AddQubits(const QuantumState& state) {
  QUANTUM_CHECK(state.number_of_qubits() > 0,
                "AddQubits needs a state with at least one qubit");
  // An entangled block cannot be labeled per wire; tag each wire with
  // the block's qubit range instead.
  const int first = number_of_qubits_;
  const int last = number_of_qubits_ + state.number_of_qubits() - 1;
  const std::string range = first == last
                                ? std::to_string(first)
                                : std::to_string(first) + "-" +
                                      std::to_string(last);
  std::vector<std::string> labels(
      static_cast<std::size_t>(state.number_of_qubits()),
      "|ψ_{" + range + "}⟩");
  return AppendToRegister(state, std::move(labels));
}

std::vector<int> QuantumSimulator::AppendToRegister(
    const QuantumState& state, std::vector<std::string> labels) {
  CheckCircuitIsEditable();
  QUANTUM_CHECK(number_of_qubits_ + state.number_of_qubits() <=
                    kMaximumNumberOfQubits,
                "Register would exceed " +
                    std::to_string(kMaximumNumberOfQubits) + " qubits");
  std::vector<int> indices;
  for (int i = 0; i < state.number_of_qubits(); ++i) {
    indices.push_back(number_of_qubits_ + i);
  }
  initial_state_ = initial_state_.Tensor(state);
  state_ = initial_state_;
  number_of_qubits_ += state.number_of_qubits();
  initial_state_labels_.insert(initial_state_labels_.end(),
                               std::make_move_iterator(labels.begin()),
                               std::make_move_iterator(labels.end()));
  compiled_circuit_.reset();
  return indices;
}

// ============================================================== Circuit

QuantumSimulator& QuantumSimulator::AddGate(
    const std::string& name, const std::vector<int>& qubits,
    const std::vector<double>& parameters, bool pause) {
  return AddGate(Gate::FromName(name, parameters), qubits, pause);
}

QuantumSimulator& QuantumSimulator::AddGate(const Gate& gate,
                                            const std::vector<int>& qubits,
                                            bool pause) {
  CheckQubitIndices(qubits);
  QUANTUM_CHECK(static_cast<int>(qubits.size()) == gate.number_of_qubits(),
                "Gate " + gate.Label() + " acts on " +
                    std::to_string(gate.number_of_qubits()) +
                    " qubit(s) but was given " +
                    std::to_string(qubits.size()));
  std::unique_ptr<Operation> operation = gate.Clone();
  operation->set_qubits(qubits);
  return AppendOperation(std::move(operation), pause);
}

QuantumSimulator& QuantumSimulator::AddMeasurement(
    const std::vector<int>& qubits, bool pause) {
  CheckQubitIndices(qubits);
  auto measurement = std::make_unique<Measurement>();
  measurement->set_qubits(qubits);
  return AppendOperation(std::move(measurement), pause);
}

QuantumSimulator& QuantumSimulator::AddMeasurement(
    const Observable& observable, const std::vector<int>& qubits,
    bool pause) {
  CheckQubitIndices(qubits);
  QUANTUM_CHECK(
      static_cast<int>(qubits.size()) == observable.number_of_qubits(),
      "Observable " + observable.name() + " acts on " +
          std::to_string(observable.number_of_qubits()) + " qubit(s)");
  auto measurement = std::make_unique<Measurement>(observable);
  measurement->set_qubits(qubits);
  return AppendOperation(std::move(measurement), pause);
}

QuantumSimulator& QuantumSimulator::AddExpectationValue(
    const Observable& observable, const std::vector<int>& qubits,
    bool pause) {
  CheckQubitIndices(qubits);
  QUANTUM_CHECK(
      static_cast<int>(qubits.size()) == observable.number_of_qubits(),
      "Observable " + observable.name() + " acts on " +
          std::to_string(observable.number_of_qubits()) + " qubit(s)");
  auto expectation = std::make_unique<ExpectationValue>(observable);
  expectation->set_qubits(qubits);
  return AppendOperation(std::move(expectation), pause);
}

QuantumSimulator& QuantumSimulator::AddPause() {
  QUANTUM_CHECK(!operations_.empty(),
                "AddPause needs an operation to pause after");
  return PauseAfterOperation(static_cast<int>(operations_.size()) - 1);
}

QuantumSimulator& QuantumSimulator::PauseAfterOperation(int operation_index) {
  CheckCircuitIsEditable();
  QUANTUM_CHECK(operation_index >= 0 &&
                    operation_index < static_cast<int>(operations_.size()),
                "Operation index " + std::to_string(operation_index) +
                    " out of range");
  operations_[static_cast<std::size_t>(operation_index)]->set_pause_after(
      true);
  compiled_circuit_.reset();
  return *this;
}

QuantumSimulator& QuantumSimulator::AppendOperation(
    std::unique_ptr<Operation> operation, bool pause) {
  CheckCircuitIsEditable();
  operation->set_pause_after(pause);
  operations_.push_back(std::move(operation));
  compiled_circuit_.reset();
  return *this;
}

void QuantumSimulator::CheckQubitIndices(
    const std::vector<int>& qubits) const {
  QUANTUM_CHECK(!qubits.empty(), "An operation needs at least one qubit");
  for (int qubit : qubits) {
    QUANTUM_CHECK(qubit >= 0 && qubit < number_of_qubits_,
                  "Qubit " + std::to_string(qubit) +
                      " does not exist; the register has " +
                      std::to_string(number_of_qubits_) +
                      " qubit(s). Call AddQubits first.");
  }
  QUANTUM_CHECK(std::set<int>(qubits.begin(), qubits.end()).size() ==
                    qubits.size(),
                "The same qubit is listed twice in one operation");
}

void QuantumSimulator::CheckCircuitIsEditable() const {
  QUANTUM_CHECK(next_step_index_ == 0 && measurement_results_.empty(),
                "The circuit has already started running; call Reset() "
                "before adding qubits or operations");
}

// ============================================================ Execution

void QuantumSimulator::CompileIfNeeded() {
  if (!compiled_circuit_) {
    compiled_circuit_ = converter_.Compile(operations_, number_of_qubits_);
  }
}

const CompiledCircuit& QuantumSimulator::CompiledPlan() {
  CompileIfNeeded();
  return *compiled_circuit_;
}

void QuantumSimulator::set_converter_options(ConverterOptions options) {
  CheckCircuitIsEditable();
  converter_.set_options(options);
  compiled_circuit_.reset();
}

RunStatus QuantumSimulator::RunCircuit(bool verbose) {
  QUANTUM_CHECK(number_of_qubits_ > 0,
                "Add qubits before running the circuit");
  CompileIfNeeded();
  const std::vector<CompiledStep>& steps = compiled_circuit_->steps;
  is_paused_ = false;

  if (verbose && next_step_index_ == 0) {
    std::cout << Heading("Compiled plan") << "\n"
              << compiled_circuit_->Summary() << "\n"
              << Heading("Initial state") << "\n";
    PrintStateTable(state_, "  ");
    std::cout << "\n";
  }

  while (next_step_index_ < steps.size()) {
    if (cancel_flag_ != nullptr &&
        cancel_flag_->load(std::memory_order_relaxed)) {
      return RunStatus::kCancelled;
    }
    const CompiledStep& step = steps[next_step_index_];
    if (verbose) {
      std::cout << Heading("Step " + std::to_string(next_step_index_ + 1) +
                           " of " + std::to_string(steps.size()) +
                           "  (layer " + std::to_string(step.layer) + ")")
                << "\n";
    }
    ExecuteStep(step, verbose);
    ++next_step_index_;
    if (progress_callback_) progress_callback_(next_step_index_, steps.size());

    if (step.pause_after && next_step_index_ < steps.size()) {
      is_paused_ = true;
      if (verbose) {
        std::cout << "  ⏸ Paused. Call Show() to inspect, RunCircuit() to "
                     "continue.\n\n";
      }
      return RunStatus::kPaused;
    }
  }
  if (verbose) std::cout << Heading("Circuit finished") << "\n\n";
  return RunStatus::kFinished;
}

void QuantumSimulator::ExecuteStep(const CompiledStep& step, bool verbose) {
  std::string sources;
  for (std::size_t i = 0; i < step.source_labels.size(); ++i) {
    sources += (i > 0 ? ", " : "") + step.source_labels[i];
  }
  std::string qubit_list;
  for (std::size_t i = 0; i < step.qubits.size(); ++i) {
    qubit_list += (i > 0 ? "," : "") + std::to_string(step.qubits[i]);
  }

  switch (step.type) {
    case CompiledStep::Type::kUnitary:
    case CompiledStep::Type::kDiagonal: {
      if (verbose) {
        std::cout << "  Operations: " << sources << "\n";
        if (step.type == CompiledStep::Type::kUnitary) {
          const std::string size = std::to_string(step.matrix.rows());
          std::cout << "  Applying " << size << "x" << size
                    << " unitary to qubits [" << qubit_list << "]:\n";
          std::string matrix_text = step.matrix.ToString();
          std::string indented = "    ";
          for (char character : matrix_text) {
            indented += character;
            if (character == '\n') indented += "    ";
          }
          std::cout << indented.substr(0, indented.size() - 4);
        } else {
          std::cout << "  Applying diagonal phases to qubits [" << qubit_list
                    << "]: diag(";
          for (std::size_t i = 0; i < step.diagonal.size(); ++i) {
            std::cout << (i > 0 ? ", " : "")
                      << FormatComplex(step.diagonal[i]);
          }
          std::cout << ")\n";
        }
      }
      Converter::ApplyStep(step, &state_);
      break;
    }
    case CompiledStep::Type::kMeasurement: {
      const Measurement& measurement =
          static_cast<const Measurement&>(*step.operation);
      measurement_results_.push_back(
          measurement.Perform(&state_, random_generator_));
      if (verbose) {
        std::cout << "  Measured: " << measurement_results_.back().ToString()
                  << "  (state collapsed)\n";
      }
      break;
    }
    case CompiledStep::Type::kExpectationValue: {
      const ExpectationValue& expectation =
          static_cast<const ExpectationValue&>(*step.operation);
      measurement_results_.push_back(expectation.Evaluate(state_));
      if (verbose) {
        std::cout << "  Expectation: "
                  << measurement_results_.back().ToString()
                  << "  (state unchanged)\n";
      }
      break;
    }
  }

  if (verbose) {
    std::cout << "  State after this step:\n";
    PrintStateTable(state_, "    ");
    std::cout << "\n";
  }
}

bool QuantumSimulator::IsFinished() const {
  return compiled_circuit_.has_value() &&
         next_step_index_ >= compiled_circuit_->steps.size();
}

void QuantumSimulator::Reset() {
  state_ = initial_state_;
  next_step_index_ = 0;
  is_paused_ = false;
  measurement_results_.clear();
}

// ========================================================== Inspection

void QuantumSimulator::Show() const {
  std::cout << Heading("Simulator state") << "\n";
  std::cout << "  Qubits: " << number_of_qubits_
            << "   Operations: " << operations_.size();
  if (compiled_circuit_) {
    const std::size_t total = compiled_circuit_->steps.size();
    std::cout << "   Compiled steps: " << total << "\n  Progress: ";
    if (next_step_index_ == 0) {
      std::cout << "not started";
    } else if (next_step_index_ >= total) {
      std::cout << "finished";
    } else {
      std::cout << next_step_index_ << " of " << total << " steps done";
    }
    if (is_paused_) {
      const CompiledStep& last = compiled_circuit_->steps[next_step_index_ - 1];
      std::cout << " (paused after " << last.source_labels.back() << ")";
    }
    if (next_step_index_ < total) {
      const CompiledStep& next = compiled_circuit_->steps[next_step_index_];
      std::string sources;
      for (std::size_t i = 0; i < next.source_labels.size(); ++i) {
        sources += (i > 0 ? ", " : "") + next.source_labels[i];
      }
      std::cout << "\n  Next step: " << sources;
    }
  } else {
    std::cout << "\n  Progress: not compiled yet";
  }
  std::cout << "\n\n  State: " << state_.ToString() << "\n\n";
  PrintStateTable(state_, "  ");
  std::cout << "\n  Per-qubit view:\n";
  PrintQubitMarginals(state_, "    ");
  std::cout << "\n  Measurement results:\n";
  PrintMeasurementResults(measurement_results_, "    ");
  std::cout << "\n";
}

void QuantumSimulator::ShowResults() const {
  std::cout << Heading(IsFinished() ? "Final results" : "Current results")
            << "\n";
  PrintStateTable(state_, "  ");
  std::cout << "\n  Measurement results:\n";
  PrintMeasurementResults(measurement_results_, "    ");
  std::cout << "\n";
}

void QuantumSimulator::ShowCompiledCircuit() {
  CompileIfNeeded();
  std::cout << Heading("Compiled plan") << "\n"
            << compiled_circuit_->Summary() << "\n";
}

void QuantumSimulator::PrintCircuitDiagram() const {
  std::cout << MakeDiagram(operations_, number_of_qubits_,
                           initial_state_labels_)
                   .ToText();
}

void QuantumSimulator::GenerateCircuitDiagram(
    const std::string& pdf_path) const {
  if (MakeDiagram(operations_, number_of_qubits_, initial_state_labels_)
          .WritePdf(pdf_path)) {
    std::cout << "Wrote circuit diagram to " << pdf_path << "\n";
  }
}

void QuantumSimulator::GenerateLatexDiagram(
    const std::string& tex_path) const {
  if (MakeDiagram(operations_, number_of_qubits_, initial_state_labels_)
          .WriteLatex(tex_path)) {
    std::cout << "Wrote LaTeX circuit diagram to " << tex_path << "\n";
  }
}

}  // namespace quantum
