// Turns a parsed Experiment into a ready-to-run QuantumSimulator for one
// point of its sweeps: evaluates expressions, expands loops and custom
// gates, builds the annealing problem and schedule, and records where in
// the file each operation came from.

#ifndef NEQSIM_APP_BUILDER_H_
#define NEQSIM_APP_BUILDER_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/experiment.h"
#include "simulator_backend/annealing.h"
#include "simulator_backend/pauli_sum.h"
#include "simulator_backend/quantum_simulator.h"

namespace neqsim {

// Values of the sweep variables for one run, in sweep order.
using SweepPoint = std::vector<std::pair<std::string, double>>;

// Where an operation of the simulator came from.
struct OperationOrigin {
  SourceLocation location;  // The statement (or anneal block).
  int length = 1;
  bool from_anneal = false;
};

// An `expect` statement: a sum of single-term expectation values that the
// simulator records as it passes, plus a constant term.
struct ExpectGroup {
  std::string label;
  std::vector<std::pair<int, double>> parts;  // (result index, coefficient)
  double constant = 0.0;
  SourceLocation location;
};

struct BuiltExperiment {
  std::unique_ptr<quantum::QuantumSimulator> simulator;
  std::vector<OperationOrigin> origins;  // One per simulator operation.
  std::vector<std::string> pause_labels;  // In circuit order.
  // Each register's name and size, in qubit order (q[0] is qubit 0 of the
  // first register).
  std::vector<std::pair<std::string, int>> registers;

  std::optional<quantum::IsingProblem> problem;
  std::optional<quantum::AnnealingSchedule> schedule;

  std::vector<ExpectGroup> expect_groups;
  std::vector<std::pair<std::string, quantum::PauliSum>> observables;
  std::vector<int> final_measure_qubits;
  int shots = 0;

  std::optional<std::uint64_t> seed;  // Unset: chosen at random.
  int threads = 0;                    // 0: all cores.
  std::string backend = "auto";       // auto | simd | scalar.

  SweepPoint sweep_point;
  std::vector<std::string> report;
};

struct BuildOptions {
  // Directory that relative file names (edges "...", matrix "...") are
  // resolved against: the experiment file's folder.
  std::string base_directory = ".";
  // Multiplies the anneal step count; the convergence check uses 2.
  double steps_multiplier = 1.0;
  // Overrides the file's seed when set (reruns of a record).
  std::optional<std::uint64_t> seed_override;
  // Override the file's run settings when set.
  std::optional<int> threads_override;      // 0 = all cores.
  std::optional<std::string> backend_override;  // auto | simd | scalar.
};

// Every combination of sweep values, the first sweep varying slowest. An
// experiment without sweeps has one empty point. Throws ParseError for an
// empty or runaway range (more than 100,000 points).
std::vector<SweepPoint> ExpandSweeps(const Experiment& experiment);

// Builds the experiment at `point`. Throws ParseError, located at the
// statement responsible, for anything that cannot be built: an unknown
// gate, a qubit out of range, a non-unitary matrix, a missing file, ...
BuiltExperiment BuildExperiment(const Experiment& experiment,
                                const SweepPoint& point,
                                const BuildOptions& options = {});

// Names accepted as gates (built-in and OpenQASM aliases), lower case,
// for completion and highlighting.
std::vector<std::string> GateNames();

}  // namespace neqsim

#endif  // NEQSIM_APP_BUILDER_H_
