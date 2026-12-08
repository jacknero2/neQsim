// Reads experiment files (.nqs) and OpenQASM 2/3 programs into an
// Experiment. A file whose first statement is `OPENQASM 2.0` or
// `OPENQASM 3` is read as OpenQASM: its top-level statements form the
// circuit, and trailing measurements become a sampled final measurement.

#ifndef NEQSIM_APP_PARSER_H_
#define NEQSIM_APP_PARSER_H_

#include <optional>
#include <string>
#include <vector>

#include "app/experiment.h"

namespace neqsim {

struct ParseOutcome {
  std::optional<Experiment> experiment;  // Set when there were no errors.
  std::vector<Diagnostic> diagnostics;   // Errors and warnings, in order.
};

// Parses `source`. Stops at the first error, which is reported with its
// line and column.
ParseOutcome ParseExperiment(const std::string& source);

// Words with a meaning in experiment files, for highlighting and
// completion.
std::vector<std::string> KeywordNames();

}  // namespace neqsim

#endif  // NEQSIM_APP_PARSER_H_
