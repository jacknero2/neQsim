// neqsim: the command-line tool. Runs experiment files (.nqs) and
// OpenQASM programs headless and writes a run record for each run; the
// same files open in the desktop app.
//
//   neqsim run experiment.nqs        run every sweep point, write a record
//   neqsim check experiment.nqs      parse, build and estimate the cost only
//   neqsim convergence experiment.nqs
//   neqsim rerun runs/<record>       rerun a record with its seeds
//   neqsim export experiment.nqs --qasm | --nqs [-o file]
//   neqsim selftest
//   neqsim version

#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#define NEQSIM_ISATTY _isatty
#define NEQSIM_FILENO _fileno
#else
#include <unistd.h>
#define NEQSIM_ISATTY isatty
#define NEQSIM_FILENO fileno
#endif

#include "app/build_info.h"
#include "app/builder.h"
#include "app/estimate.h"
#include "app/exporters.h"
#include "app/parser.h"
#include "app/platform.h"
#include "app/run_record.h"
#include "app/runner.h"
#include "app/self_test.h"
#include "simulator_backend/common.h"

namespace {

// The folder holding a record folder. With a trailing slash ("runs/x/")
// the path's parent would be the record itself.
std::string RecordParent(const std::string& record_directory) {
  std::filesystem::path path = std::filesystem::path(record_directory).lexically_normal();
  if (!path.has_filename()) path = path.parent_path();
  return path.parent_path().string();
}

namespace fs = std::filesystem;

std::atomic<bool> cancel_requested{false};

void HandleInterrupt(int) { cancel_requested = true; }

constexpr int kExitOk = 0;
constexpr int kExitError = 1;
constexpr int kExitUsage = 2;
constexpr int kExitRefused = 3;
constexpr int kExitCancelled = 130;

const char kUsage[] =
    "Usage: neqsim <command> [options]\n"
    "\n"
    "Commands:\n"
    "  run FILE           Run a program (.nqs or OpenQASM) and write a "
    "run record\n"
    "  check FILE         Check a file and estimate its cost, without "
    "running it\n"
    "  convergence FILE   Rerun with twice the Trotter steps (anneals) or an\n"
    "                     independent code path (circuits) and compare\n"
    "  rerun RECORD       Rerun a run record with its seeds and settings\n"
    "  export FILE        Write the circuit as OpenQASM 3 (--qasm) or a flat\n"
    "                     .nqs file (--nqs)\n"
    "  selftest           Check this installation against analytic results\n"
    "  version            Print the version and build details\n"
    "\n"
    "Options:\n"
    "  --seed N           Override the file's seed\n"
    "  --threads N        Override the thread count (0 = all cores)\n"
    "  --backend B        simd | scalar | auto\n"
    "  --runs DIR         Where run records go (default: runs/ next to the "
    "file)\n"
    "  --no-record        Do not write a run record\n"
    "  --csv              Print results as CSV\n"
    "  -o FILE            Output file for export (default: standard output)\n"
    "  -q, --quiet        Print results only\n";

struct Options {
  std::string command;
  std::string path;
  std::optional<std::uint64_t> seed;
  std::optional<int> threads;
  std::optional<std::string> backend;
  std::string runs_directory;
  bool record = true;
  bool csv = false;
  bool quiet = false;
  std::string export_format;
  std::string output;
};

bool ReadText(const std::string& path, std::string* text) {
  std::ifstream file(path, std::ios::binary);
  if (!file) return false;
  std::ostringstream contents;
  contents << file.rdbuf();
  *text = contents.str();
  return true;
}

// "file:line:col: error: message", the source line, and a caret.
void PrintDiagnostic(const std::string& path, const std::string& source,
                     const neqsim::Diagnostic& diagnostic) {
  const bool error =
      diagnostic.severity == neqsim::Diagnostic::Severity::kError;
  std::cerr << path << ":" << diagnostic.location.line << ":"
            << diagnostic.location.column << ": "
            << (error ? "error" : "warning") << ": " << diagnostic.message
            << "\n";
  if (diagnostic.location.line <= 0) return;
  std::istringstream lines(source);
  std::string line;
  for (int i = 0; i < diagnostic.location.line && std::getline(lines, line);
       ++i) {
  }
  std::cerr << "  " << line << "\n  ";
  for (int i = 1; i < diagnostic.location.column; ++i) {
    std::cerr << (i - 1 < static_cast<int>(line.size()) &&
                          line[static_cast<std::size_t>(i - 1)] == '\t'
                      ? '\t'
                      : ' ');
  }
  std::cerr << "^" << std::string(
                          static_cast<std::size_t>(
                              std::max(0, diagnostic.length - 1)),
                          '~')
            << "\n";
}

std::string Bits(std::size_t value, int width) {
  std::string bits;
  for (int bit = width - 1; bit >= 0; --bit) {
    bits += ((value >> bit) & 1U) ? '1' : '0';
  }
  return bits;
}

std::string FormatValue(double value) {
  if (std::isinf(value)) return value > 0 ? "inf" : "-inf";
  if (std::isnan(value)) return "n/a";
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.6g", value);
  return buffer;
}

std::string SweepText(const neqsim::SweepPoint& point) {
  std::string text;
  for (const auto& [name, value] : point) {
    text += (text.empty() ? "" : ", ") + name + " = " + FormatValue(value);
  }
  return text;
}

// Parses and returns the experiment, printing diagnostics on failure.
std::optional<neqsim::Experiment> Load(const std::string& path,
                                       std::string* source) {
  if (!ReadText(path, source)) {
    std::cerr << "neqsim: cannot read " << path << "\n";
    return std::nullopt;
  }
  neqsim::ParseOutcome outcome = neqsim::ParseExperiment(*source);
  for (const neqsim::Diagnostic& diagnostic : outcome.diagnostics) {
    PrintDiagnostic(path, *source, diagnostic);
  }
  return std::move(outcome.experiment);
}

neqsim::BuildOptions MakeBuildOptions(const Options& options) {
  neqsim::BuildOptions build;
  build.base_directory = fs::path(options.path).parent_path().string();
  if (build.base_directory.empty()) build.base_directory = ".";
  build.seed_override = options.seed;
  build.threads_override = options.threads;
  build.backend_override = options.backend;
  return build;
}

// Progress on one terminal line (only when stderr is a terminal).
void ShowProgress(std::size_t point, std::size_t points, std::size_t step,
                  std::size_t steps) {
  static bool terminal = NEQSIM_ISATTY(NEQSIM_FILENO(stderr)) != 0;
  if (!terminal) return;
  static std::size_t last_percent = 1000;
  const std::size_t percent = steps == 0 ? 100 : step * 100 / steps;
  if (percent == last_percent && step != steps) return;
  last_percent = percent;
  std::fprintf(stderr, "\r  point %zu/%zu  [%-30s] %3zu%%", point + 1, points,
               std::string(percent * 30 / 100, '#').c_str(), percent);
  if (point + 1 == points && step == steps) std::fprintf(stderr, "\r%60s\r", "");
  std::fflush(stderr);
}

void PrintResults(const neqsim::ExperimentResults& results, bool csv) {
  if (csv) {
    std::cout << neqsim::ResultsCsv(results);
    return;
  }
  for (std::size_t i = 0; i < results.points.size(); ++i) {
    const neqsim::PointResult& point = results.points[i];
    std::cout << "\n";
    if (results.points.size() > 1 || !point.point.empty()) {
      std::cout << "Point " << i + 1 << ": " << SweepText(point.point) << "\n";
    }
    for (const auto& measurement : point.measurements) {
      std::cout << "  " << measurement.ToString() << "\n";
    }
    for (const auto& [name, value] : point.metrics) {
      std::printf("  %-28s %s\n", name.c_str(), FormatValue(value).c_str());
    }
    if (!point.counts.empty()) {
      std::cout << "  counts (" << point.shots << " shots";
      std::size_t shown = 0;
      const int width = static_cast<int>(point.measured_qubits.size());
      std::cout << ", most frequent first):\n";
      for (const auto& [outcome, count] : point.counts) {
        if (shown++ == 16) {
          std::cout << "    ... " << point.counts.size() - 16 << " more\n";
          break;
        }
        std::printf("    %s  %6d  %.4f\n", Bits(outcome, width).c_str(), count,
                    static_cast<double>(count) / point.shots);
      }
    }
    if (point.anneal) {
      const auto& anneal = *point.anneal;
      std::cout << "  most likely assignment: "
                << Bits(anneal.result.most_likely_state, point.diagnostics.qubits)
                << "  (" << anneal.result.ground_states.size()
                << " optimal assignment"
                << (anneal.result.ground_states.size() == 1 ? "" : "s")
                << ")\n";
    }
    const neqsim::RunDiagnostics& diagnostics = point.diagnostics;
    std::cout << "  [" << diagnostics.qubits << " qubits, "
              << diagnostics.compiled_steps << " steps, "
              << neqsim::FormatSeconds(diagnostics.simulate_seconds)
              << ", norm drift " << FormatValue(diagnostics.norm_drift)
              << ", seed " << diagnostics.seed << ", " << diagnostics.backend
              << " " << diagnostics.threads << "t]\n";
  }
  if (!results.statistics.empty()) {
    std::cout << "\nStatistics (median, 95% bootstrap interval):\n";
    for (const neqsim::StatisticsRow& row : results.statistics) {
      std::printf("  %-24s %-24s %s  [%s, %s]  n=%d\n",
                  row.group.empty() ? "all" : SweepText(row.group).c_str(),
                  row.metric.c_str(),
                  FormatValue(row.median).c_str(), FormatValue(row.low).c_str(),
                  FormatValue(row.high).c_str(), row.count);
    }
  }
}

int CommandRun(const Options& options) {
  std::string source;
  std::optional<neqsim::Experiment> experiment = Load(options.path, &source);
  if (!experiment) return kExitError;
  neqsim::RunOptions run_options;
  run_options.build = MakeBuildOptions(options);
  try {
    // Estimate first, and refuse runs that will not fit.
    const std::vector<neqsim::SweepPoint> points =
        neqsim::ExpandSweeps(*experiment);
    neqsim::BuiltExperiment first =
        neqsim::BuildExperiment(*experiment, points.front(), run_options.build);
    const neqsim::CostEstimate estimate =
        neqsim::EstimateCost(first, points.size());
    if (!options.quiet) std::cerr << "Estimate: " << estimate.Summary() << "\n";
    for (const std::string& warning : estimate.warnings) {
      std::cerr << "warning: " << warning << "\n";
    }
    if (!estimate.fits_in_memory) {
      std::cerr << "neqsim: refused: " << estimate.refusal << "\n";
      return kExitRefused;
    }
    neqsim::ExperimentResults results = neqsim::RunExperiment(
        *experiment, run_options, options.quiet ? nullptr : ShowProgress,
        &cancel_requested);
    for (const neqsim::Diagnostic& warning : results.warnings) {
      std::cerr << "warning: " << warning.message << "\n";
    }
    PrintResults(results, options.csv);
    if (options.record && !results.points.empty()) {
      std::string directory = options.runs_directory;
      if (directory.empty()) {
        directory = (fs::path(run_options.build.base_directory) / "runs").string();
      }
      neqsim::RecordContext context;
      context.experiment_path = options.path;
      context.experiment_text = source;
      const std::string record =
          neqsim::WriteRunRecord(directory, context, results);
      if (!options.quiet) std::cerr << "Record: " << record << "\n";
    }
    if (results.cancelled) {
      std::cerr << "neqsim: cancelled after " << results.points.size()
                << " point(s)\n";
      return kExitCancelled;
    }
  } catch (const neqsim::ParseError& error) {
    neqsim::Diagnostic diagnostic;
    diagnostic.location = error.location();
    diagnostic.message = error.what();
    PrintDiagnostic(options.path, source, diagnostic);
    return kExitError;
  } catch (const std::exception& error) {
    std::cerr << "neqsim: " << error.what() << "\n";
    return kExitError;
  }
  return kExitOk;
}

int CommandCheck(const Options& options) {
  std::string source;
  std::optional<neqsim::Experiment> experiment = Load(options.path, &source);
  if (!experiment) return kExitError;
  try {
    const std::vector<neqsim::SweepPoint> points =
        neqsim::ExpandSweeps(*experiment);
    neqsim::BuiltExperiment built = neqsim::BuildExperiment(
        *experiment, points.front(), MakeBuildOptions(options));
    const neqsim::CostEstimate estimate =
        neqsim::EstimateCost(built, points.size());
    std::cout << options.path << ": OK\n  " << estimate.Summary() << "\n  "
              << estimate.operations << " operations, "
              << built.pause_labels.size() << " pauses, " << points.size()
              << " sweep point" << (points.size() == 1 ? "" : "s") << "\n";
    if (built.problem) {
      std::cout << "  problem: " << built.problem->number_of_spins()
                << " spins, " << built.problem->couplings().size()
                << " couplings\n";
    }
    for (const std::string& warning : estimate.warnings) {
      std::cout << "  warning: " << warning << "\n";
    }
    if (!estimate.fits_in_memory) {
      std::cout << "  refused: " << estimate.refusal << "\n";
      return kExitRefused;
    }
  } catch (const neqsim::ParseError& error) {
    neqsim::Diagnostic diagnostic;
    diagnostic.location = error.location();
    diagnostic.message = error.what();
    PrintDiagnostic(options.path, source, diagnostic);
    return kExitError;
  }
  return kExitOk;
}

int CommandConvergence(const Options& options) {
  std::string source;
  std::optional<neqsim::Experiment> experiment = Load(options.path, &source);
  if (!experiment) return kExitError;
  try {
    neqsim::RunOptions run_options;
    run_options.build = MakeBuildOptions(options);
    const neqsim::ConvergenceReport report = neqsim::CheckConvergence(
        *experiment, run_options, ShowProgress, &cancel_requested);
    if (report.cancelled) return kExitCancelled;
    std::cout << "Convergence check: " << report.comparison << "\n\n";
    std::printf("  %-28s %14s %14s %12s\n", "metric", "value", "reference",
                "difference");
    for (const neqsim::ConvergenceRow& row : report.rows) {
      std::printf("  %-28s %14s %14s %12s\n", row.metric.c_str(),
                  FormatValue(row.value).c_str(),
                  FormatValue(row.reference).c_str(),
                  FormatValue(row.Difference()).c_str());
    }
    std::printf("\n  state distance (up to phase): %s\n",
                FormatValue(report.state_distance).c_str());
    std::cout << "  " << (report.converged ? "Converged" : "NOT converged")
              << " (tolerance " << FormatValue(report.tolerance)
              << ", relative)\n";
    return report.converged ? kExitOk : kExitError;
  } catch (const neqsim::ParseError& error) {
    neqsim::Diagnostic diagnostic;
    diagnostic.location = error.location();
    diagnostic.message = error.what();
    PrintDiagnostic(options.path, source, diagnostic);
    return kExitError;
  }
}

int CommandRerun(const Options& options) {
  try {
    const neqsim::RunRecord record = neqsim::ReadRunRecord(options.path);
    neqsim::ParseOutcome outcome =
        neqsim::ParseExperiment(record.experiment_text);
    if (!outcome.experiment) {
      for (const auto& diagnostic : outcome.diagnostics) {
        PrintDiagnostic(record.ProgramPath(),
                        record.experiment_text, diagnostic);
      }
      return kExitError;
    }
    neqsim::RunOptions run_options;
    const std::string original =
        record.Program().Get("path").AsString();
    run_options.build.base_directory = fs::path(original).parent_path().string();
    if (run_options.build.base_directory.empty()) {
      run_options.build.base_directory = ".";
    }
    run_options.build.threads_override = record.Threads();
    run_options.build.backend_override = record.Backend();
    run_options.point_seeds = record.PointSeeds();
    neqsim::ExperimentResults results = neqsim::RunExperiment(
        *outcome.experiment, run_options, ShowProgress, &cancel_requested);
    // Compare with the recorded metrics.
    double worst = 0.0;
    const auto& recorded = record.json.Get("points").items();
    for (std::size_t i = 0; i < results.points.size() && i < recorded.size();
         ++i) {
      for (const auto& [name, value] : results.points[i].metrics) {
        if (name == "seconds") continue;
        const neqsim::JsonValue& old_value =
            recorded[i].Get("metrics").Get(name);
        if (old_value.kind() == neqsim::JsonValue::Kind::kNumber &&
            std::isfinite(value)) {
          worst = std::max(worst, std::abs(value - old_value.AsNumber()));
        }
      }
    }
    PrintResults(results, options.csv);
    std::cout << "\nLargest difference from the record: "
              << FormatValue(worst)
              << (worst == 0.0 ? " (reproduced exactly)\n" : "\n");
    if (options.record) {
      neqsim::RecordContext context;
      context.experiment_path = original;
      context.experiment_text = record.experiment_text;
      context.kind = "rerun";
      context.rerun_of = record.directory;
      const std::string directory =
          options.runs_directory.empty()
              ? RecordParent(record.directory)
              : options.runs_directory;
      std::cerr << "Record: "
                << neqsim::WriteRunRecord(directory, context, results) << "\n";
    }
  } catch (const std::exception& error) {
    std::cerr << "neqsim: " << error.what() << "\n";
    return kExitError;
  }
  return kExitOk;
}

int CommandExport(const Options& options) {
  std::string source;
  std::optional<neqsim::Experiment> experiment = Load(options.path, &source);
  if (!experiment) return kExitError;
  try {
    const std::vector<neqsim::SweepPoint> points =
        neqsim::ExpandSweeps(*experiment);
    neqsim::BuiltExperiment built = neqsim::BuildExperiment(
        *experiment, points.front(), MakeBuildOptions(options));
    const std::string text = options.export_format == "qasm"
                                 ? neqsim::ExportOpenQasm3(built)
                                 : neqsim::ExportNeqsim(built);
    if (options.output.empty()) {
      std::cout << text;
    } else {
      std::ofstream file(options.output, std::ios::binary);
      file << text;
      if (!file) {
        std::cerr << "neqsim: cannot write " << options.output << "\n";
        return kExitError;
      }
    }
  } catch (const neqsim::ParseError& error) {
    neqsim::Diagnostic diagnostic;
    diagnostic.location = error.location();
    diagnostic.message = error.what();
    PrintDiagnostic(options.path, source, diagnostic);
    return kExitError;
  } catch (const std::exception& error) {
    std::cerr << "neqsim: " << error.what() << "\n";
    return kExitError;
  }
  return kExitOk;
}

int CommandSelfTest() {
  std::cout << "neQsim self-test (" << neqsim::SelfTestCount() << " checks)\n"
            << neqsim::BuildSummary() << "\n\n";
  int failures = 0;
  neqsim::RunSelfTest([&](const neqsim::SelfTestResult& result) {
    std::cout << (result.passed ? "  PASS  " : "  FAIL  ") << result.name
              << "  (" << neqsim::FormatSeconds(result.seconds) << ")\n"
              << "        " << result.detail << "\n";
    if (!result.passed) ++failures;
  });
  std::cout << "\n"
            << (failures == 0 ? "All checks passed."
                              : std::to_string(failures) + " check(s) FAILED.")
            << "\n";
  return failures == 0 ? kExitOk : kExitError;
}

int CommandVersion() {
  const neqsim::BuildInfo info = neqsim::CurrentBuildInfo();
  std::cout << "neQsim " << info.version << "\n"
            << "  commit       " << info.commit << "\n"
            << "  compiler     " << info.compiler << "\n"
            << "  flags        " << info.flags << "\n"
            << "  cpu target   " << info.cpu_target << "\n"
            << "  kernels      "
            << (info.simd_kernels ? "AVX2 + FMA" : "portable") << "\n"
            << "  OpenMP       " << info.openmp << ", " << info.max_threads
            << " threads\n"
            << "  machine      " << neqsim::ProcessorName() << ", "
            << neqsim::FormatBytes(neqsim::TotalMemoryBytes()) << ", "
            << neqsim::OperatingSystemName() << "\n";
  return kExitOk;
}

}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGINT, HandleInterrupt);
  Options options;
  std::vector<std::string> arguments(argv + 1, argv + argc);
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const std::string& argument = arguments[i];
    auto value = [&]() -> std::string {
      if (i + 1 >= arguments.size()) {
        std::cerr << "neqsim: " << argument << " needs a value\n";
        std::exit(kExitUsage);
      }
      return arguments[++i];
    };
    try {
      if (argument == "-h" || argument == "--help") {
        std::cout << kUsage;
        return kExitOk;
      } else if (argument == "--seed") {
        options.seed = std::stoull(value());
      } else if (argument == "--threads") {
        options.threads = std::stoi(value());
      } else if (argument == "--backend") {
        options.backend = value();
      } else if (argument == "--runs") {
        options.runs_directory = value();
      } else if (argument == "--no-record") {
        options.record = false;
      } else if (argument == "--csv") {
        options.csv = true;
      } else if (argument == "--qasm") {
        options.export_format = "qasm";
      } else if (argument == "--nqs") {
        options.export_format = "nqs";
      } else if (argument == "-o") {
        options.output = value();
      } else if (argument == "-q" || argument == "--quiet") {
        options.quiet = true;
      } else if (!argument.empty() && argument[0] == '-') {
        std::cerr << "neqsim: unknown option " << argument << "\n" << kUsage;
        return kExitUsage;
      } else if (options.command.empty()) {
        options.command = argument;
      } else if (options.path.empty()) {
        options.path = argument;
      } else {
        std::cerr << "neqsim: unexpected argument " << argument << "\n";
        return kExitUsage;
      }
    } catch (const std::exception&) {
      std::cerr << "neqsim: invalid value for " << argument << "\n";
      return kExitUsage;
    }
  }
  if (options.backend && *options.backend != "auto" &&
      *options.backend != "simd" && *options.backend != "scalar") {
    std::cerr << "neqsim: --backend must be simd, scalar or auto\n";
    return kExitUsage;
  }
  const bool needs_path = options.command == "run" ||
                          options.command == "check" ||
                          options.command == "convergence" ||
                          options.command == "rerun" ||
                          options.command == "export";
  if (needs_path && options.path.empty()) {
    std::cerr << "neqsim " << options.command << " needs a file\n" << kUsage;
    return kExitUsage;
  }
  if (options.command == "run") return CommandRun(options);
  if (options.command == "check") return CommandCheck(options);
  if (options.command == "convergence") return CommandConvergence(options);
  if (options.command == "rerun") return CommandRerun(options);
  if (options.command == "export") {
    if (options.export_format.empty()) {
      std::cerr << "neqsim export needs --qasm or --nqs\n";
      return kExitUsage;
    }
    return CommandExport(options);
  }
  if (options.command == "selftest") return CommandSelfTest();
  if (options.command == "version" || options.command == "--version") {
    return CommandVersion();
  }
  std::cerr << (options.command.empty() ? "" : "neqsim: unknown command " +
                                                   options.command + "\n")
            << kUsage;
  return kExitUsage;
}
