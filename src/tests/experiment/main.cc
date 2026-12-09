// Tests for the experiment file language: expressions, the parser (.nqs
// and OpenQASM 2/3), the builder (loops, custom gates, modifiers,
// problems, anneal blocks, sweeps) and the exporters.
//
// Build and run:  make tests/experiment && ./build/debug/bin/tests/experiment
// All test programs:  make test

#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "app/builder.h"
#include "app/exporters.h"
#include "app/expression.h"
#include "app/parser.h"
#include "simulator_backend/common.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/quantum_simulator.h"
#include "simulator_backend/qubit.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using neqsim::BuildExperiment;
using neqsim::BuiltExperiment;
using neqsim::Experiment;
using neqsim::ParseExperiment;
using testing::MaximumDifference;
using testing::TestContext;

// Parses `source`, which must be valid.
Experiment Parse(const std::string& source) {
  neqsim::ParseOutcome outcome = ParseExperiment(source);
  if (!outcome.experiment) {
    throw std::runtime_error("Unexpected parse error: " +
                             outcome.diagnostics.front().message);
  }
  return std::move(*outcome.experiment);
}

// Builds and runs the first sweep point of `source`; returns the state.
QuantumState FinalState(const std::string& source,
                        const neqsim::BuildOptions& options = {}) {
  const Experiment experiment = Parse(source);
  BuiltExperiment built = BuildExperiment(
      experiment, neqsim::ExpandSweeps(experiment).front(), options);
  while (built.simulator->RunCircuit() == RunStatus::kPaused) {
  }
  return built.simulator->state();
}

// The first error the parser or builder reports for `source`, as
// "line:column: message", or "" if there is none.
std::string FirstError(const std::string& source) {
  const neqsim::ParseOutcome outcome = ParseExperiment(source);
  if (!outcome.experiment) {
    const neqsim::Diagnostic& diagnostic = outcome.diagnostics.front();
    return std::to_string(diagnostic.location.line) + ":" +
           std::to_string(diagnostic.location.column) + ": " +
           diagnostic.message;
  }
  try {
    BuildExperiment(*outcome.experiment,
                    neqsim::ExpandSweeps(*outcome.experiment).front());
  } catch (const neqsim::ParseError& error) {
    return std::to_string(error.location().line) + ":" +
           std::to_string(error.location().column) + ": " + error.what();
  }
  return "";
}

double Evaluate(const std::string& expression) {
  const Experiment experiment =
      Parse("neqsim 1\nconst value = " + expression + "\n");
  const neqsim::Environment environment;
  return experiment.constants.front().second.EvaluateReal(environment);
}

void TestExpressions(TestContext& test) {
  test.ExpectNear(Evaluate("1 + 2 * 3"), 7, 1e-15, "Precedence");
  test.ExpectNear(Evaluate("2 ^ 3 ^ 2"), 512, 1e-9,
                  "Power is right-associative");
  test.ExpectNear(Evaluate("-2 ^ 2"), -4, 1e-15,
                  "Unary minus binds looser than ^");
  test.ExpectNear(Evaluate("2 ** 10"), 1024, 1e-12, "** is power");
  test.ExpectNear(Evaluate("pi / 4"), kPi / 4, 1e-15, "pi");
  test.ExpectNear(Evaluate("sqrt(2) * cos(pi / 4)"), 1, 1e-15, "Functions");
  test.ExpectNear(Evaluate("piecewise(0.25, 0, 0, 0.5, 1, 1, 1)"), 0.5, 1e-15,
                  "piecewise interpolates");
  test.ExpectNear(Evaluate("abs(3 + 4im)"), 5, 1e-15, "Imaginary literals");
  test.ExpectNear(Evaluate("max(1, 7, 3)"), 7, 0, "max");
  const std::string error =
      FirstError("neqsim 1\nqubits 1\ncircuit {\n  rx(theta) q[0]\n}\n");
  test.Expect(error.rfind("4:6:", 0) == 0 &&
                  error.find("Unknown name 'theta'") != std::string::npos,
              "Unknown names are reported where they appear (got " + error +
                  ")");
}

