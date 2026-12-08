// The Converter compiles a high-level circuit into an efficient execution
// plan, separating what the user describes from how it is computed.
//
// Compilation happens in three passes:
//   1. Scheduling: every operation is placed in the earliest layer (time
//      step) after all earlier operations on its qubits. Within a layer,
//      operations are ordered by their lowest qubit index. A pause is a
//      full barrier: everything added before it runs before it, and
//      nothing added after it is scheduled before it. This
//      order is the execution order, so a pause always lands on a clean
//      vertical cut through the circuit diagram.
//   2. Fusion: consecutive gates whose combined qubit set stays within
//      ConverterOptions::maximum_fused_qubits are multiplied into a single
//      matrix, so the 2^n state vector is swept once per block instead of
//      once per gate. A cost model keeps blocks apart when one large pass
//      would be slower than several small ones. Measurements, expectation
//      values, and pause points end a block, since fusing across them
//      would change the physics.
//   3. Specialization: blocks equal to the identity are dropped, and
//      diagonal blocks (Z, S, T, RZ, CZ, CP, ...) use the O(2^n) diagonal
//      kernel instead of the general one.
//
// The full 2^n x 2^n operator is never built; each step is a small
// 2^k x 2^k matrix applied through kernels.h.

#ifndef NEQSIM_SIMULATOR_BACKEND_CONVERTER_H_
#define NEQSIM_SIMULATOR_BACKEND_CONVERTER_H_

#include <memory>
#include <string>
#include <vector>

#include "simulator_backend/gates.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/qubit.h"

namespace quantum {

// Tuning knobs for compilation.
struct ConverterOptions {
  // Merge neighboring gates into larger matrices.
  bool fuse_gates = true;

  // Largest qubit count a fused block may reach. A single gate larger
  // than this still runs, just unfused. The cost model decides whether
  // blocks this large pay off: with the SIMD kernels on several threads
  // they do; with the scalar kernels they rarely do.
  int maximum_fused_qubits = 5;

  // Fuse only when one pass of the fused block is estimated to cost less
  // than applying its parts separately. The estimate uses measured kernel
  // costs for serial or multithreaded execution, whichever will run (on
  // several threads, memory bandwidth dominates and bigger blocks win),
  // and for the kernel backend active when Compile() runs (the SIMD kernels
  // make bigger blocks cheaper still).
  // When false, every fusion within maximum_fused_qubits is taken.
  bool cost_based_fusion = true;

  // Use the O(2^n) kernel for blocks whose matrix is diagonal.
  bool use_diagonal_kernel = true;

  // Skip blocks that multiply out to the identity (e.g. H followed by H).
  bool drop_identities = true;
};

// One executable instruction of the compiled plan.
struct CompiledStep {
  enum class Type {
    kUnitary,           // Apply `matrix` with the general kernel.
    kDiagonal,          // Apply `diagonal` with the diagonal kernel.
    kMeasurement,       // Run the Measurement at `operation`.
    kExpectationValue,  // Run the ExpectationValue at `operation`.
  };

  Type type = Type::kUnitary;
  std::vector<int> qubits;        // Qubits acted on; ascending for blocks.
  Matrix matrix;                  // kUnitary: the fused 2^k x 2^k matrix.
  std::vector<Complex> diagonal;  // kDiagonal: the matrix diagonal.

  // Measurement or expectation operation to run (non-owning; points into
  // the simulator's circuit, which outlives the compiled plan).
  const Operation* operation = nullptr;

  std::vector<int> source_operations;  // Circuit indices merged into this.
  std::vector<std::string> source_labels;  // e.g. "H q0", "CNOT q0,q1".
  int layer = 0;             // Layer of the last source operation.
  bool pause_after = false;  // Stop after this step.
};

// The full execution plan for a circuit.
struct CompiledCircuit {
  int number_of_qubits = 0;
  int number_of_source_operations = 0;
  std::vector<CompiledStep> steps;

  // Operation indices per layer, each layer in execution order.
  std::vector<std::vector<int>> layers;

  // Labels of gates whose fused block was the identity and was skipped.
  std::vector<std::string> dropped_labels;

  // Human-readable listing of every step and what it was built from.
  std::string Summary() const;
};

class Converter {
 public:
  Converter() = default;
  explicit Converter(ConverterOptions options) : options_(options) {}

  const ConverterOptions& options() const { return options_; }
  void set_options(ConverterOptions options) { options_ = options; }

  // Compiles `operations` (in insertion order) on a `number_of_qubits`
  // register into an execution plan. The returned plan holds non-owning
  // pointers into `operations`, which must outlive it.
  CompiledCircuit Compile(
      const std::vector<std::unique_ptr<Operation>>& operations,
      int number_of_qubits) const;

  // Groups operation indices into layers (pass 1 above).
  static std::vector<std::vector<int>> ScheduleLayers(
      const std::vector<std::unique_ptr<Operation>>& operations,
      int number_of_qubits);

  // Applies a kUnitary or kDiagonal step to `state`, in place.
  static void ApplyStep(const CompiledStep& step, QuantumState* state);

  // Expresses `matrix`, which acts on `matrix_qubits` (first = most
  // significant), as a matrix on the larger ordered set `block_qubits`,
  // acting as identity on the extra qubits.
  static Matrix EmbedMatrix(const Matrix& matrix,
                            const std::vector<int>& matrix_qubits,
                            const std::vector<int>& block_qubits);

 private:
  ConverterOptions options_;
};

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_CONVERTER_H_
