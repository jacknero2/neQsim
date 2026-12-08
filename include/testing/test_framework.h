// Minimal test framework shared by the test programs in src/tests/.
//
// Each test program covers one area of the library. A test is a function
// that records checks on a TestContext; a program lists its tests in a
// TestCase array and passes it to RunTestSuite() from main(). There is no
// external dependency. Header-only, so nothing here is linked into the
// library or the demos.
//
// Also holds the helpers that several test programs use.

#ifndef NEQSIM_TESTING_TEST_FRAMEWORK_H_
#define NEQSIM_TESTING_TEST_FRAMEWORK_H_

#include <algorithm>
#include <complex>
#include <cstddef>
#include <iostream>
#include <memory>
#include <random>
#include <source_location>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "simulator_backend/common.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/qubit.h"

namespace quantum::testing {

// Collects check results for one run of a test program.
class TestContext {
 public:
  // Records one check; prints the location and description on failure.
  void Expect(
      bool condition, const std::string& description,
      std::source_location location = std::source_location::current()) {
    ++checks_;
    if (condition) return;
    ++failures_;
    std::cout << "    FAILED " << location.file_name() << ":"
              << location.line() << ": " << description << "\n";
  }

  // Checks |actual - expected| <= tolerance.
  void ExpectNear(double actual, double expected, double tolerance,
                  const std::string& description,
                  std::source_location location =
                      std::source_location::current()) {
    Expect(std::abs(actual - expected) <= tolerance,
           description + " (got " + std::to_string(actual) + ", expected " +
               std::to_string(expected) + ")",
           location);
  }

  int checks() const { return checks_; }
  int failures() const { return failures_; }

 private:
  int checks_ = 0;
  int failures_ = 0;
};

// One named test function.
struct TestCase {
  const char* name;
  void (*function)(TestContext&);
};

// Runs every test in `test_cases`, printing one PASS/FAIL line each and a
// summary. Returns the process exit code: 0 if every check passed.
inline int RunTestSuite(const std::string& suite_name,
                        std::span<const TestCase> test_cases) {
  std::cout << "── " << suite_name << "\n";
  TestContext test;
  int failed_cases = 0;
  for (const TestCase& test_case : test_cases) {
    const int failures_before = test.failures();
    test_case.function(test);
    const bool passed = test.failures() == failures_before;
    failed_cases += passed ? 0 : 1;
    std::cout << (passed ? "[ PASS ] " : "[ FAIL ] ") << test_case.name
              << "\n";
  }
  std::cout << test.checks() - test.failures() << "/" << test.checks()
            << " checks passed across " << test_cases.size()
            << (test_cases.size() == 1 ? " test case" : " test cases");
  if (failed_cases > 0) std::cout << " (" << failed_cases << " failed)";
  std::cout << "\n\n";
  return test.failures() == 0 ? 0 : 1;
}

// ============================================================ Helpers

// Largest entry-wise difference between two state vectors.
inline double MaximumDifference(const StateVector& left,
                                const StateVector& right) {
  double worst = 0.0;
  for (std::size_t i = 0; i < left.size(); ++i) {
    worst = std::max(worst, std::abs(left[i] - right[i]));
  }
  return worst;
}

// Normalized state with Gaussian random amplitudes.
inline QuantumState RandomState(int number_of_qubits,
                                std::mt19937_64& generator) {
  std::normal_distribution<double> normal;
  StateVector amplitudes(std::size_t{1}
                         << static_cast<std::size_t>(number_of_qubits));
  for (Complex& amplitude : amplitudes) {
    amplitude = Complex(normal(generator), normal(generator));
  }
  return QuantumState(amplitudes);
}

// Square matrix with Gaussian random complex entries.
inline Matrix RandomMatrix(std::size_t dimension,
                           std::mt19937_64& generator) {
  std::normal_distribution<double> normal;
  Matrix matrix(dimension, dimension);
  for (std::size_t i = 0; i < dimension; ++i) {
    for (std::size_t j = 0; j < dimension; ++j) {
      matrix(i, j) = Complex(normal(generator), normal(generator));
    }
  }
  return matrix;
}

// Gate with its qubits assigned, ready to be put in an operation list.
inline std::unique_ptr<Operation> Placed(Gate gate, std::vector<int> qubits,
                                         bool pause = false) {
  gate.set_qubits(std::move(qubits));
  gate.set_pause_after(pause);
  return gate.Clone();
}

}  // namespace quantum::testing

#endif  // NEQSIM_TESTING_TEST_FRAMEWORK_H_