void TestParserErrors(TestContext& test) {
  struct Case {
    const char* source;
    const char* location;
    const char* fragment;
  };
  const Case cases[] = {
      {"qubits 2\n", "1:1:", "starts with 'neqsim 1'"},
      {"neqsim 9\n", "1:8:", "format version 9"},
      {"neqsim 1\nqubit 2\n", "2:1:", "Unknown statement 'qubit'"},
      {"neqsim 1\nqubits 2\ncircuit {\n  h q[0]\n", "5:1:", "never closed"},
      {"neqsim 1\nqubits 2\ncircuit {\n  h q[0] q[1]\n}\n", "4:10:",
       "Unexpected"},
      {"neqsim 1\nqubits 2\ncircuit {\n  cx q[0], q[2]\n}\n", "4:12:",
       "out of range"},
      {"neqsim 1\nqubits 2\ncircuit {\n  cx q[0]\n}\n", "4:3:",
       "acts on 2 qubits but 1 is given"},
      {"neqsim 1\nqubits 2\ncircuit {\n  frob q[0]\n}\n", "4:3:",
       "Unknown gate 'frob'"},
      {"neqsim 1\nqubits 1\nunitary U2 = [[1, 1], [0, 1]]\n"
       "circuit {\n  U2 q[0]\n}\n",
       "3:1:", "not unitary"},
      {"neqsim 1\nqubits 2 init |01+>\n", "2:15:", "has 3 qubits"},
      {"neqsim 1\nqubits 2\ncircuit {\n  pause\n}\n", "4:3:",
       "needs an operation before it"},
  };
  for (const Case& entry : cases) {
    const std::string error = FirstError(entry.source);
    test.Expect(error.rfind(entry.location, 0) == 0 &&
                    error.find(entry.fragment) != std::string::npos,
                std::string("Error at ") + entry.location + " mentioning '" +
                    entry.fragment + "' (got: " + error + ")");
  }
}

