#include "app/run_record.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

#include "app/build_info.h"
#include "app/platform.h"

namespace neqsim {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaximumRecordedCounts = 4096;
constexpr int kMaximumProbabilityQubits = 16;

std::string LocalTime(const char* format) {
  const std::time_t now = std::time(nullptr);
  std::tm local{};
#if defined(_WIN32)
  localtime_s(&local, &now);
#else
  localtime_r(&now, &local);
#endif
  char buffer[64];
  std::strftime(buffer, sizeof(buffer), format, &local);
  return buffer;
}

std::string Bits(std::size_t value, int width) {
  std::string bits;
  for (int bit = width - 1; bit >= 0; --bit) {
    bits += ((value >> bit) & 1U) ? '1' : '0';
  }
  return bits;
}

// A CSV field, quoted when it holds a comma, quote or newline.
std::string CsvField(const std::string& text) {
  if (text.find_first_of(",\"\n") == std::string::npos) return text;
  std::string quoted = "\"";
  for (char character : text) {
    quoted += character;
    if (character == '"') quoted += '"';
  }
  return quoted + "\"";
}

std::string CsvNumber(double value) {
  if (std::isnan(value)) return "";
  if (std::isinf(value)) return value > 0 ? "inf" : "-inf";
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.12g", value);
  return buffer;
}

void WriteFile(const fs::path& path, const std::string& text) {
  std::ofstream file(path, std::ios::binary);
  file << text;
  if (!file) throw std::runtime_error("Cannot write " + path.string());
}

std::string ReadFile(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) throw std::runtime_error("Cannot read " + path.string());
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}

// A folder-safe version of the experiment's file name.
std::string SafeName(const std::string& path) {
  std::string name = fs::path(path).stem().string();
  if (name.empty()) name = "program";
  for (char& character : name) {
    if (!std::isalnum(static_cast<unsigned char>(character)) &&
        character != '-' && character != '_') {
      character = '_';
    }
  }
  return name;
}

JsonValue SweepJson(const SweepPoint& point) {
  JsonValue sweep = JsonValue::Object();
  for (const auto& [name, value] : point) sweep.Set(name, value);
  return sweep;
}

JsonValue PointJson(const PointResult& point) {
  JsonValue json = JsonValue::Object();
  json.Set("sweep", SweepJson(point.point));
  json.Set("seed", std::to_string(point.diagnostics.seed));
  JsonValue metrics = JsonValue::Object();
  for (const auto& [name, value] : point.metrics) metrics.Set(name, value);
  json.Set("metrics", metrics);

  const RunDiagnostics& diagnostics = point.diagnostics;
  JsonValue details = JsonValue::Object();
  details.Set("qubits", diagnostics.qubits);
  details.Set("operations", static_cast<double>(diagnostics.operations));
  details.Set("compiled_steps",
              static_cast<double>(diagnostics.compiled_steps));
  JsonValue blocks = JsonValue::Object();
  for (const auto& [size, count] : diagnostics.block_sizes) {
    blocks.Set(std::to_string(size) + "q", count);
  }
  details.Set("fused_blocks", blocks);
  details.Set("norm_drift", diagnostics.norm_drift);
  details.Set("build_seconds", diagnostics.build_seconds);
  details.Set("compile_seconds", diagnostics.compile_seconds);
  details.Set("simulate_seconds", diagnostics.simulate_seconds);
  details.Set("analysis_seconds", diagnostics.analysis_seconds);
  details.Set("backend", diagnostics.backend);
  details.Set("threads", diagnostics.threads);
  json.Set("diagnostics", details);

  if (!point.measurements.empty()) {
    JsonValue measurements = JsonValue::Array();
    for (const auto& measurement : point.measurements) {
      JsonValue entry = JsonValue::Object();
      entry.Set("label", measurement.label);
      JsonValue qubits = JsonValue::Array();
      for (int qubit : measurement.qubits) qubits.Append(qubit);
      entry.Set("qubits", qubits);
      JsonValue bits = JsonValue::Array();
      for (int bit : measurement.bits) bits.Append(bit);
      entry.Set("bits", bits);
      entry.Set("value", measurement.value);
      entry.Set("probability", measurement.probability);
      measurements.Append(entry);
    }
    json.Set("mid_circuit_measurements", measurements);
  }
  if (!point.counts.empty()) {
    JsonValue counts = JsonValue::Object();
    const int width = static_cast<int>(point.measured_qubits.size());
    std::size_t written = 0;
    for (const auto& [outcome, count] : point.counts) {
      if (written++ == kMaximumRecordedCounts) break;
      counts.Set(Bits(outcome, width), count);
    }
    JsonValue measured = JsonValue::Array();
    for (int qubit : point.measured_qubits) measured.Append(qubit);
    json.Set("measured_qubits", measured);
    json.Set("shots", point.shots);
    json.Set("counts", counts);
  }
  if (point.anneal) {
    const AnnealMetrics& anneal = *point.anneal;
    JsonValue details_json = JsonValue::Object();
    details_json.Set("anneal_time", anneal.anneal_time);
    details_json.Set("steps", anneal.steps);
    details_json.Set("ground_energy", anneal.result.ground_state_energy);
    details_json.Set("maximum_energy", anneal.maximum_energy);
    JsonValue ground = JsonValue::Array();
    for (std::size_t index : anneal.result.ground_states) {
      ground.Append(static_cast<double>(index));
    }
    details_json.Set("ground_states", ground);
    details_json.Set("most_likely_state",
                     static_cast<double>(anneal.result.most_likely_state));
    json.Set("anneal", details_json);
  }
  return json;
}

}  // namespace

