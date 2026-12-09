// Quantum annealing, simulated as a gate circuit (digitized annealing).
//
// An optimization problem is written as an Ising Hamiltonian
//
//   H_P = offset + Σ_i h_i Z_i + Σ_(i,j) J_ij Z_i Z_j,
//
// which is diagonal: basis state |z> has energy E(z), the cost of that
// assignment. Annealing starts in |+>^n, the ground state of the driver
// H_D = -Σ_i X_i, and slowly turns H(s) = A(s) H_D + B(s) H_P from the
// driver into the problem as s goes from 0 to 1 over a total time T. If
// the sweep is slow compared with the smallest energy gap (the adiabatic
// condition), the state ends in the ground state of H_P: the optimum.
//
// The continuous evolution is simulated with M Trotter steps of length
// Δt = T / M. Each step holds H at its midpoint s_k = (k - 1/2) / M and
// splits e^{-iHΔt} into a problem layer and a driver layer, whose terms
// commute among themselves and so become exact gates:
//
//   e^{-iBΔt h Z_i}      = RZ(2 B h Δt)        on qubit i
//   e^{-iBΔt J Z_i Z_j}  = RZZ(2 B J Δt)       on qubits i, j
//   e^{+iAΔt X_i}        = RX(-2 A Δt)         on qubit i
//
// First-order Trotter applies the problem layer and then the driver layer
// (error O(Δt) overall); second order splits the driver into half steps
// around the problem layer (error O(Δt²)) and merges the half steps of
// neighboring steps, so it costs the same number of gates. The constant
// offset only adds a global phase and needs no gate.
//
// Conventions: spin i is qubit i of the register; |0> is spin z = +1 and
// |1> is z = -1, so the bit value of qubit i is the QUBO variable x_i =
// (1 - z_i) / 2. Basis indices follow the simulator (qubit 0 is the most
// significant bit).

#ifndef NEQSIM_SIMULATOR_BACKEND_ANNEALING_H_
#define NEQSIM_SIMULATOR_BACKEND_ANNEALING_H_

#include <cstddef>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "simulator_backend/observable.h"
#include "simulator_backend/quantum_simulator.h"
#include "simulator_backend/qubit.h"

namespace quantum {

// One Z_i Z_j term of an Ising Hamiltonian.
struct Coupling {
  int first;
  int second;
  double strength;  // J_ij
};

// An undirected weighted edge of a graph.
struct Edge {
  int first;
  int second;
  double weight = 1.0;
};

class IsingProblem {
 public:
  // H_P = 0 on `number_of_spins` spins; add terms with AddField() and
  // AddCoupling().
  explicit IsingProblem(int number_of_spins);

  // Minimizing x^T Q x over binary x (QUBO): `qubo` is a square matrix of
  // any symmetry; only Q_ij + Q_ji matters for i != j. Energies equal the
  // QUBO cost exactly, offset included.
  static IsingProblem FromQubo(const std::vector<std::vector<double>>& qubo);

  // Maximum cut: split the vertices into two sides to maximize the total
  // weight of edges between them. Energy = -(cut weight).
  static IsingProblem MaxCut(int number_of_vertices,
                             const std::vector<Edge>& edges);

  // Number partitioning: split `numbers` into two sets with equal sums.
  // Energy = (difference of the two sums)^2, so 0 is a perfect split.
  static IsingProblem NumberPartitioning(const std::vector<double>& numbers);

  // Sherrington–Kirkpatrick spin glass: every pair coupled with strength
  // drawn from a normal distribution with standard deviation 1/sqrt(n).
  static IsingProblem RandomSpinGlass(int number_of_spins,
                                      std::mt19937_64& generator);

  // Adds h to the field on `spin` (terms accumulate).
  void AddField(int spin, double field);

  // Adds J to the coupling between two different spins; a repeated pair
  // (in either order) accumulates into one term.
  void AddCoupling(int first, int second, double strength);

  // Adds a constant to every energy.
  void AddOffset(double offset) { offset_ += offset; }

  int number_of_spins() const { return number_of_spins_; }
  const std::vector<double>& fields() const { return fields_; }
  const std::vector<Coupling>& couplings() const { return couplings_; }
  double offset() const { return offset_; }

