// Tests for the analysis and run layer: Bloch vectors, entropy, intervals,
// the Lanczos spectrum, running experiments, run records and reruns, the
// convergence check, cost estimates and the self-test.
//
// Build and run:  make tests/analysis && ./build/debug/bin/tests/analysis
// All test programs:  make test

#include <cmath>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#include "app/analysis.h"
#include "app/estimate.h"
#include "app/json.h"
#include "app/parser.h"
#include "app/run_record.h"
#include "app/runner.h"
#include "app/self_test.h"
#include "simulator_backend/annealing.h"
#include "simulator_backend/common.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/observable.h"
#include "simulator_backend/qubit.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;

neqsim::Experiment Parse(const std::string& source) {
  return std::move(*neqsim::ParseExperiment(source).experiment);
}

QuantumState Bell() {
  const double half = 1.0 / std::sqrt(2.0);
  return QuantumState(StateVector{half, 0, 0, half});
}

void TestStateAnalysis(TestContext& test) {
  const neqsim::BlochVector zero = neqsim::QubitBlochVector(QuantumState(1), 0);
  test.ExpectNear(zero.z, 1, 1e-15, "|0> points up");
  const neqsim::BlochVector plus_i = neqsim::QubitBlochVector(
      QuantumState(StateVector{1 / std::sqrt(2.0), Complex(0, 1 / std::sqrt(2.0))}),
      0);
  test.ExpectNear(plus_i.y, 1, 1e-15, "|+i> points along +y");
  const neqsim::BlochVector bell_half = neqsim::QubitBlochVector(Bell(), 1);
  test.ExpectNear(bell_half.Length(), 0, 1e-15,
                  "Half of a Bell pair is maximally mixed");

  const Matrix rho = neqsim::ReducedDensityMatrix(Bell(), {0});
  test.Expect(rho.IsApproximatelyEqual(Matrix::Identity(2) * Complex(0.5)),
              "The reduced state of a Bell pair is I/2");
  test.ExpectNear(neqsim::EntanglementEntropy(Bell(), {0}), 1, 1e-12,
                  "A Bell pair carries 1 bit of entanglement");
  StateVector ghz_amplitudes(8, 0.0);
  ghz_amplitudes[0] = ghz_amplitudes[7] = 1.0;
  const QuantumState ghz(ghz_amplitudes);  // Normalized on construction.
  test.ExpectNear(neqsim::EntanglementEntropy(ghz, {0, 1}), 1, 1e-12,
                  "Any cut of a GHZ state carries 1 bit");
  test.ExpectNear(neqsim::EntanglementEntropy(QuantumState(3), {1}), 0, 1e-12,
                  "A product state carries none");

  const auto largest = neqsim::LargestAmplitudes(ghz, 2);
  test.Expect(largest.size() == 2 && largest[0].index == 0 &&
                  largest[1].index == 7,
              "Largest amplitudes, largest first");
  const auto counts = neqsim::SampleCounts(ghz, {2, 0}, 2000, 5);
  int total = 0;
  for (const auto& [outcome, count] : counts) {
    total += count;
    test.Expect(outcome == 0 || outcome == 3,
                "GHZ samples are all zeros or all ones");
  }
  test.Expect(total == 2000, "Every shot is counted");
}