std::string Fingerprint(const std::string& text) {
  std::uint64_t hash = 0xcbf29ce484222325ULL;
  for (char character : text) {
    hash ^= static_cast<unsigned char>(character);
    hash *= 0x100000001b3ULL;
  }
  char buffer[17];
  std::snprintf(buffer, sizeof(buffer), "%016llx",
                static_cast<unsigned long long>(hash));
  return buffer;
}

std::string ResultsCsv(const ExperimentResults& results) {
  if (results.points.empty()) return "";
  // Columns: every sweep variable and every metric seen, in first-seen
  // order (points can differ when a report line filters metrics).
  std::vector<std::string> sweep_names;
  std::vector<std::string> metric_names;
  for (const PointResult& point : results.points) {
    for (const auto& entry : point.point) {
      if (std::find(sweep_names.begin(), sweep_names.end(), entry.first) ==
          sweep_names.end()) {
        sweep_names.push_back(entry.first);
      }
    }
    for (const auto& metric : point.metrics) {
      if (std::find(metric_names.begin(), metric_names.end(), metric.first) ==
          metric_names.end()) {
        metric_names.push_back(metric.first);
      }
    }
  }
  std::string csv = "point";
  for (const std::string& name : sweep_names) csv += "," + CsvField(name);
  csv += ",seed";
  for (const std::string& name : metric_names) csv += "," + CsvField(name);
  csv += "\n";
  for (std::size_t i = 0; i < results.points.size(); ++i) {
    const PointResult& point = results.points[i];
    csv += std::to_string(i + 1);
    for (const std::string& name : sweep_names) {
      std::string value;
      for (const auto& entry : point.point) {
        if (entry.first == name) value = CsvNumber(entry.second);
      }
      csv += "," + value;
    }
    csv += "," + std::to_string(point.diagnostics.seed);
    for (const std::string& name : metric_names) {
      std::string value;
      for (const auto& metric : point.metrics) {
        if (metric.first == name) value = CsvNumber(metric.second);
      }
      csv += "," + value;
    }
    csv += "\n";
  }
  return csv;
}