void TestCircuitStatements(TestContext& test) {
  // Loops, broadcast and both statement terminators.
  const Experiment loops = Parse(
      "neqsim 1\nqubits 4\ncircuit {\n  for i in [0:3] { h q[i]; }\n"
      "  for int k in [0:2:2] { cx q[k], q[k+1] }\n  x q\n}\n");
  BuiltExperiment built = BuildExperiment(loops, {});
  test.Expect(built.simulator->number_of_operations() == 4 + 2 + 4,
              "Loops and register broadcast expand to 10 operations");
  // Stepping options pause an anneal that has no pause_every of its own.
  const Experiment anneal_source = Parse(
      "neqsim 1\nproblem maxcut { edge 0, 1 }\nanneal { time = 2; steps = 40 }\n");
  neqsim::BuildOptions stepping;
  stepping.anneal_stops = 10;
  test.Expect(BuildExperiment(anneal_source, {}).pause_labels.empty() &&
                  BuildExperiment(anneal_source, {}, stepping).pause_labels.size() == 9,
              "Anneal stops pause every 4 of 40 steps only when stepping");
  test.Expect(built.loops.size() == 2 && built.loops[0].variable == "i" &&
                  built.loops[0].passes.size() == 4 &&
                  built.loops[0].passes[1] == std::pair<int, int>(1, 2) &&
                  built.loops[1].values == std::vector<double>({0.0, 2.0}) &&
                  built.loops[1].passes[1] == std::pair<int, int>(5, 6),
              "Outermost loops record the operations of each pass");
  test.Expect(built.origins.size() == 10 &&
                  built.origins[0].location.line == 4 &&
                  built.origins[9].location.line == 6,
              "Every operation records its source line");

  // A composite gate equals its body.
  const QuantumState composite = FinalState(
      "neqsim 1\nqubits 2\ngate bell a, b { h a; cx a, b }\n"
      "circuit {\n  bell q[0], q[1]\n}\n");
  const QuantumState inline_gates = FinalState(
      "neqsim 1\nqubits 2\ncircuit {\n  h q[0]\n  cx q[0], q[1]\n}\n");
  // The builder keeps a call's parts, placed on the simulator's qubits,
  // for drawing it expanded; modified calls and plain gates have none.
  const Experiment parts_source = Parse(
      "neqsim 1\nqubits 3\ngate bell a, b { h a; cx a, b }\n"
      "circuit {\n  bell q[2], q[0]\n  inv @ bell q[0], q[1]\n  x q[1]\n}\n");
  const BuiltExperiment with_parts = BuildExperiment(parts_source, {});
  const auto& parts = with_parts.origins[0].parts;
  test.Expect(parts.size() == 2 && parts[0].name() == "H" &&
                  parts[0].qubits() == std::vector<int>{2} &&
                  parts[1].qubits() == std::vector<int>({2, 0}),
              "A custom gate call records its parts on the called qubits");
  test.Expect(with_parts.origins[1].parts.empty() &&
                  with_parts.origins[2].parts.empty(),
              "Modified calls and built-in gates record no parts");

  test.Expect(MaximumDifference(composite.amplitudes(),
                                inline_gates.amplitudes()) < 1e-14,
              "A gate definition equals its body");

  const QuantumState parameterized = FinalState(
      "neqsim 1\nqubits 1\ngate twist(a, b) t { rz(a) t; rx(b) t }\n"
      "circuit {\n  twist(0.3, 1.1) q[0]\n}\n");
  const QuantumState explicit_gates = FinalState(
      "neqsim 1\nqubits 1\ncircuit {\n  rz(0.3) q[0]\n  rx(1.1) q[0]\n}\n");
  test.Expect(MaximumDifference(parameterized.amplitudes(),
                                explicit_gates.amplitudes()) < 1e-14,
              "Gate parameters bind to their arguments");

  const QuantumState unitary = FinalState(
      "neqsim 1\nqubits 1\nunitary hadamard = [[1/sqrt(2), 1/sqrt(2)], "
      "[1/sqrt(2), -1/sqrt(2)]]\ncircuit {\n  hadamard q[0]\n}\n");
  const QuantumState hadamard =
      FinalState("neqsim 1\nqubits 1\ncircuit {\n  h q[0]\n}\n");
  test.Expect(MaximumDifference(unitary.amplitudes(),
                                hadamard.amplitudes()) < 1e-15,
              "A unitary definition acts as its matrix");

  const QuantumState modifiers = FinalState(
      "neqsim 1\nqubits 2 init |1+>\ncircuit {\n  ctrl @ rz(0.4) q[0], q[1]\n"
      "  inv @ s q[1]\n  ctrl(1) @ inv @ t q[0], q[1]\n}\n");
  const QuantumState expanded = FinalState(
      "neqsim 1\nqubits 2 init |1+>\ncircuit {\n  crz(0.4) q[0], q[1]\n"
      "  sdg q[1]\n  ctrl @ tdg q[0], q[1]\n}\n");
  test.Expect(MaximumDifference(modifiers.amplitudes(),
                                expanded.amplitudes()) < 1e-14,
              "ctrl @ and inv @ modifiers");

  const QuantumState ket = FinalState("neqsim 1\nqubits 3 init |1-0>\n");
  test.ExpectNear(std::norm(ket.amplitudes()[0b100]), 0.5, 1e-15,
                  "init |1-0> places each qubit's state");
}

