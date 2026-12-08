// The self-test: checks of the installed simulator against brute-force
// matrices and analytic results, run on the user's own machine (Help >
// Self-test in the app, `neqsim selftest` on the command line).

#ifndef NEQSIM_APP_SELF_TEST_H_
#define NEQSIM_APP_SELF_TEST_H_

#include <functional>
#include <string>
#include <vector>

namespace neqsim {

struct SelfTestResult {
  std::string name;
  bool passed = false;
  std::string detail;  // What was compared and how closely it agreed.
  double seconds = 0.0;
};

// Number of checks RunSelfTest() performs.
int SelfTestCount();

// Runs every check in turn. `progress` (optional) is called after each one.
std::vector<SelfTestResult> RunSelfTest(
    const std::function<void(const SelfTestResult&)>& progress = nullptr);

}  // namespace neqsim

#endif  // NEQSIM_APP_SELF_TEST_H_
