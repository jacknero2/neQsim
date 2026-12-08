// Public entry point of the quantum circuit API.
//
// A QuantumSimulator owns a qubit register and an ordered list of circuit
// operations (gates, measurements, expectation values). Users describe the
// circuit through high-level calls; internally the Converter compiles it into
// fused matrix operations that are applied directly to the state vector.
//
// Typical use:
//
//   quantum::QuantumSimulator simulator;
//   simulator.AddQubits(3);                         // random initial states
//   simulator.AddGate("H", {0});
//   simulator.AddGate("CNOT", {0, 1}, /*pause=*/true);
//   simulator.AddGate("RZ", {2}, {kPi / 4});
//   simulator.AddMeasurement({0, 1});
//   simulator.RunCircuit(/*verbose=*/true);         // stops at the pause
//   simulator.Show();                               // inspect paused state
//   simulator.RunCircuit();                         // continue to the end
//   simulator.ShowResults();
//   simulator.GenerateCircuitDiagram("circuit.pdf");
//
// Qubit ordering: qubit 0 is the leftmost (most significant) factor of the
// tensor product, so basis state |q0 q1 ... q(n-1)>.

#ifndef NEQSIM_SIMULATOR_BACKEND_QUANTUM_SIMULATOR_H_
#define NEQSIM_SIMULATOR_BACKEND_QUANTUM_SIMULATOR_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "simulator_backend/converter.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/observable.h"
#include "simulator_backend/qubit.h"

namespace quantum {

// How newly added qubits are initialized.
enum class InitialState {
  kRandom,  // Haar-random pure state on the Bloch sphere.
  kZero,    // |0>
  kOne,     // |1>
  kPlus,    // |+> = (|0> + |1>) / sqrt(2)
  kMinus,   // |-> = (|0> - |1>) / sqrt(2)
};

// Outcome of a call to RunCircuit().
enum class RunStatus {
  kPaused,     // Stopped after an operation flagged with pause.
  kFinished,   // Every operation in the circuit has been applied.
  kCancelled,  // Stopped early because the cancel flag was set.
};

// Called after each compiled step with the number of steps done so far
// and the total, for progress reporting.
using ProgressCallback =
    std::function<void(std::size_t completed_steps, std::size_t total_steps)>;

class QuantumSimulator {
 public:
  // Creates an empty simulator: no qubits, no operations. The random
  // generator (initial states, measurement collapse) is seeded randomly,
  // below 2^53; seed() reports the seed chosen, so the run can be
  // reproduced.
  QuantumSimulator();

  // Same as above, but with a fixed seed for reproducible runs.
  explicit QuantumSimulator(std::uint64_t seed);

  // Move-only: the circuit owns polymorphic operations.
  QuantumSimulator(const QuantumSimulator&) = delete;
  QuantumSimulator& operator=(const QuantumSimulator&) = delete;
  QuantumSimulator(QuantumSimulator&&) = default;
  QuantumSimulator& operator=(QuantumSimulator&&) = default;
  ~QuantumSimulator() = default;

  // ---------------------------------------------------------------------
  // Building the register. Allowed only before the circuit starts running
  // (or after Reset()).
  // ---------------------------------------------------------------------

  // Appends `count` new qubits, tensored onto the right of the register.
  // Returns the indices assigned to the new qubits.
  std::vector<int> AddQubits(
      int count, InitialState initial_state = InitialState::kRandom);

  // Appends one qubit prepared in an explicit state. Returns its index.
  int AddQubit(const Qubit& qubit);

  // Appends a (possibly entangled) multi-qubit state, e.g. one built with
  // Qubit::Tensor(). Returns the indices assigned to its qubits.
  std::vector<int> AddQubits(const QuantumState& state);

  // Number of qubits currently in the register.
  int number_of_qubits() const { return number_of_qubits_; }

  // ---------------------------------------------------------------------
  // Building the circuit. Operations run in the order they are added.
  // Every Add* call returns *this so calls can be chained. Setting
  // `pause` makes RunCircuit() stop right after that operation runs.
  // ---------------------------------------------------------------------

  // Adds a library gate by name (case-insensitive), e.g. "H", "CNOT",
  // "RX". `qubits` lists controls first, then targets. Rotation-style
  // gates read their angles from `parameters`.
  QuantumSimulator& AddGate(const std::string& name,
                            const std::vector<int>& qubits,
                            const std::vector<double>& parameters = {},
                            bool pause = false);

  // Adds a prebuilt Gate (library, controlled, or custom matrix).
  QuantumSimulator& AddGate(const Gate& gate, const std::vector<int>& qubits,
                            bool pause = false);

  // Projective measurement in the computational basis: collapses the
  // listed qubits and records the observed bits.
  QuantumSimulator& AddMeasurement(const std::vector<int>& qubits,
                                   bool pause = false);

  // Projective measurement of a general observable: collapses the state
  // onto one eigenspace of `observable` and records the eigenvalue.
  QuantumSimulator& AddMeasurement(const Observable& observable,
                                   const std::vector<int>& qubits,
                                   bool pause = false);

  // Records <psi|observable|psi> on the listed qubits without collapsing
  // the state (an idealized, non-destructive readout).
  QuantumSimulator& AddExpectationValue(const Observable& observable,
                                        const std::vector<int>& qubits,
                                        bool pause = false);

