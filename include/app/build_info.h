// What this binary is: version, source commit, compiler and settings.
// Every run record stores it, so a figure can be traced to the exact build
// that produced it.

#ifndef NEQSIM_APP_BUILD_INFO_H_
#define NEQSIM_APP_BUILD_INFO_H_

#include <string>

namespace neqsim {

struct BuildInfo {
  std::string version;        // e.g. "1.0.0"
  std::string commit;         // Git commit of the source, or "unknown".
  std::string compiler;       // e.g. "GCC 15.2.0"
  std::string flags;          // Optimization and CPU-target flags.
  std::string cpu_target;     // native | x86-64-v3 | portable
  bool simd_kernels = false;  // AVX2 + FMA kernels compiled in.
  std::string openmp;         // OpenMP version, or "none".
  int max_threads = 1;        // Threads available to OpenMP.
};

BuildInfo CurrentBuildInfo();

// One line for logs and the About box: "neQsim 1.0.0 (abc1234), GCC ...".
std::string BuildSummary();

// The citation text for the installed version.
std::string CitationText();

}  // namespace neqsim

#endif  // NEQSIM_APP_BUILD_INFO_H_