void TestOpenQasm(TestContext& test) {
  const Experiment qasm2 = Parse(
      "OPENQASM 2.0;\ninclude \"qelib1.inc\";\nqreg q[2];\ncreg c[2];\n"
      "u2(0, pi) q[0];\ncx q[0],q[1];\nmeasure q -> c;\n");
  BuiltExperiment built = BuildExperiment(qasm2, {});
  test.Expect(built.final_measure_qubits == std::vector<int>{0, 1} &&
                  built.shots == 1024,
              "OpenQASM 2: trailing measurements become a sampled readout");
  while (built.simulator->RunCircuit() == RunStatus::kPaused) {
  }
  test.ExpectNear(built.simulator->state().Probability(3), 0.5, 1e-14,
                  "OpenQASM 2: u2(0, π) is a Hadamard; Bell state");

  const QuantumState qasm3 = FinalState(
      "OPENQASM 3;\ninclude \"stdgates.inc\";\nqubit[3] q;\nbit[3] c;\n"
      "h q[0];\nfor int i in [0:1] { cx q[i], q[i + 1]; }\nc = measure q;\n");
  test.ExpectNear(qasm3.Probability(0) + qasm3.Probability(7), 1.0, 1e-14,
                  "OpenQASM 3: loops and typed declarations; GHZ state");
}

void TestProblemsAndAnneal(TestContext& test) {
  const std::filesystem::path directory =
      std::filesystem::temp_directory_path() / "neqsim_experiment_tests";
  std::filesystem::create_directories(directory);
  {
    std::ofstream edges(directory / "square.txt");
    edges << "# a 4-cycle\n0 1\n1 2\n2 3 1.0\n3 0\n";
  }
  neqsim::BuildOptions options;
  options.base_directory = directory.string();
  const Experiment from_file = Parse(
      "neqsim 1\nproblem maxcut { edges \"square.txt\" }\n"
      "anneal { time = 4 }\n");
  BuiltExperiment built = BuildExperiment(from_file, {}, options);
  test.Expect(built.problem && built.problem->number_of_spins() == 4 &&
                  built.problem->couplings().size() == 4,
              "Edge files load relative to the experiment");
  test.ExpectNear(built.problem->FindGroundStates().energy, -4, 1e-12,
                  "MaxCut of a 4-cycle cuts all 4 edges");
  test.Expect(built.simulator->number_of_qubits() == 4 &&
                  built.schedule->number_of_steps == 40,
              "Anneal creates the register; 10 steps per unit time by "
              "default");

  const Experiment ising = Parse(
      "neqsim 1\nconst J = -1\nproblem ising {\n  for i in [0:3] {\n"
      "    coupling i, i + 1, J\n  }\n  field 0, 0.5\n  offset 2\n}\n"
      "anneal { time = 2; steps = 30; trotter = 1; A(s) = (1 - s)^2; "
      "B(s) = s }\n");
  BuiltExperiment chain = BuildExperiment(ising, {});
  test.Expect(chain.problem->number_of_spins() == 5 &&
                  chain.problem->couplings().size() == 4,
              "Problem loops expand");
  test.ExpectNear(chain.problem->Energy(std::size_t{0}), -4 + 0.5 + 2, 1e-12,
                  "Fields, couplings and offset reach the problem");
  test.ExpectNear(chain.schedule->driver_strength(0.5), 0.25, 1e-15,
                  "A(s) is the file's formula");
  test.Expect(chain.schedule->trotter_order == TrotterOrder::kFirst &&
                  chain.schedule->number_of_steps == 30,
              "Trotter order and step count");

  const Experiment qubo = Parse(
      "neqsim 1\nproblem qubo {\n  entry 0, 0, -1\n  entry 1, 1, -1\n"
      "  entry 0, 1, 2\n}\nanneal\n");
  BuiltExperiment qubo_built = BuildExperiment(qubo, {});
  test.ExpectNear(qubo_built.problem->Energy(std::vector<int>{1, 1}), 0,
                  1e-12, "QUBO energy of x = (1, 1) is -1 - 1 + 2");
  test.ExpectNear(qubo_built.problem->Energy(std::vector<int>{1, 0}), -1,
                  1e-12, "QUBO energy of x = (1, 0) is -1");

  const Experiment glass = Parse(
      "neqsim 1\nproblem spinglass { spins 5; seed 3; fields 0.2 }\n"
      "anneal { pause_every = 25 }\n");
  BuiltExperiment glass_a = BuildExperiment(glass, {});
  BuiltExperiment glass_b = BuildExperiment(glass, {});
  test.ExpectNear(glass_a.problem->Energy(std::size_t{9}),
                  glass_b.problem->Energy(std::size_t{9}), 0,
                  "A seeded spin glass is the same every time");
  test.Expect(glass_a.pause_labels.size() == 3,
              "pause_every adds labelled pauses (100 steps / 25)");
}

