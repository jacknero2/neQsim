// The live view of the file being edited: parsed, built at its first sweep
// point and costed, again after every pause in typing. Building runs on a
// worker thread (a large register allocates its state), so the editor
// never waits for it.
#ifndef NEQSIM_GUI_PREVIEW_H_
#define NEQSIM_GUI_PREVIEW_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/builder.h"
#include "app/estimate.h"
#include "app/experiment.h"

namespace neqsim::gui {

struct Preview {
  int generation = 0;  // Increases with every edit; stale previews are dropped.
  std::optional<Experiment> experiment;  // Set when the file parses.
  std::vector<SweepPoint> points;
  // The experiment built at its first sweep point, if that succeeded.
  std::shared_ptr<BuiltExperiment> built;
  std::optional<CostEstimate> estimate;
  std::vector<Diagnostic> diagnostics;
  double seconds = 0.0;  // Time to parse, build and estimate.

  bool HasErrors() const;
};

// Parses and builds `source`. Relative file names in the experiment are
// resolved against `base_directory`. With `estimate`, also works out the
// cost (this sets process-wide kernel settings while it measures, so the
// caller skips it while a run is in progress).
Preview MakePreview(int generation, const std::string& source,
                    const std::string& base_directory, bool estimate);

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_PREVIEW_H_
