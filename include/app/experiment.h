// The parsed form of an experiment file (.nqs) or OpenQASM program: a tree
// of statements whose expressions are evaluated later, when the experiment
// is built for one point of its sweeps (builder.h).
//
// See docs/nqs_format.md for the language this represents.

#ifndef NEQSIM_APP_EXPERIMENT_H_
#define NEQSIM_APP_EXPERIMENT_H_

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "app/expression.h"
#include "app/lexer.h"

namespace neqsim {

// A qubit operand: `q[i + 1]`, or a whole register `q` (index unset).
struct QubitReference {
  std::string register_name;
  std::optional<Expression> index;
  SourceLocation location;
};

// One factor of a Pauli product: the Z of Z3, or of Z[i].
struct PauliFactor {
  char pauli = 'Z';  // X, Y or Z.
  Expression qubit;  // Index in the register.
};

// coefficient * product of factors, e.g. -0.5 Z0 Z1.
struct PauliTermSpec {
  Expression coefficient;
  std::vector<PauliFactor> factors;
  SourceLocation location;
};

// A sum of Pauli terms with an optional display label.
struct PauliSumSpec {
  std::string label;
  std::vector<PauliTermSpec> terms;
  SourceLocation location;
};

// One statement inside a circuit block, gate body or loop.
struct Statement {
  enum class Kind {
    kGateCall,  // name(arguments) qubits, with optional ctrl/inv modifiers.
    kPause,     // pause "label"
    kMeasure,   // measure qubits (collapses; mid-circuit)
    kExpect,    // expect <Pauli sum> (non-collapsing)
    kFor,       // for variable in [start:step:end] { body }
    kBarrier,   // barrier (no effect on the simulation)
  };

  Kind kind = Kind::kGateCall;
  SourceLocation location;
  int length = 1;  // Characters of the statement's first token.

  // kGateCall.
  std::string name;
  std::vector<Expression> arguments;
  std::vector<QubitReference> qubits;  // Also kMeasure.
  int control_count = 0;               // ctrl @ / ctrl(n) @ modifiers.
  bool inverse = false;                // inv @ modifier.

  // kPause.
  std::string label;

  // kExpect.
  PauliSumSpec observable;

  // kFor.
  std::string variable;
  Expression start;
  Expression step;
  Expression end;
  std::vector<Statement> body;
};

// gate name(parameters) qubit_names { body } — a reusable composite gate.
struct GateDefinition {
  std::string name;
  std::vector<std::string> parameters;
  std::vector<std::string> qubit_names;
  std::vector<Statement> body;
  SourceLocation location;
};

// unitary name = [[...], [...]] — a gate from an explicit matrix.
struct UnitaryDefinition {
  std::string name;
  std::vector<std::vector<Expression>> rows;
  SourceLocation location;
};

// One line of a problem block (or a loop of them).
struct ProblemEntry {
  enum class Kind {
    kField,      // field i, h
    kCoupling,   // coupling i, j, J
    kOffset,     // offset c
    kEdge,       // edge i, j [, w]           (maxcut)
    kEdgesFile,  // edges "file"              (maxcut; lines "i j [w]")
    kEntry,      // entry i, j, q             (qubo)
    kMatrix,     // matrix "file"             (qubo; whitespace/comma grid)
    kNumbers,    // numbers a, b, c, ...      (partition)
    kSpins,      // spins n                   (spinglass)
    kSeed,       // seed k                    (spinglass)
    kFields,     // fields sigma              (spinglass: random fields)
    kFor,        // for i in [a:b] { entries }
  };
  Kind kind = Kind::kField;
  std::vector<Expression> arguments;
  std::string path;
  SourceLocation location;
  std::string variable;  // kFor.
  Expression start;
  Expression step;
  Expression end;
  std::vector<ProblemEntry> body;
};

struct ProblemSpec {
  enum class Kind { kNone, kIsing, kMaxCut, kQubo, kPartition, kSpinGlass };
  Kind kind = Kind::kNone;
  std::vector<ProblemEntry> entries;
  SourceLocation location;
};

// anneal { time = T; steps = M; trotter = 2; A(s) = ...; B(s) = ... }
struct AnnealSpec {
  std::optional<Expression> time;
  std::optional<Expression> steps;
  std::optional<Expression> steps_per_unit_time;
  std::optional<Expression> trotter_order;
  std::optional<Expression> pause_every;
  std::optional<Expression> driver;   // A(s); a function of s.
  std::optional<Expression> problem;  // B(s); a function of s.
  SourceLocation location;
};

// A circuit block or an anneal block, in program order.
struct ProgramPart {
  bool is_anneal = false;
  std::vector<Statement> statements;  // Circuit block.
  AnnealSpec anneal;                  // Anneal block.
};

// sweep name in [v1, v2, ...] or in [start:step:end].
struct SweepSpec {
  std::string name;
  std::vector<Expression> values;
  bool is_range = false;
  Expression start;
  Expression step;
  Expression end;
  SourceLocation location;
};

// measure qubits shots N — sampled from the final state, no collapse.
struct FinalMeasureSpec {
  std::vector<QubitReference> qubits;
  std::optional<Expression> shots;
  SourceLocation location;
};

// run { seed = 42; threads = auto; backend = simd; fusion = 5 }
struct RunSettingsSpec {
  std::optional<Expression> seed;
  std::optional<Expression> threads;  // Unset = all cores.
  std::string backend = "auto";       // auto | simd | scalar
  std::optional<Expression> fusion;   // Largest fused block; 0 = off.
  SourceLocation location;
};

// A named qubit register: qubits N (register "q") or QASM qreg / qubit[N].
struct RegisterSpec {
  std::string name;
  Expression size;
  SourceLocation location;
};

struct Experiment {
  int format_version = 0;  // From `neqsim 1`; 0 for OpenQASM input.
  bool is_qasm = false;
  std::vector<RegisterSpec> registers;
  std::string initial_ket;  // Characters of |...>, or zero/plus/... keyword.
  SourceLocation initial_location;
  std::vector<std::pair<std::string, Expression>> constants;
  std::map<std::string, GateDefinition> gates;
  std::map<std::string, UnitaryDefinition> unitaries;
  std::vector<ProgramPart> program;
  ProblemSpec problem;
  std::vector<SweepSpec> sweeps;
  std::vector<PauliSumSpec> observables;  // observe ... (final state).
  std::optional<FinalMeasureSpec> final_measure;
  RunSettingsSpec settings;
  std::vector<std::string> report;  // Metrics to report; empty = default.
  std::string statistics_over;      // Sweep variable to aggregate over.

  // True if any part of the program is an anneal block.
  bool HasAnneal() const;
};

// A problem found while parsing or building, with where it is.
struct Diagnostic {
  enum class Severity { kError, kWarning };
  Severity severity = Severity::kError;
  SourceLocation location;
  int length = 1;
  std::string message;
};

}  // namespace neqsim

#endif  // NEQSIM_APP_EXPERIMENT_H_