void TestSweeps(TestContext& test) {
  const Experiment experiment = Parse(
      "neqsim 1\nqubits 1\nsweep a in [1, 2]\nsweep b in [0:0.5:1]\n"
      "circuit {\n  rx(a * b) q[0]\n}\n");
  const std::vector<neqsim::SweepPoint> points =
      neqsim::ExpandSweeps(experiment);
  test.Expect(points.size() == 6, "Sweeps expand to every combination");
  test.Expect(points[1][0].second == 1 && points[1][1].second == 0.5 &&
                  points[3][0].second == 2,
              "The first sweep varies slowest");
  BuiltExperiment built = BuildExperiment(experiment, points[5]);
  const Gate& gate =
      static_cast<const Gate&>(*built.simulator->operations()[0]);
  test.ExpectNear(gate.parameters()[0], 2.0, 1e-15,
                  "Sweep variables reach expressions");
}

void TestExportRoundTrip(TestContext& test) {
  const std::string source =
      "neqsim 1\nqubits 3 init |+01>\nunitary w = [[0, 1im], [1im, 0]]\n"
      "circuit {\n  iswap q[0], q[1]\n  rzz(0.7) q[1], q[2]\n"
      "  ctrl(2) @ rx(0.3) q[0], q[1], q[2]\n  inv @ u(0.1, 0.2, 0.3) q[2]\n"
      "  w q[0]\n  sx q[1]\n}\n";
  BuiltExperiment built = BuildExperiment(Parse(source), {});
  const QuantumState expected = FinalState(source);

  const std::string flat = neqsim::ExportNeqsim(built);
  test.Expect(MaximumDifference(FinalState(flat).amplitudes(),
                                expected.amplitudes()) < 1e-12,
              "Exported .nqs reproduces the state");

  bool refused = false;
  try {
    neqsim::ExportOpenQasm3(built);
  } catch (const std::runtime_error&) {
    refused = true;
  }
  test.Expect(refused, "OpenQASM export refuses matrix-defined gates");

  // The measurement is mid-circuit: OpenQASM import treats trailing
  // measurements as the final readout instead.
  const std::string qasm_source =
      "neqsim 1\nqubits 3 init |+01>\ncircuit {\n  iswap q[0], q[1]\n"
      "  rzz(0.7) q[1], q[2]\n  ctrl(2) @ rx(0.3) q[0], q[1], q[2]\n"
      "  inv @ u(0.1, 0.2, 0.3) q[2]\n  measure q[0]\n  sx q[1]\n}\n"
      "run { seed = 4 }\n";
  BuiltExperiment qasm_built = BuildExperiment(Parse(qasm_source), {});
  const std::string qasm = neqsim::ExportOpenQasm3(qasm_built);
  test.Expect(qasm.find("gate iswap") != std::string::npos &&
                  qasm.find("ctrl(2) @ rx") != std::string::npos,
              "OpenQASM export defines iswap and keeps modifiers");
  neqsim::BuildOptions seeded;
  seeded.seed_override = 4;
  test.Expect(MaximumDifference(FinalState(qasm, seeded).amplitudes(),
                                FinalState(qasm_source).amplitudes()) < 1e-12,
              "Exported OpenQASM 3 reproduces the state, including a "
              "mid-circuit measurement");
}

constexpr testing::TestCase kTestCases[] = {
    {"Expressions", TestExpressions},
    {"Parser errors in place", TestParserErrors},
    {"Circuit statements", TestCircuitStatements},
    {"OpenQASM 2 and 3", TestOpenQasm},
    {"Problems and anneal blocks", TestProblemsAndAnneal},
    {"Sweeps", TestSweeps},
    {"Export round trips", TestExportRoundTrip},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Experiment files",
                                        quantum::kTestCases);
}
