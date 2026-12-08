#include "app/build_info.h"

#include <string>

#ifdef _OPENMP
#include <omp.h>
#endif

#include "simulator_backend/kernels.h"

// CMake defines these; the plain Makefile build falls back to these values.
#ifndef NEQSIM_VERSION
#define NEQSIM_VERSION "1.0.0-dev"
#endif
#ifndef NEQSIM_GIT_COMMIT
#define NEQSIM_GIT_COMMIT "unknown"
#endif
#ifndef NEQSIM_BUILD_FLAGS
#define NEQSIM_BUILD_FLAGS "unknown (Makefile build)"
#endif
#ifndef NEQSIM_CPU_TARGET
#define NEQSIM_CPU_TARGET "unknown"
#endif

namespace neqsim {

BuildInfo CurrentBuildInfo() {
  BuildInfo info;
  info.version = NEQSIM_VERSION;
  info.commit = NEQSIM_GIT_COMMIT;
#if defined(__clang__)
  info.compiler = "Clang " __clang_version__;
#elif defined(__GNUC__)
  info.compiler = "GCC " __VERSION__;
#elif defined(_MSC_VER)
  info.compiler = "MSVC " + std::to_string(_MSC_VER);
#else
  info.compiler = "unknown";
#endif
  info.flags = NEQSIM_BUILD_FLAGS;
  info.cpu_target = NEQSIM_CPU_TARGET;
  info.simd_kernels = quantum::SimdKernelsAvailable();
#ifdef _OPENMP
  info.openmp = std::to_string(_OPENMP);
  info.max_threads = omp_get_max_threads();
#else
  info.openmp = "none";
  info.max_threads = 1;
#endif
  return info;
}

std::string BuildSummary() {
  const BuildInfo info = CurrentBuildInfo();
  return "neQsim " + info.version + " (" + info.commit + "), " +
         info.compiler + ", " +
         (info.simd_kernels ? "AVX2 kernels" : "portable kernels") + ", " +
         std::to_string(info.max_threads) + " threads";
}

std::string CitationText() {
  const BuildInfo info = CurrentBuildInfo();
  return "neQsim: a state-vector quantum circuit and annealing simulator, "
         "version " +
         info.version + " (commit " + info.commit +
         ").\n\n"
         "@software{neqsim,\n"
         "  title   = {neQsim: a state-vector quantum circuit and annealing "
         "simulator},\n"
         "  version = {" +
         info.version + "},\n  note    = {commit " + info.commit +
         "}\n}\n";
}

}  // namespace neqsim