void TestStatistics(TestContext& test) {
  const neqsim::Interval wilson = neqsim::WilsonInterval(5, 10);
  test.ExpectNear(wilson.low, 0.2366, 1e-4, "Wilson interval, low end");
  test.ExpectNear(wilson.high, 0.7634, 1e-4, "Wilson interval, high end");
  const neqsim::Interval constant =
      neqsim::BootstrapMedian(std::vector<double>(7, 2.5));
  test.Expect(constant.estimate == 2.5 && constant.low == 2.5 &&
                  constant.high == 2.5,
              "The bootstrap interval of a constant is that constant");
  const neqsim::Interval spread =
      neqsim::BootstrapMedian({1, 2, 3, 4, 5, 6, 7, 8, 9});
  test.Expect(spread.estimate == 5 && spread.low < 5 && spread.high > 5,
              "The bootstrap interval brackets the median");
  test.ExpectNear(neqsim::TimeToSolution99(10, 0.5),
                  10 * std::log(0.01) / std::log(0.5), 1e-12, "TTS99 formula");
  test.Expect(std::isinf(neqsim::TimeToSolution99(10, 0)),
              "TTS99 is infinite when the optimum is never found");
  test.ExpectNear(neqsim::ApproximationRatio(-3, -4, 0), 0.75, 1e-15,
                  "Approximation ratio");
}

void TestLowSpectrum(TestContext& test) {
  std::mt19937_64 generator(21);
  IsingProblem problem = IsingProblem::RandomSpinGlass(5, generator);
  problem.AddField(2, 0.4);
  const double a = 0.6;
  const double b = 0.4;
  const neqsim::LowSpectrum spectrum = neqsim::IsingLowSpectrum(problem, a, b);
  const Matrix hamiltonian =
      IsingProblem::DriverObservable(5).matrix() * Complex(a) +
      problem.ToObservable().matrix() * Complex(b);
  const EigenDecomposition dense = DiagonalizeHermitian(hamiltonian);
  test.ExpectNear(spectrum.energies[0], dense.eigenvalues[0], 1e-9,
                  "Lanczos ground energy matches the dense spectrum");
  test.ExpectNear(spectrum.Gap(), dense.eigenvalues[1] - dense.eigenvalues[0],
                  1e-9, "Lanczos gap matches the dense spectrum");
  Complex overlap = 0.0;
  for (std::size_t i = 0; i < spectrum.ground_state.size(); ++i) {
    overlap += std::conj(dense.eigenvectors(i, 0)) * spectrum.ground_state[i];
  }
  test.ExpectNear(std::abs(overlap), 1, 1e-8,
                  "Lanczos ground state matches the dense eigenvector");
  test.Expect(!spectrum.even_sector, "A problem with fields uses the full space");

  // Without fields, the levels are those of the spin-flip-even sector:
  // compare with the dense eigenvectors that are even under Π X_i.
  IsingProblem chain(4);
  chain.AddCoupling(0, 1, -1.0);
  chain.AddCoupling(1, 2, -1.0);
  chain.AddCoupling(2, 3, -0.5);
  const double driver = 0.3;
  const double strength = 1.0;
  const neqsim::LowSpectrum even = neqsim::IsingLowSpectrum(chain, driver, strength);
  const EigenDecomposition chain_dense = DiagonalizeHermitian(
      IsingProblem::DriverObservable(4).matrix() * Complex(driver) +
      chain.ToObservable().matrix() * Complex(strength));
  std::vector<double> even_levels;
  for (std::size_t k = 0; k < chain_dense.eigenvalues.size(); ++k) {
    double parity = 0.0;
    for (std::size_t z = 0; z < 16; ++z) {
      parity += std::real(std::conj(chain_dense.eigenvectors(z, k)) *
                          chain_dense.eigenvectors(z ^ 15, k));
    }
    if (parity > 0.5) even_levels.push_back(chain_dense.eigenvalues[k]);
  }
  test.Expect(even.even_sector, "A problem without fields uses the even sector");
  test.ExpectNear(even.energies[0], even_levels[0], 1e-9,
                  "Even-sector ground energy matches the dense spectrum");
  test.ExpectNear(even.Gap(), even_levels[1] - even_levels[0], 1e-9,
                  "Even-sector gap skips the unreachable odd level");
  test.Expect(even.Gap() > 0.5 && chain_dense.eigenvalues[1] - chain_dense.eigenvalues[0] < 0.1,
              "The full-space gap is nearly closed; the even-sector gap is not");
}