  // Energy of computational basis state |basis_index>.
  double Energy(std::size_t basis_index) const;

  // Energy of an assignment given as one bit (0 or 1) per spin.
  double Energy(const std::vector<int>& bits) const;

  // Lowest energy and every basis state that attains it (within 1e-9),
  // found by checking all 2^n states.
  struct GroundStates {
    double energy = 0.0;
    std::vector<std::size_t> states;
  };
  GroundStates FindGroundStates() const;

  // Σ_z |<z|ψ>|² E(z): the expected energy of a measurement of `state`.
  // O(2^n (n + couplings)), with no 2^n x 2^n matrix.
  double ExpectedEnergy(const QuantumState& state) const;

  // H_P as a dense Observable (offset included), for checks and exact
  // evolution on small problems (at most 12 spins).
  Observable ToObservable() const;

  // The driver H_D = -Σ_i X_i as a dense Observable (at most 12 spins).
  static Observable DriverObservable(int number_of_spins);

  // Multi-line listing of every term.
  std::string ToString() const;

 private:
  int number_of_spins_;
  std::vector<double> fields_;
  std::vector<Coupling> couplings_;
  double offset_ = 0.0;
};

// Order of the Trotter splitting of each time step.
enum class TrotterOrder {
  kFirst,   // Problem layer, then driver layer: error O(Δt).
  kSecond,  // Half driver, problem, half driver: error O(Δt²).
};

// How H(s) = A(s) H_D + B(s) H_P changes over the anneal.
// The default schedule: A(s) = 1 - s and B(s) = s.
double LinearDriverStrength(double s);
double LinearProblemStrength(double s);

struct AnnealingSchedule {
  double total_time = 10.0;  // T
  int number_of_steps = 100;  // M; Δt = T / M.

  // A(s) and B(s) for s in [0, 1]. Linear by default. (Named functions,
  // not lambdas: MSVC gave two lambdas in these default initializers one
  // definition between them, so A and B were the same function.)
  std::function<double(double)> driver_strength = LinearDriverStrength;
  std::function<double(double)> problem_strength = LinearProblemStrength;

  TrotterOrder trotter_order = TrotterOrder::kSecond;

  double time_step() const { return total_time / number_of_steps; }

  // Midpoint s_k = (k - 1/2) / M of step k (1-based).
  double StepMidpoint(int step) const {
    return (step - 0.5) / number_of_steps;
  }
};

// Appends the Trotterized anneal of `problem` to `simulator`, with spin i
// on qubits[i]. The qubits should already hold the driver's ground state
// |+>^n (e.g. AddQubits(n, InitialState::kPlus)); this function adds no
// preparation and no measurement. With pause_every = k > 0, the circuit
// pauses after every k steps, at the boundary between steps.
void AddAnnealingCircuit(const IsingProblem& problem,
                         const AnnealingSchedule& schedule,
                         const std::vector<int>& qubits,
                         QuantumSimulator* simulator, int pause_every = 0);

// How well a state solves `problem`.
struct AnnealingResult {
  double ground_state_energy = 0.0;
  std::vector<std::size_t> ground_states;  // Every optimal basis state.
  double ground_state_probability = 0.0;   // P(measuring any of them).
  double expected_energy = 0.0;            // <H_P>, offset included.
  std::size_t most_likely_state = 0;       // Highest-probability state.
  double most_likely_probability = 0.0;
  double most_likely_energy = 0.0;
};

// Scores `state` (on exactly problem.number_of_spins() qubits) against the
// brute-force ground states in `ground_states`.
AnnealingResult AnalyzeAnnealing(
    const IsingProblem& problem,
    const IsingProblem::GroundStates& ground_states,
    const QuantumState& state);

// Runs the whole anneal: prepares |+>^n, applies the circuit, and scores
// the final state. If `final_state` is not null it receives the state.
AnnealingResult Anneal(const IsingProblem& problem,
                       const AnnealingSchedule& schedule,
                       QuantumState* final_state = nullptr);

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_ANNEALING_H_
