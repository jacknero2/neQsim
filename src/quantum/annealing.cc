#include "simulator_backend/annealing.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "simulator_backend/common.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/matrix.h"

namespace quantum {

namespace {

// Largest problem converted to a dense Observable. An Observable stores a
// 2^n x 2^n projector per distinct eigenvalue, which grows as 4^n.
constexpr int kMaximumDenseSpins = 8;

// Loops over 2^n basis states use all cores from this size on.
constexpr std::size_t kParallelThreshold = std::size_t{1} << 14;

// Energies closer than this to the minimum count as ground states.
double GroundStateTolerance(double minimum_energy) {
  return 1e-9 * std::max(1.0, std::abs(minimum_energy));
}

// Appends the problem layer e^{-i weight H_P} (offset dropped: it is a
// global phase). `weight` is B(s) Δt.
void AddProblemLayer(const IsingProblem& problem, double weight,
                     const std::vector<int>& qubits,
                     QuantumSimulator* simulator) {
  for (int spin = 0; spin < problem.number_of_spins(); ++spin) {
    const double field = problem.fields()[static_cast<std::size_t>(spin)];
    if (field == 0.0 || weight == 0.0) continue;
    simulator->AddGate(Gate::RotationZ(2.0 * weight * field),
                       {qubits[static_cast<std::size_t>(spin)]});
  }
  for (const Coupling& coupling : problem.couplings()) {
    if (coupling.strength == 0.0 || weight == 0.0) continue;
    simulator->AddGate(Gate::RotationZZ(2.0 * weight * coupling.strength),
                       {qubits[static_cast<std::size_t>(coupling.first)],
                        qubits[static_cast<std::size_t>(coupling.second)]});
  }
}

// Appends the driver layer e^{-i weight H_D} = Π_i RX(-2 weight).
// `weight` is A(s) times the layer's duration.
void AddDriverLayer(double weight, const std::vector<int>& qubits,
                    QuantumSimulator* simulator) {
  if (weight == 0.0) return;
  for (int qubit : qubits) {
    simulator->AddGate(Gate::RotationX(-2.0 * weight), {qubit});
  }
}

// Pauses after the most recently added operation, if there is one.
void AddPauseIfPossible(QuantumSimulator* simulator) {
  if (simulator->number_of_operations() > 0) simulator->AddPause();
}

}  // namespace

double LinearDriverStrength(double s) { return 1.0 - s; }
double LinearProblemStrength(double s) { return s; }

// ======================================================== IsingProblem

IsingProblem::IsingProblem(int number_of_spins)
    : number_of_spins_(number_of_spins),
      fields_(static_cast<std::size_t>(std::max(number_of_spins, 0)), 0.0) {
  QUANTUM_CHECK(number_of_spins > 0 &&
                    number_of_spins <= kMaximumNumberOfQubits,
                "An Ising problem needs 1 to " +
                    std::to_string(kMaximumNumberOfQubits) + " spins");
}

IsingProblem IsingProblem::FromQubo(
    const std::vector<std::vector<double>>& qubo) {
  const std::size_t size = qubo.size();
  for (const std::vector<double>& row : qubo) {
    QUANTUM_CHECK(row.size() == size, "A QUBO matrix must be square");
  }
  IsingProblem problem(static_cast<int>(size));
  // Substitute x_i = (1 - z_i) / 2.
  for (std::size_t i = 0; i < size; ++i) {
    // Q_ii x_i = Q_ii / 2 - (Q_ii / 2) z_i.
    problem.AddOffset(qubo[i][i] / 2.0);
    problem.AddField(static_cast<int>(i), -qubo[i][i] / 2.0);
    for (std::size_t j = i + 1; j < size; ++j) {
      // W x_i x_j = (W / 4)(1 - z_i - z_j + z_i z_j), W = Q_ij + Q_ji.
      const double weight = qubo[i][j] + qubo[j][i];
      if (weight == 0.0) continue;
      problem.AddOffset(weight / 4.0);
      problem.AddField(static_cast<int>(i), -weight / 4.0);
      problem.AddField(static_cast<int>(j), -weight / 4.0);
      problem.AddCoupling(static_cast<int>(i), static_cast<int>(j),
                          weight / 4.0);
    }
  }
  return problem;
}

IsingProblem IsingProblem::MaxCut(int number_of_vertices,
                                  const std::vector<Edge>& edges) {
  IsingProblem problem(number_of_vertices);
  // An edge contributes (w / 2)(z_i z_j - 1): -w if cut, 0 if not.
  for (const Edge& edge : edges) {
    problem.AddCoupling(edge.first, edge.second, edge.weight / 2.0);
    problem.AddOffset(-edge.weight / 2.0);
  }
  return problem;
}

IsingProblem IsingProblem::NumberPartitioning(
    const std::vector<double>& numbers) {
  IsingProblem problem(static_cast<int>(numbers.size()));
  // (Σ a_i z_i)^2 = Σ a_i^2 + Σ_{i<j} 2 a_i a_j z_i z_j.
  for (std::size_t i = 0; i < numbers.size(); ++i) {
    problem.AddOffset(numbers[i] * numbers[i]);
    for (std::size_t j = i + 1; j < numbers.size(); ++j) {
      problem.AddCoupling(static_cast<int>(i), static_cast<int>(j),
                          2.0 * numbers[i] * numbers[j]);
    }
  }
  return problem;
}

IsingProblem IsingProblem::RandomSpinGlass(int number_of_spins,
                                           std::mt19937_64& generator) {
  IsingProblem problem(number_of_spins);
  std::normal_distribution<double> normal(
      0.0, 1.0 / std::sqrt(static_cast<double>(number_of_spins)));
  for (int i = 0; i < number_of_spins; ++i) {
    for (int j = i + 1; j < number_of_spins; ++j) {
      problem.AddCoupling(i, j, normal(generator));
    }
  }
  return problem;
}

void IsingProblem::AddField(int spin, double field) {
  QUANTUM_CHECK(spin >= 0 && spin < number_of_spins_,
                "Spin index " + std::to_string(spin) + " out of range");
  fields_[static_cast<std::size_t>(spin)] += field;
}

void IsingProblem::AddCoupling(int first, int second, double strength) {
  QUANTUM_CHECK(first >= 0 && first < number_of_spins_ && second >= 0 &&
                    second < number_of_spins_,
                "Coupling (" + std::to_string(first) + ", " +
                    std::to_string(second) + ") is out of range");
  QUANTUM_CHECK(first != second,
                "A coupling needs two different spins (use AddField for a "
                "single spin)");
  if (first > second) std::swap(first, second);
  for (Coupling& coupling : couplings_) {
    if (coupling.first == first && coupling.second == second) {
      coupling.strength += strength;
      return;
    }
  }
  couplings_.push_back({first, second, strength});
}

double IsingProblem::Energy(std::size_t basis_index) const {
  // z_i = +1 for bit 0 and -1 for bit 1; qubit 0 is the top bit.
  auto spin_value = [&](int spin) {
    const auto shift = static_cast<std::size_t>(number_of_spins_ - 1 - spin);
    return ((basis_index >> shift) & 1U) ? -1.0 : 1.0;
  };
  double energy = offset_;
  for (int spin = 0; spin < number_of_spins_; ++spin) {
    energy += fields_[static_cast<std::size_t>(spin)] * spin_value(spin);
  }
  for (const Coupling& coupling : couplings_) {
    energy += coupling.strength * spin_value(coupling.first) *
              spin_value(coupling.second);
  }
  return energy;
}

double IsingProblem::Energy(const std::vector<int>& bits) const {
  QUANTUM_CHECK(bits.size() == static_cast<std::size_t>(number_of_spins_),
                "Energy needs one bit per spin");
  std::size_t basis_index = 0;
  for (int bit : bits) {
    QUANTUM_CHECK(bit == 0 || bit == 1, "Bits must be 0 or 1");
    basis_index = (basis_index << 1) | static_cast<std::size_t>(bit);
  }
  return Energy(basis_index);
}

IsingProblem::GroundStates IsingProblem::FindGroundStates() const {
  const std::size_t dimension = std::size_t{1}
                                << static_cast<std::size_t>(number_of_spins_);
  double minimum = std::numeric_limits<double>::infinity();
#pragma omp parallel for schedule(static) reduction(min : minimum) \
    if (dimension >= kParallelThreshold)
  for (std::size_t i = 0; i < dimension; ++i) {
    minimum = std::min(minimum, Energy(i));
  }
  GroundStates ground_states;
  ground_states.energy = minimum;
  const double tolerance = GroundStateTolerance(minimum);
  for (std::size_t i = 0; i < dimension; ++i) {
    if (Energy(i) <= minimum + tolerance) ground_states.states.push_back(i);
  }
  return ground_states;
}

double IsingProblem::ExpectedEnergy(const QuantumState& state) const {
  QUANTUM_CHECK(state.number_of_qubits() == number_of_spins_,
                "ExpectedEnergy needs a state with one qubit per spin");
  const StateVector& amplitudes = state.amplitudes();
  const std::size_t dimension = amplitudes.size();
  double sum = 0.0;
#pragma omp parallel for schedule(static) reduction(+ : sum) \
    if (dimension >= kParallelThreshold)
  for (std::size_t i = 0; i < dimension; ++i) {
    sum += std::norm(amplitudes[i]) * Energy(i);
  }
  return sum;
}

Observable IsingProblem::ToObservable() const {
  QUANTUM_CHECK(number_of_spins_ <= kMaximumDenseSpins,
                "ToObservable builds dense matrices; use at most " +
                    std::to_string(kMaximumDenseSpins) + " spins");
  const std::size_t dimension = std::size_t{1}
                                << static_cast<std::size_t>(number_of_spins_);
  std::vector<Complex> energies(dimension);
  for (std::size_t i = 0; i < dimension; ++i) energies[i] = Energy(i);
  return Observable::FromMatrix("H_P", Matrix::Diagonal(energies));
}

Observable IsingProblem::DriverObservable(int number_of_spins) {
  QUANTUM_CHECK(number_of_spins > 0 && number_of_spins <= kMaximumDenseSpins,
                "DriverObservable builds dense matrices; use 1 to " +
                    std::to_string(kMaximumDenseSpins) + " spins");
  const std::size_t count = static_cast<std::size_t>(number_of_spins);
  Matrix driver(std::size_t{1} << count, std::size_t{1} << count);
  for (std::size_t spin = 0; spin < count; ++spin) {
    std::string paulis(count, 'I');
    paulis[spin] = 'X';
    driver = driver + Observable::PauliString(paulis).matrix() * Complex(-1.0);
  }
  return Observable::FromMatrix("H_D", driver);
}

std::string IsingProblem::ToString() const {
  std::ostringstream text;
  text << "Ising problem on " << number_of_spins_ << " spins, "
       << couplings_.size() << " couplings, offset " << offset_ << "\n";
  for (int spin = 0; spin < number_of_spins_; ++spin) {
    const double field = fields_[static_cast<std::size_t>(spin)];
    if (field != 0.0) text << "  h[" << spin << "] = " << field << "\n";
  }
  for (const Coupling& coupling : couplings_) {
    text << "  J[" << coupling.first << "," << coupling.second
         << "] = " << coupling.strength << "\n";
  }
  return text.str();
}

// ======================================================= The circuit

void AddAnnealingCircuit(const IsingProblem& problem,
                         const AnnealingSchedule& schedule,
                         const std::vector<int>& qubits,
                         QuantumSimulator* simulator, int pause_every) {
  QUANTUM_CHECK(qubits.size() ==
                    static_cast<std::size_t>(problem.number_of_spins()),
                "AddAnnealingCircuit needs one qubit per spin");
  QUANTUM_CHECK(schedule.number_of_steps > 0 && schedule.total_time > 0.0,
                "An annealing schedule needs positive time and step count");
  QUANTUM_CHECK(pause_every >= 0, "pause_every must not be negative");
  const int steps = schedule.number_of_steps;
  const double time_step = schedule.time_step();
  auto driver = [&](int step) {
    return schedule.driver_strength(schedule.StepMidpoint(step));
  };
  auto problem_weight = [&](int step) {
    return schedule.problem_strength(schedule.StepMidpoint(step)) * time_step;
  };
  auto pauses_after = [&](int step) {
    return pause_every > 0 && step < steps && step % pause_every == 0;
  };

  if (schedule.trotter_order == TrotterOrder::kFirst) {
    for (int step = 1; step <= steps; ++step) {
      AddProblemLayer(problem, problem_weight(step), qubits, simulator);
      AddDriverLayer(driver(step) * time_step, qubits, simulator);
      if (pauses_after(step)) AddPauseIfPossible(simulator);
    }
    return;
  }

  // Second order: half driver, problem, half driver per step. The closing
  // half of step k and the opening half of step k + 1 commute, so they
  // merge into one layer unless a pause falls between them.
  AddDriverLayer(driver(1) * time_step / 2.0, qubits, simulator);
  for (int step = 1; step <= steps; ++step) {
    AddProblemLayer(problem, problem_weight(step), qubits, simulator);
    if (step == steps) {
      AddDriverLayer(driver(step) * time_step / 2.0, qubits, simulator);
    } else if (pauses_after(step)) {
      AddDriverLayer(driver(step) * time_step / 2.0, qubits, simulator);
      AddPauseIfPossible(simulator);
      AddDriverLayer(driver(step + 1) * time_step / 2.0, qubits, simulator);
    } else {
      AddDriverLayer((driver(step) + driver(step + 1)) * time_step / 2.0,
                     qubits, simulator);
    }
  }
}

// ========================================================== Analysis

AnnealingResult AnalyzeAnnealing(
    const IsingProblem& problem,
    const IsingProblem::GroundStates& ground_states,
    const QuantumState& state) {
  QUANTUM_CHECK(state.number_of_qubits() == problem.number_of_spins(),
                "AnalyzeAnnealing needs a state with one qubit per spin");
  const std::vector<double> probabilities = state.Probabilities();
  AnnealingResult result;
  result.ground_state_energy = ground_states.energy;
  result.ground_states = ground_states.states;
  for (std::size_t index : ground_states.states) {
    result.ground_state_probability += probabilities[index];
  }
  result.expected_energy = problem.ExpectedEnergy(state);
  const auto most_likely =
      std::max_element(probabilities.begin(), probabilities.end());
  result.most_likely_state =
      static_cast<std::size_t>(most_likely - probabilities.begin());
  result.most_likely_probability = *most_likely;
  result.most_likely_energy = problem.Energy(result.most_likely_state);
  return result;
}

AnnealingResult Anneal(const IsingProblem& problem,
                       const AnnealingSchedule& schedule,
                       QuantumState* final_state) {
  QuantumSimulator simulator(/*seed=*/0);  // No randomness is used.
  const std::vector<int> qubits =
      simulator.AddQubits(problem.number_of_spins(), InitialState::kPlus);
  AddAnnealingCircuit(problem, schedule, qubits, &simulator);
  simulator.RunCircuit();
  const AnnealingResult result =
      AnalyzeAnnealing(problem, problem.FindGroundStates(), simulator.state());
  if (final_state != nullptr) *final_state = simulator.state();
  return result;
}

}  // namespace quantum