  // Pauses after the most recently added operation. Chainable, e.g.
  // simulator.AddGate("H", {0}).AddPause();
  QuantumSimulator& AddPause();

  // Pauses after the operation at `operation_index` (insertion order).
  QuantumSimulator& PauseAfterOperation(int operation_index);

  // Number of operations added so far.
  int number_of_operations() const {
    return static_cast<int>(operations_.size());
  }

  // Every operation added so far, in insertion order (for drawing and
  // inspecting the circuit; the simulator owns them).
  const std::vector<std::unique_ptr<Operation>>& operations() const {
    return operations_;
  }

  // Diagram label of each qubit's initial state, e.g. "|0⟩", "|+⟩".
  const std::vector<std::string>& initial_state_labels() const {
    return initial_state_labels_;
  }

  // ---------------------------------------------------------------------
  // Execution.
  // ---------------------------------------------------------------------

  // Compiles the circuit (on first call) and applies operations until the
  // next pause point or the end. Call again to resume after a pause. With
  // `verbose`, prints every matrix applied and the resulting state.
  RunStatus RunCircuit(bool verbose = false);

  // True once every operation has been applied.
  bool IsFinished() const;

  // True if the last RunCircuit() call stopped at a pause point.
  bool IsPaused() const { return is_paused_; }

  // Restores the initial register state and clears results, keeping the
  // qubits and circuit so it can be run again or edited.
  void Reset();

  // The seed of the random generator (given or chosen at construction).
  std::uint64_t seed() const { return seed_; }

  // Called after every compiled step of RunCircuit(); pass nullptr to stop.
  // Runs on the thread that calls RunCircuit().
  void set_progress_callback(ProgressCallback callback) {
    progress_callback_ = std::move(callback);
  }

  // RunCircuit() checks `*flag` before each compiled step and returns
  // kCancelled once it is true. The flag may be set from another thread;
  // the simulator does not own it, and it must outlive the runs that use
  // it. Pass nullptr to stop checking. A cancelled run can be resumed with
  // RunCircuit() after clearing the flag, or restarted with Reset().
  void set_cancel_flag(const std::atomic<bool>* flag) { cancel_flag_ = flag; }

  // Compilation settings (fusion, kernels). Changing them recompiles the
  // circuit on the next run; allowed only before the circuit starts.
  void set_converter_options(ConverterOptions options);
  const ConverterOptions& converter_options() const {
    return converter_.options();
  }

  // The compiled plan, compiling now if needed (without running). Useful
  // for cost estimates: steps, fused block sizes, kernels.
  const CompiledCircuit& CompiledPlan();

  // Index of the next compiled step RunCircuit() will execute.
  std::size_t next_step_index() const { return next_step_index_; }

  // ---------------------------------------------------------------------
  // Inspection and visualization.
  // ---------------------------------------------------------------------

  // Prints the entire internal state: run progress, the next operation,
  // every amplitude and probability, per-qubit marginals, and results.
  void Show() const;

  // Prints the final (or current) amplitudes and probabilities together
  // with all measurement outcomes and expectation values.
  void ShowResults() const;

  // Prints the compiled plan: which gates were fused into which matrices.
  void ShowCompiledCircuit();

  // Prints an ASCII circuit diagram to the terminal.
  void PrintCircuitDiagram() const;

  // Writes the circuit diagram to a PDF file at `pdf_path`.
  void GenerateCircuitDiagram(const std::string& pdf_path) const;

  // Writes the circuit diagram as a quantikz LaTeX document at `tex_path`.
  void GenerateLatexDiagram(const std::string& tex_path) const;

  // Current register state.
  const QuantumState& state() const { return state_; }

  // Results recorded so far by measurements and expectation values.
  const std::vector<MeasurementResult>& measurement_results() const {
    return measurement_results_;
  }

 private:
  // Throws Error if any index in `qubits` is out of range or
  // repeated.
  void CheckQubitIndices(const std::vector<int>& qubits) const;

  // Throws Error if the circuit has started running; edits require Reset().
  void CheckCircuitIsEditable() const;

  // Appends an operation, applying the pause flag.
  QuantumSimulator& AppendOperation(std::unique_ptr<Operation> operation,
                                    bool pause);

  // Compiles the circuit if it has not been compiled since the last edit.
  void CompileIfNeeded();

  // Applies one compiled step to state_, recording any measurement result.
  void ExecuteStep(const CompiledStep& step, bool verbose);

  // Appends `state` to the register with one diagram label per qubit.
  std::vector<int> AppendToRegister(const QuantumState& state,
                                    std::vector<std::string> labels);

  int number_of_qubits_ = 0;
  std::vector<std::string> initial_state_labels_;  // Diagram ket per qubit.
  QuantumState initial_state_;  // Register state before any operation.
  QuantumState state_;          // Register state as the circuit runs.
  std::vector<std::unique_ptr<Operation>> operations_;  // Insertion order.

  Converter converter_;
  std::optional<CompiledCircuit> compiled_circuit_;  // Reset on edits.
  std::size_t next_step_index_ = 0;  // Next compiled step to execute.
  bool is_paused_ = false;

  std::vector<MeasurementResult> measurement_results_;
  std::uint64_t seed_ = 0;
  std::mt19937_64 random_generator_;
  ProgressCallback progress_callback_;
  const std::atomic<bool>* cancel_flag_ = nullptr;  // Not owned.
};

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_QUANTUM_SIMULATOR_H_