const char kGhzSource[] =
    "neqsim 1\nqubits 3\ncircuit {\n  h q[0]\n  cx q[0], q[1]\n"
    "  cx q[1], q[2]\n  expect Z0 Z1 + 0.5\n}\nobserve X0 X1 X2\n"
    "measure q shots 500\nrun { seed = 11 }\n";

void TestRunExperiment(TestContext& test) {
  const neqsim::Experiment experiment = Parse(kGhzSource);
  const neqsim::ExperimentResults first =
      neqsim::RunExperiment(experiment, {});
  const neqsim::ExperimentResults second =
      neqsim::RunExperiment(experiment, {});
  test.Expect(first.points.size() == 1 && !first.cancelled,
              "One point, not cancelled");
  const neqsim::PointResult& point = first.points.front();
  test.ExpectNear(point.expectations.front().second, 1.5, 1e-12,
                  "expect Z0 Z1 + 0.5 on a GHZ state is 1.5");
  test.ExpectNear(point.observables.front().second, 1, 1e-12,
                  "observe X0 X1 X2 on a GHZ state is 1");
  test.Expect(point.counts == second.points.front().counts,
              "A fixed seed reproduces the samples");
  test.Expect(point.diagnostics.seed == 11 &&
                  point.diagnostics.norm_drift < 1e-12,
              "Diagnostics record the seed and the norm drift");

  // Cancellation before the first point.
  std::atomic<bool> cancel(true);
  const neqsim::ExperimentResults cancelled =
      neqsim::RunExperiment(experiment, {}, nullptr, &cancel);
  test.Expect(cancelled.cancelled && cancelled.points.empty(),
              "A set cancel flag stops the run");

  // Statistics over instances.
  const neqsim::Experiment instances = Parse(
      "neqsim 1\nproblem spinglass { spins 4; seed k }\nanneal { time = 3 }\n"
      "sweep k in [1:5]\nreport success_probability\nstatistics over k\n");
  const neqsim::ExperimentResults over = neqsim::RunExperiment(instances, {});
  test.Expect(over.points.size() == 5 && over.statistics.size() == 1 &&
                  over.statistics.front().count == 5 &&
                  over.statistics.front().low <= over.statistics.front().median &&
                  over.statistics.front().median <= over.statistics.front().high,
              "Statistics over a sweep variable: median within its interval");
  test.Expect(over.points.front().metrics.size() == 1,
              "A report line keeps only the listed metrics");
}

void TestRecords(TestContext& test) {
  const std::filesystem::path directory =
      std::filesystem::temp_directory_path() / "neqsim_record_tests";
  std::filesystem::remove_all(directory);
  const std::string source =
      "neqsim 1\nqubits 2 init random\nsweep t in [0.5, 1.5]\n"
      "circuit {\n  rx(t) q[0]\n  measure q[0]\n  cx q[0], q[1]\n}\n"
      "observe Z1\n";  // Random seeds: the record must keep them.
  const neqsim::Experiment experiment = Parse(source);
  const neqsim::ExperimentResults results =
      neqsim::RunExperiment(experiment, {});
  neqsim::RecordContext context;
  context.experiment_path = "random_test.nqs";
  context.experiment_text = source;
  const std::string folder =
      neqsim::WriteRunRecord(directory.string(), context, results);
  const neqsim::RunRecord record = neqsim::ReadRunRecord(folder);
  test.Expect(record.experiment_text == source &&
                  record.Name() == "random_test",
              "A record keeps the exact input and its name");
  test.Expect(std::filesystem::exists(std::filesystem::path(folder) /
                                      "results.csv") &&
                  std::filesystem::exists(std::filesystem::path(folder) /
                                          "probabilities.csv"),
              "A record holds results.csv and probabilities.csv");

  neqsim::RunOptions rerun;
  rerun.point_seeds = record.PointSeeds();
  rerun.build.threads_override = record.Threads();
  const neqsim::ExperimentResults again =
      neqsim::RunExperiment(Parse(record.experiment_text), rerun);
  bool identical = again.points.size() == results.points.size();
  for (std::size_t i = 0; identical && i < results.points.size(); ++i) {
    identical = again.points[i].observables == results.points[i].observables &&
                again.points[i].measurements.front().bits ==
                    results.points[i].measurements.front().bits;
  }
  test.Expect(identical,
              "Rerunning a record with its seeds reproduces random initial "
              "states and measurements");
  test.Expect(neqsim::ListRunRecords(directory.string()).size() == 1,
              "Records are listed");
  test.Expect(neqsim::Fingerprint("abc") == "e71fa2190541574b",
              "FNV-1a fingerprint");

  const neqsim::JsonValue json =
      neqsim::JsonValue::Parse(R"({"a": [1, 2.5, "x\n"], "b": {"c": true}})");
  test.Expect(json.Get("a").items().size() == 3 &&
                  json.Get("a").items()[2].AsString() == "x\n" &&
                  json.Get("b").Get("c").AsBoolean(),
              "JSON parsing");
  test.Expect(neqsim::JsonValue::Parse(json.Write()).Write() == json.Write(),
              "JSON round trip");
}

