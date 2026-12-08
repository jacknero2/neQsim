#include "simulator_backend/converter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>

#ifdef _OPENMP
#include <omp.h>
#endif

#include "simulator_backend/kernels.h"

namespace quantum {

namespace {

// Tight tolerance for structural tests on fused matrices, so dropping or
// diagonalizing a block never discards a physically meaningful entry.
constexpr double kStructureTolerance = 1e-12;

// "q0,q1" style list of qubit indices.
std::string JoinQubits(const std::vector<int>& qubits) {
  std::string text;
  for (std::size_t i = 0; i < qubits.size(); ++i) {
    text += (i > 0 ? "," : "") + std::to_string(qubits[i]);
  }
  return text;
}

// Sorted copy of `qubits`.
std::vector<int> Sorted(std::vector<int> qubits) {
  std::sort(qubits.begin(), qubits.end());
  return qubits;
}

// Sorted union of two qubit lists.
std::vector<int> SortedUnion(const std::vector<int>& left,
                             const std::vector<int>& right) {
  const std::vector<int> sorted_left = Sorted(left);
  const std::vector<int> sorted_right = Sorted(right);
  std::vector<int> result;
  std::set_union(sorted_left.begin(), sorted_left.end(),
                 sorted_right.begin(), sorted_right.end(),
                 std::back_inserter(result));
  return result;
}

// A run of fused gates that has not yet been emitted as a step. Open blocks
// always act on disjoint qubit sets, so they commute with one another.
struct PendingBlock {
  std::vector<int> qubits;  // Ascending.
  Matrix matrix;            // Acts on `qubits`.
  std::vector<int> source_operations;
  int layer = 0;
};

// True if the two qubit lists share any qubit.
bool Overlaps(const std::vector<int>& left, const std::vector<int>& right) {
  for (int qubit : left) {
    if (std::find(right.begin(), right.end(), qubit) != right.end()) {
      return true;
    }
  }
  return false;
}

// Relative cost of one pass of each kernel over the state vector,
// normalized to a 1-qubit gate. Measured with the release build on 2^24
// amplitudes (build/release/bin/benchmark). With several threads, small
// kernels are limited by memory bandwidth, so larger blocks become
// relatively cheaper; the SIMD kernels shrink the arithmetic further, so
// they favor larger blocks still.
struct KernelCosts {
  double dense[6];     // Indexed by qubit count 1..5 (index 0 unused).
  double diagonal[6];  // Same, for the diagonal kernel.
  double beyond_five;  // Growth factor per qubit past 5.
};
constexpr KernelCosts kScalarSerialCosts = {
    {0.0, 1.0, 1.8, 4.2, 7.6, 15.2}, {0.0, 1.05, 1.2, 1.35, 1.5, 3.0}, 2.0};
constexpr KernelCosts kScalarParallelCosts = {
    {0.0, 1.0, 1.0, 1.3, 2.1, 4.2}, {0.0, 1.0, 1.0, 1.05, 1.1, 2.2}, 2.0};
constexpr KernelCosts kSimdSerialCosts = {
    {0.0, 1.0, 1.3, 1.85, 3.3, 6.0}, {0.0, 0.95, 0.95, 0.95, 0.95, 0.95},
    2.1};
constexpr KernelCosts kSimdParallelCosts = {
    {0.0, 1.0, 1.07, 1.17, 1.35, 1.55}, {0.0, 0.95, 0.95, 0.95, 0.95, 0.95},
    1.8};

// The cost table for the active kernel backend and thread mode.
const KernelCosts& CostsFor(bool parallel) {
  if (ActiveKernelBackend() == KernelBackend::kSimd) {
    return parallel ? kSimdParallelCosts : kSimdSerialCosts;
  }
  return parallel ? kScalarParallelCosts : kScalarSerialCosts;
}

// Estimated cost of applying `matrix` once, as a multiple of one 1-qubit
// gate pass.
double EstimatedCost(const Matrix& matrix, const KernelCosts& costs) {
  const int qubits = Log2(matrix.rows());
  const bool is_diagonal = matrix.IsDiagonal(kStructureTolerance);
  const double* table = is_diagonal ? costs.diagonal : costs.dense;
  if (qubits <= 5) return table[qubits];
  return table[5] * std::pow(costs.beyond_five, qubits - 5);
}

// True if kernels on an n-qubit state will run on several threads.
bool UsesParallelKernels(int number_of_qubits) {
#ifdef _OPENMP
  return omp_get_max_threads() > 1 && number_of_qubits >= 15;
#else
  (void)number_of_qubits;
  return false;
#endif
}

}  // namespace

std::vector<std::vector<int>> Converter::ScheduleLayers(
    const std::vector<std::unique_ptr<Operation>>& operations,
    int number_of_qubits) {
  // last_layer[q]: layer of the latest operation on qubit q so far.
  std::vector<int> last_layer(static_cast<std::size_t>(number_of_qubits), -1);
  std::vector<std::vector<int>> layers;
  for (std::size_t index = 0; index < operations.size(); ++index) {
    int layer = 0;
    for (int qubit : operations[index]->qubits()) {
      layer = std::max(layer, last_layer[static_cast<std::size_t>(qubit)] + 1);
    }
    // A paused operation must also run after everything inserted before
    // it on other qubits, so it gets a layer after all of them.
    if (operations[index]->pause_after()) {
      layer = std::max(layer, static_cast<int>(layers.size()));
    }
    for (int qubit : operations[index]->qubits()) {
      last_layer[static_cast<std::size_t>(qubit)] = layer;
    }
    if (static_cast<std::size_t>(layer) >= layers.size()) {
      layers.resize(static_cast<std::size_t>(layer) + 1);
    }
    layers[static_cast<std::size_t>(layer)].push_back(static_cast<int>(index));

    // A pause is a full barrier: later operations start after it on
    // every qubit, matching the diagram and the insertion order.
    if (operations[index]->pause_after()) {
      const int barrier = *std::max_element(last_layer.begin(),
                                            last_layer.end());
      std::fill(last_layer.begin(), last_layer.end(), barrier);
    }
  }

  // Within a layer, the operation touching the lowest qubit runs first.
  auto lowest_qubit = [&operations](int index) {
    const std::vector<int>& qubits =
        operations[static_cast<std::size_t>(index)]->qubits();
    return *std::min_element(qubits.begin(), qubits.end());
  };
  for (std::vector<int>& layer : layers) {
    std::stable_sort(layer.begin(), layer.end(),
                     [&lowest_qubit](int left, int right) {
                       return lowest_qubit(left) < lowest_qubit(right);
                     });
  }
  return layers;
}

CompiledCircuit Converter::Compile(
    const std::vector<std::unique_ptr<Operation>>& operations,
    int number_of_qubits) const {
  CompiledCircuit circuit;
  circuit.number_of_qubits = number_of_qubits;
  circuit.number_of_source_operations = static_cast<int>(operations.size());
  circuit.layers = ScheduleLayers(operations, number_of_qubits);

  auto label_of = [&operations](int index) {
    const Operation& operation = *operations[static_cast<std::size_t>(index)];
    return operation.Label() + " q" + JoinQubits(operation.qubits());
  };

  // Emits a finished block as a step, or drops it if it is the identity
  // (never when it carries a pause, which must stay observable).
  auto emit = [&](PendingBlock finished, bool pause_after) {
    std::sort(finished.source_operations.begin(),
              finished.source_operations.end());
    std::vector<std::string> labels;
    for (int index : finished.source_operations) {
      labels.push_back(label_of(index));
    }
    if (options_.drop_identities && !pause_after &&
        finished.matrix.IsIdentity(kStructureTolerance)) {
      circuit.dropped_labels.insert(circuit.dropped_labels.end(),
                                    labels.begin(), labels.end());
      return;
    }
    CompiledStep step;
    step.qubits = std::move(finished.qubits);
    step.source_operations = std::move(finished.source_operations);
    step.source_labels = std::move(labels);
    step.layer = finished.layer;
    step.pause_after = pause_after;
    if (options_.use_diagonal_kernel &&
        finished.matrix.IsDiagonal(kStructureTolerance)) {
      step.type = CompiledStep::Type::kDiagonal;
      for (std::size_t i = 0; i < finished.matrix.rows(); ++i) {
        step.diagonal.push_back(finished.matrix(i, i));
      }
    } else {
      step.type = CompiledStep::Type::kUnitary;
      step.matrix = std::move(finished.matrix);
    }
    circuit.steps.push_back(std::move(step));
  };

  std::vector<PendingBlock> open_blocks;  // Disjoint qubit sets.

  const KernelCosts& costs = CostsFor(UsesParallelKernels(number_of_qubits));
  auto cost_of = [&costs](const Matrix& matrix) {
    return EstimatedCost(matrix, costs);
  };

  // Emits every open block that shares a qubit with `qubits`.
  auto flush_overlapping = [&](const std::vector<int>& qubits) {
    std::vector<PendingBlock> remaining;
    for (PendingBlock& block : open_blocks) {
      if (Overlaps(block.qubits, qubits)) {
        emit(std::move(block), false);
      } else {
        remaining.push_back(std::move(block));
      }
    }
    open_blocks = std::move(remaining);
  };

  // Emits every open block; the one at `pause_index` (if any) goes last
  // and carries the pause.
  auto flush_all = [&](std::size_t pause_index) {
    for (std::size_t i = 0; i < open_blocks.size(); ++i) {
      if (i != pause_index) emit(std::move(open_blocks[i]), false);
    }
    if (pause_index < open_blocks.size()) {
      emit(std::move(open_blocks[pause_index]), true);
    }
    open_blocks.clear();
  };
  const std::size_t kNoPause = static_cast<std::size_t>(-1);

  for (std::size_t layer = 0; layer < circuit.layers.size(); ++layer) {
    for (int index : circuit.layers[layer]) {
      const Operation& operation =
          *operations[static_cast<std::size_t>(index)];

      if (operation.kind() != OperationKind::kGate) {
        // Measurements and expectation values end the blocks on their
        // qubits; a pause ends every block so the paused state is exact.
        if (operation.pause_after()) {
          flush_all(kNoPause);
        } else {
          flush_overlapping(operation.qubits());
        }
        CompiledStep step;
        step.type = operation.kind() == OperationKind::kMeasurement
                        ? CompiledStep::Type::kMeasurement
                        : CompiledStep::Type::kExpectationValue;
        step.qubits = operation.qubits();
        step.operation = &operation;
        step.source_operations = {index};
        step.source_labels = {label_of(index)};
        step.layer = static_cast<int>(layer);
        step.pause_after = operation.pause_after();
        circuit.steps.push_back(std::move(step));
        continue;
      }

      const Gate& gate = static_cast<const Gate&>(operation);
      // Qubits of the gate plus every open block it touches.
      std::vector<int> combined_qubits = Sorted(gate.qubits());
      for (const PendingBlock& block : open_blocks) {
        if (Overlaps(block.qubits, gate.qubits())) {
          combined_qubits = SortedUnion(combined_qubits, block.qubits);
        }
      }
      bool fuse = options_.fuse_gates &&
                  static_cast<int>(combined_qubits.size()) <=
                      options_.maximum_fused_qubits;

      // Candidate fused block: the touched blocks (disjoint, so their
      // order does not matter) followed by the new gate.
      PendingBlock merged;
      if (fuse) {
        merged.qubits = combined_qubits;
        merged.matrix =
            Matrix::Identity(std::size_t{1} << combined_qubits.size());
        double separate_cost = cost_of(gate.matrix());
        for (const PendingBlock& block : open_blocks) {
          if (!Overlaps(block.qubits, gate.qubits())) continue;
          merged.matrix =
              EmbedMatrix(block.matrix, block.qubits, combined_qubits) *
              merged.matrix;
          separate_cost += cost_of(block.matrix);
        }
        merged.matrix =
            EmbedMatrix(gate.matrix(), gate.qubits(), combined_qubits) *
            merged.matrix;
        // Keep the blocks apart if one big pass would cost more than
        // applying them (and the gate) separately.
        if (options_.cost_based_fusion &&
            cost_of(merged.matrix) > separate_cost + 1e-9) {
          fuse = false;
        }
      }

      if (fuse) {
        std::vector<PendingBlock> remaining;
        for (PendingBlock& block : open_blocks) {
          if (Overlaps(block.qubits, gate.qubits())) {
            merged.source_operations.insert(merged.source_operations.end(),
                                            block.source_operations.begin(),
                                            block.source_operations.end());
          } else {
            remaining.push_back(std::move(block));
          }
        }
        open_blocks = std::move(remaining);
      } else {
        flush_overlapping(gate.qubits());
        merged.qubits = Sorted(gate.qubits());
        merged.matrix =
            EmbedMatrix(gate.matrix(), gate.qubits(), merged.qubits);
      }
      merged.source_operations.push_back(index);
      merged.layer = static_cast<int>(layer);
      open_blocks.push_back(std::move(merged));

      if (gate.pause_after()) {
        flush_all(open_blocks.size() - 1);
      } else if (!options_.fuse_gates) {
        flush_all(kNoPause);
      }
    }
  }
  flush_all(kNoPause);
  return circuit;
}

void Converter::ApplyStep(const CompiledStep& step, QuantumState* state) {
  switch (step.type) {
    case CompiledStep::Type::kUnitary:
      ApplyMatrix(step.matrix, step.qubits, state);
      return;
    case CompiledStep::Type::kDiagonal:
      ApplyDiagonal(step.diagonal, step.qubits, state);
      return;
    case CompiledStep::Type::kMeasurement:
    case CompiledStep::Type::kExpectationValue:
      QUANTUM_CHECK(false,
                    "ApplyStep handles only unitary and diagonal steps; "
                    "measurements are run by the simulator");
  }
}

Matrix Converter::EmbedMatrix(const Matrix& matrix,
                              const std::vector<int>& matrix_qubits,
                              const std::vector<int>& block_qubits) {
  const std::size_t block_size = block_qubits.size();
  const std::size_t matrix_size = matrix_qubits.size();
  QUANTUM_CHECK(matrix.rows() == (std::size_t{1} << matrix_size),
                "EmbedMatrix: matrix does not match its qubit list");

  // For each block position, the position of that qubit in matrix_qubits,
  // or matrix_size if the matrix does not act on it.
  std::vector<std::size_t> matrix_position(block_size, matrix_size);
  std::size_t found = 0;
  for (std::size_t j = 0; j < block_size; ++j) {
    for (std::size_t m = 0; m < matrix_size; ++m) {
      if (matrix_qubits[m] == block_qubits[j]) {
        matrix_position[j] = m;
        ++found;
      }
    }
  }
  QUANTUM_CHECK(found == matrix_size,
                "EmbedMatrix: block must contain every matrix qubit");

  const std::size_t dimension = std::size_t{1} << block_size;
  Matrix embedded(dimension, dimension);
  for (std::size_t row = 0; row < dimension; ++row) {
    for (std::size_t column = 0; column < dimension; ++column) {
      bool spectators_match = true;
      std::size_t local_row = 0;
      std::size_t local_column = 0;
      for (std::size_t j = 0; j < block_size; ++j) {
        const std::size_t shift = block_size - 1 - j;
        const std::size_t row_bit = (row >> shift) & 1U;
        const std::size_t column_bit = (column >> shift) & 1U;
        if (matrix_position[j] == matrix_size) {
          // Identity on qubits the matrix does not touch.
          if (row_bit != column_bit) spectators_match = false;
          continue;
        }
        const std::size_t local_shift = matrix_size - 1 - matrix_position[j];
        local_row |= row_bit << local_shift;
        local_column |= column_bit << local_shift;
      }
      if (spectators_match) {
        embedded(row, column) = matrix(local_row, local_column);
      }
    }
  }
  return embedded;
}

std::string CompiledCircuit::Summary() const {
  std::string text = "Compiled " +
                     std::to_string(number_of_source_operations) +
                     " operation(s) on " + std::to_string(number_of_qubits) +
                     " qubit(s) into " + std::to_string(steps.size()) +
                     " step(s) across " + std::to_string(layers.size()) +
                     " layer(s)\n";
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const CompiledStep& step = steps[i];
    std::string description;
    switch (step.type) {
      case CompiledStep::Type::kUnitary: {
        const std::string size = std::to_string(step.matrix.rows());
        description = "unitary " + size + "x" + size;
        break;
      }
      case CompiledStep::Type::kDiagonal:
        description = "diagonal x" + std::to_string(step.diagonal.size());
        break;
      case CompiledStep::Type::kMeasurement:
        description = "measurement";
        break;
      case CompiledStep::Type::kExpectationValue:
        description = "expectation";
        break;
    }
    description += " on q[" + JoinQubits(step.qubits) + "]";

    std::string sources;
    for (std::size_t s = 0; s < step.source_labels.size(); ++s) {
      sources += (s > 0 ? ", " : "") + step.source_labels[s];
    }
    std::string line = "  step " + std::to_string(i) + "  layer " +
                       std::to_string(step.layer) + "  " + description;
    if (line.size() < 46) line.resize(46, ' ');
    text += line + " <- " + sources +
            (step.pause_after ? "  [pause]" : "") + "\n";
  }
  if (!dropped_labels.empty()) {
    text += "  dropped (multiplied to identity): ";
    for (std::size_t i = 0; i < dropped_labels.size(); ++i) {
      text += (i > 0 ? ", " : "") + dropped_labels[i];
    }
    text += "\n";
  }
  return text;
}

}  // namespace quantum