std::string WriteRunRecord(const std::string& runs_directory,
                           const RecordContext& context,
                           const ExperimentResults& results) {
  const std::string name = SafeName(context.experiment_path);
  const std::string stamp = LocalTime("%Y-%m-%d_%H-%M-%S");
  fs::path directory = fs::path(runs_directory) / (stamp + "_" + name);
  for (int suffix = 2; fs::exists(directory); ++suffix) {
    directory = fs::path(runs_directory) /
                (stamp + "_" + name + "_" + std::to_string(suffix));
  }
  std::error_code error;
  fs::create_directories(directory, error);
  if (error) {
    throw std::runtime_error("Cannot create " + directory.string() + ": " +
                             error.message());
  }

  WriteFile(directory / "program.nqs", context.experiment_text);

  JsonValue record = JsonValue::Object();
  record.Set("format", "neqsim-run-record");
  record.Set("format_version", 1);
  record.Set("created", LocalTime("%Y-%m-%dT%H:%M:%S%z"));
  record.Set("kind", context.kind);
  if (!context.rerun_of.empty()) record.Set("rerun_of", context.rerun_of);

  JsonValue experiment = JsonValue::Object();
  experiment.Set("name", name);
  experiment.Set("path", context.experiment_path);
  experiment.Set("fingerprint_fnv1a64", Fingerprint(context.experiment_text));
  experiment.Set("copy", "program.nqs");
  record.Set("program", experiment);

  const BuildInfo build = CurrentBuildInfo();
  JsonValue build_json = JsonValue::Object();
  build_json.Set("version", build.version);
  build_json.Set("commit", build.commit);
  build_json.Set("compiler", build.compiler);
  build_json.Set("flags", build.flags);
  build_json.Set("cpu_target", build.cpu_target);
  build_json.Set("simd_kernels", build.simd_kernels);
  build_json.Set("openmp", build.openmp);
  record.Set("build", build_json);

  JsonValue machine = JsonValue::Object();
  machine.Set("operating_system", OperatingSystemName());
  machine.Set("processor", ProcessorName());
  machine.Set("total_memory_bytes", static_cast<double>(TotalMemoryBytes()));
  machine.Set("max_threads", build.max_threads);
  record.Set("machine", machine);

  JsonValue points = JsonValue::Array();
  for (const PointResult& point : results.points) points.Append(PointJson(point));
  record.Set("points", points);
  if (!results.statistics.empty()) {
    JsonValue statistics = JsonValue::Array();
    for (const StatisticsRow& row : results.statistics) {
      JsonValue entry = JsonValue::Object();
      entry.Set("group", SweepJson(row.group));
      entry.Set("metric", row.metric);
      entry.Set("median", row.median);
      entry.Set("low_95", row.low);
      entry.Set("high_95", row.high);
      entry.Set("count", row.count);
      statistics.Append(entry);
    }
    record.Set("statistics", statistics);
  }
  record.Set("cancelled", results.cancelled);
  record.Set("total_seconds", results.total_seconds);
  WriteFile(directory / "record.json", record.Write());
  WriteFile(directory / "results.csv", ResultsCsv(results));

  if (!results.statistics.empty()) {
    std::string csv = "group,metric,median,low_95,high_95,count\n";
    for (const StatisticsRow& row : results.statistics) {
      std::string group;
      for (const auto& [variable, value] : row.group) {
        group += (group.empty() ? "" : "; ") + variable + "=" +
                 CsvNumber(value);
      }
      csv += CsvField(group) + "," + CsvField(row.metric) + "," +
             CsvNumber(row.median) + "," + CsvNumber(row.low) + "," +
             CsvNumber(row.high) + "," + std::to_string(row.count) + "\n";
    }
    WriteFile(directory / "statistics.csv", csv);
  }

  std::string counts_csv;
  for (std::size_t i = 0; i < results.points.size(); ++i) {
    const PointResult& point = results.points[i];
    const int width = static_cast<int>(point.measured_qubits.size());
    for (const auto& [outcome, count] : point.counts) {
      counts_csv += std::to_string(i + 1) + "," + Bits(outcome, width) + "," +
                    std::to_string(count) + "\n";
    }
  }
  if (!counts_csv.empty()) {
    WriteFile(directory / "counts.csv", "point,outcome,count\n" + counts_csv);
  }

  if (!results.points.empty() && results.points.back().final_state) {
    const quantum::QuantumState& state = *results.points.back().final_state;
    if (state.number_of_qubits() <= kMaximumProbabilityQubits) {
      std::string csv = "index,bits,real,imaginary,probability\n";
      for (std::size_t i = 0; i < state.dimension(); ++i) {
        const quantum::Complex amplitude = state.amplitudes()[i];
        csv += std::to_string(i) + "," + Bits(i, state.number_of_qubits()) +
               "," + CsvNumber(amplitude.real()) + "," +
               CsvNumber(amplitude.imag()) + "," +
               CsvNumber(std::norm(amplitude)) + "\n";
      }
      WriteFile(directory / "probabilities.csv", csv);
    }
  }
  return directory.string();
}

std::string RunRecord::Name() const { return Program().Get("name").AsString(); }

const JsonValue& RunRecord::Program() const {
  return json.Has("program") ? json.Get("program") : json.Get("experiment");
}

std::string RunRecord::ProgramPath() const {
  const std::string copy = Program().Get("copy").AsString();
  return (fs::path(directory) / (copy.empty() ? "program.nqs" : copy)).string();
}

std::string RunRecord::Created() const { return json.Get("created").AsString(); }

std::vector<std::uint64_t> RunRecord::PointSeeds() const {
  std::vector<std::uint64_t> seeds;
  for (const JsonValue& point : json.Get("points").items()) {
    seeds.push_back(std::stoull(point.Get("seed").AsString()));
  }
  return seeds;
}

int RunRecord::Threads() const {
  const auto& points = json.Get("points").items();
  if (points.empty()) return 0;
  return static_cast<int>(
      points.front().Get("diagnostics").Get("threads").AsNumber());
}

std::string RunRecord::Backend() const {
  const auto& points = json.Get("points").items();
  if (points.empty()) return "auto";
  return points.front().Get("diagnostics").Get("backend").AsString();
}

RunRecord ReadRunRecord(const std::string& directory) {
  RunRecord record;
  record.directory = directory;
  record.json = JsonValue::Parse(ReadFile(fs::path(directory) / "record.json"));
  if (record.json.Get("format").AsString() != "neqsim-run-record") {
    throw std::runtime_error(directory + " is not a neQsim run record");
  }
  record.experiment_text = ReadFile(record.ProgramPath());
  return record;
}

std::vector<RunRecord> ListRunRecords(const std::string& runs_directory) {
  std::vector<RunRecord> records;
  std::error_code error;
  if (!fs::is_directory(runs_directory, error)) return records;
  for (const fs::directory_entry& entry :
       fs::directory_iterator(runs_directory, error)) {
    if (!entry.is_directory() || !fs::exists(entry.path() / "record.json")) {
      continue;
    }
    try {
      records.push_back(ReadRunRecord(entry.path().string()));
    } catch (const std::exception&) {
      // Skip folders that are not readable records.
    }
  }
  std::sort(records.begin(), records.end(),
            [](const RunRecord& a, const RunRecord& b) {
              return a.directory > b.directory;  // Names start with the time.
            });
  return records;
}

}  // namespace neqsim
