// Run records: one folder per run, holding everything needed to trace a
// result to the exact input, build and settings behind it, and to rerun it.
//
//   runs/2026-12-08_14-03-22_ghz/
//     experiment.nqs     exact copy of the input file
//     record.json        build, machine, settings, seeds, results, timings
//     results.csv        one row per sweep point: sweep values and metrics
//     statistics.csv     medians and intervals (with `statistics over`)
//     counts.csv         sampled outcomes (with `measure ... shots`)
//     probabilities.csv  final state of the last point (up to 16 qubits)

#ifndef NEQSIM_APP_RUN_RECORD_H_
#define NEQSIM_APP_RUN_RECORD_H_

#include <cstdint>
#include <string>
#include <vector>

#include "app/json.h"
#include "app/runner.h"

namespace neqsim {

// What produced the results being recorded.
struct RecordContext {
  std::string experiment_path;  // As given by the user.
  std::string experiment_text;  // The exact text that was run.
  std::string kind = "run";     // "run" or "rerun".
  std::string rerun_of;         // Record folder, for reruns.
};

// Writes a record folder under `runs_directory` (created if needed) and
// returns its path. Throws std::runtime_error if it cannot be written.
std::string WriteRunRecord(const std::string& runs_directory,
                           const RecordContext& context,
                           const ExperimentResults& results);

struct RunRecord {
  std::string directory;
  std::string experiment_text;
  JsonValue json;

  std::string Name() const;     // The program's name.
  // The record's description of the program: name, path, fingerprint and
  // the file name of its copy. (Records written before the rename call
  // it "experiment"; both are read.)
  const JsonValue& Program() const;
  // The record's copy of the program: <directory>/program.nqs, or
  // experiment.nqs in older records.
  std::string ProgramPath() const;
  std::string Created() const;  // ISO time the record was written.
  // Seed of each sweep point, in order.
  std::vector<std::uint64_t> PointSeeds() const;
  int Threads() const;
  std::string Backend() const;
};

// Reads a record folder. Throws std::runtime_error if it is not one.
RunRecord ReadRunRecord(const std::string& directory);

// Every record folder under `runs_directory`, newest first.
std::vector<RunRecord> ListRunRecords(const std::string& runs_directory);

// A 64-bit FNV-1a hash of `text`, as 16 hex digits: identifies the exact
// input of a run (a fingerprint, not a security measure).
std::string Fingerprint(const std::string& text);

// Sweep values and metrics of every point as CSV text (the contents of
// results.csv).
std::string ResultsCsv(const ExperimentResults& results);

}  // namespace neqsim

#endif  // NEQSIM_APP_RUN_RECORD_H_
