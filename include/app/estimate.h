// What a run will cost, worked out before running it: memory, compiled
// steps, kernel choice, and an estimated time calibrated on this machine.
// The application refuses a run that will not fit in memory, and says why.

#ifndef NEQSIM_APP_ESTIMATE_H_
#define NEQSIM_APP_ESTIMATE_H_

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "app/builder.h"

namespace neqsim {

struct CostEstimate {
  int qubits = 0;
  std::uint64_t state_bytes = 0;       // One state vector.
  std::uint64_t memory_needed = 0;     // Everything the run holds at once.
  std::uint64_t memory_available = 0;  // Reported by the system; 0 if unknown.
  bool fits_in_memory = true;
  std::string refusal;  // Why the run cannot go ahead; empty if it can.

  std::size_t operations = 0;
  std::size_t compiled_steps = 0;
  std::size_t diagonal_steps = 0;
  std::map<int, int> block_sizes;  // Qubits per fused block -> count.
  std::size_t sweep_points = 1;

  double seconds_per_point = 0.0;  // Estimate for one sweep point.
  double total_seconds = 0.0;      // All sweep points.
  std::string backend;             // "simd" or "scalar".
  int threads = 1;

  std::vector<std::string> warnings;

  // One line: "3 qubits · 128 B state · 4 fused steps · under 1 ms ·
  // SIMD, 6 threads".
  std::string Summary() const;
};

// Estimates the cost of `built` (compiling it if needed) and of
// `sweep_points` such runs. Applies the experiment's backend and thread
// settings while it measures, then restores them.
CostEstimate EstimateCost(BuiltExperiment& built, std::size_t sweep_points);

// Seconds per amplitude for one pass of the 1-qubit kernel with the active
// backend and thread count, measured once and cached.
double SecondsPerAmplitudePass();

// Applies an experiment's backend and thread choices to the process
// (kernel backend, OpenMP threads). Returns a description, e.g.
// "SIMD, 6 threads".
std::string ApplyExecutionSettings(const BuiltExperiment& built);

// Threads OpenMP will use for the next parallel kernel.
int ActiveThreadCount();

}  // namespace neqsim

#endif  // NEQSIM_APP_ESTIMATE_H_
