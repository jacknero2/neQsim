// Demonstration of the quantum circuit API.
//
// Build and run:  make MODE=release neqsim_demo
//                 ./build/release/bin/neqsim_demo
//
// Builds a few circuits end to end: standalone qubits, a GHZ-state circuit
// with a pause and verbose execution, and custom gates with observable
// measurements. Circuit diagrams are written next to the executable's
// working directory as PDF and LaTeX files.

#include <iostream>

#include "simulator_backend/quantum_simulator.h"

namespace {

// Single qubits on their own: create, combine, and measure.
void DemonstrateQubits() {
  std::cout << "\n=== 1. Standalone qubits ===\n";
  quantum::Qubit plus = quantum::Qubit::Plus();
  std::cout << "|+> = " << plus.ToString() << "\n";

  // Combining qubits gives a multi-qubit state via the tensor product.
  const quantum::QuantumState combined =
      plus.Tensor(quantum::Qubit::Zero()).Tensor(quantum::Qubit::One());
  std::cout << "|+> ⊗ |0> ⊗ |1> = " << combined.ToString() << "\n";

  // Measuring collapses the qubit to |0> or |1>.
  const int outcome = plus.Measure();
  std::cout << "Measured |+> -> " << outcome << ", state is now "
            << plus.ToString() << "\n";
}

// GHZ circuit with random extra qubit, a pause, and verbose execution.
void DemonstrateSimulator() {
  std::cout << "\n=== 2. Simulator: GHZ state with a pause ===\n";
  quantum::QuantumSimulator simulator(/*seed=*/2024);

  simulator.AddQubits(3, quantum::InitialState::kZero);
  simulator.AddQubits(1);  // A fourth qubit in a random state.

  simulator.AddGate("H", {0});
  simulator.AddGate("CNOT", {0, 1});
  simulator.AddGate("CNOT", {1, 2}, {}, /*pause=*/true);
  simulator.AddGate("RY", {3}, {quantum::kPi / 3});
  simulator.AddExpectationValue(quantum::Observable::PauliString("ZZZ"),
                                {0, 1, 2});
  simulator.AddMeasurement({0, 1, 2});

  simulator.PrintCircuitDiagram();
  simulator.GenerateCircuitDiagram("ghz_circuit.pdf");
  simulator.GenerateLatexDiagram("ghz_circuit.tex");

  // Runs up to the pause, printing every matrix applied.
  simulator.RunCircuit(/*verbose=*/true);
  simulator.Show();

  // Continues to the end.
  simulator.RunCircuit(/*verbose=*/true);
  simulator.ShowResults();
}

// Custom gates, Hamiltonian evolution, and general observables.
void DemonstrateCustomGatesAndObservables() {
  std::cout << "\n=== 3. Custom gates and observables ===\n";
  quantum::QuantumSimulator simulator(/*seed=*/7);
  simulator.AddQubits(2, quantum::InitialState::kZero);

  // A custom gate from any unitary matrix: here sqrt(SWAP).
  const quantum::Complex half_plus(0.5, 0.5);
  const quantum::Complex half_minus(0.5, -0.5);
  const quantum::Gate sqrt_swap = quantum::Gate::Custom(
      "√SWAP", quantum::Matrix(4, 4, {1, 0, 0, 0,                   //
                                      0, half_plus, half_minus, 0,  //
                                      0, half_minus, half_plus, 0,  //
                                      0, 0, 0, 1}));

  // Time evolution under the Hamiltonian H = 0.5 ZZ + 0.25 XI.
  const quantum::Observable hamiltonian =
      0.5 * quantum::Observable::PauliString("ZZ") +
      0.25 * quantum::Observable::PauliString("XI");

  simulator.AddGate("X", {0});
  simulator.AddGate(sqrt_swap, {0, 1});
  simulator.AddGate(quantum::Gate::Evolution(hamiltonian, 1.0), {0, 1});
  simulator.AddExpectationValue(hamiltonian, {0, 1});
  simulator.AddMeasurement(quantum::Observable::PauliString("X"), {1});

  simulator.PrintCircuitDiagram();
  simulator.ShowCompiledCircuit();
  simulator.RunCircuit();
  simulator.ShowResults();
}

}  // namespace

int main() {
  DemonstrateQubits();
  DemonstrateSimulator();
  DemonstrateCustomGatesAndObservables();
  return 0;
}