void TestConvergenceAndEstimates(TestContext& test) {
  const neqsim::ConvergenceReport circuit =
      neqsim::CheckConvergence(Parse(kGhzSource), {});
  test.Expect(circuit.converged && circuit.state_distance < 1e-12,
              "A circuit agrees with the independent scalar code path");
  const neqsim::ConvergenceReport anneal = neqsim::CheckConvergence(
      Parse("neqsim 1\nproblem maxcut { edge 0, 1; edge 1, 2; edge 2, 0 }\n"
            "anneal { time = 2; steps = 400 }\n"),
      {});
  test.Expect(anneal.comparison == "400 vs 800 Trotter steps" &&
                  anneal.converged,
              "A finely stepped anneal converges (" + anneal.comparison + ")");

  const neqsim::Experiment experiment = Parse(kGhzSource);
  neqsim::BuiltExperiment built =
      neqsim::BuildExperiment(experiment, neqsim::ExpandSweeps(experiment)[0]);
  const neqsim::CostEstimate estimate = neqsim::EstimateCost(built, 1);
  test.Expect(estimate.fits_in_memory && estimate.qubits == 3 &&
                  estimate.state_bytes == 128 && estimate.compiled_steps > 0,
              "Cost estimate of a small circuit");
  const neqsim::Experiment coarse = Parse(
      "neqsim 1\nproblem maxcut { edge 0, 1 }\nanneal { time = 50; steps = 5 }\n");
  neqsim::BuiltExperiment coarse_built = neqsim::BuildExperiment(coarse, {});
  test.Expect(!neqsim::EstimateCost(coarse_built, 1).warnings.empty(),
              "Coarse Trotter steps are warned about");
}

void TestSelfTest(TestContext& test) {
  const std::vector<neqsim::SelfTestResult> results = neqsim::RunSelfTest();
  test.Expect(static_cast<int>(results.size()) == neqsim::SelfTestCount(),
              "The self-test runs every check");
  for (const neqsim::SelfTestResult& result : results) {
    test.Expect(result.passed, "Self-test: " + result.name + " (" +
                                   result.detail + ")");
  }
}

constexpr testing::TestCase kTestCases[] = {
    {"State analysis", TestStateAnalysis},
    {"Statistics", TestStatistics},
    {"Lanczos low spectrum", TestLowSpectrum},
    {"Running experiments", TestRunExperiment},
    {"Run records and reruns", TestRecords},
    {"Convergence and estimates", TestConvergenceAndEstimates},
    {"Self-test", TestSelfTest},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Analysis and runs",
                                        quantum::kTestCases);
}
