#include "gui/preview.h"

#include <chrono>
#include <exception>

#include "app/lexer.h"
#include "app/parser.h"
#include "simulator_backend/common.h"

namespace neqsim::gui {

bool Preview::HasErrors() const {
  for (const Diagnostic& diagnostic : diagnostics) {
    if (diagnostic.severity == Diagnostic::Severity::kError) return true;
  }
  return false;
}

Preview MakePreview(int generation, const std::string& source,
                    const std::string& base_directory, bool estimate) {
  const auto start = std::chrono::steady_clock::now();
  Preview preview;
  preview.generation = generation;

  ParseOutcome outcome = ParseExperiment(source);
  preview.diagnostics = outcome.diagnostics;
  preview.experiment = std::move(outcome.experiment);
  auto error_at = [&](SourceLocation location, const std::string& message) {
    Diagnostic diagnostic;
    diagnostic.location = location;
    diagnostic.message = message;
    preview.diagnostics.push_back(diagnostic);
  };

  if (preview.experiment) {
    try {
      preview.points = ExpandSweeps(*preview.experiment);
      BuildOptions options;
      options.base_directory = base_directory;
      preview.built = std::make_shared<BuiltExperiment>(
          BuildExperiment(*preview.experiment, preview.points.front(), options));
      if (estimate) {
        preview.estimate = EstimateCost(*preview.built, preview.points.size());
        for (const std::string& warning : preview.estimate->warnings) {
          Diagnostic diagnostic;
          diagnostic.severity = Diagnostic::Severity::kWarning;
          diagnostic.location = SourceLocation{1, 1};
          diagnostic.message = warning;
          // Cost warnings are about the anneal's step size when there is one.
          for (const OperationOrigin& origin : preview.built->origins) {
            if (origin.from_anneal) {
              diagnostic.location = origin.location;
              break;
            }
          }
          preview.diagnostics.push_back(diagnostic);
        }
      }
    } catch (const ParseError& error) {
      error_at(error.location(), error.what());
      preview.built.reset();
    } catch (const quantum::Error& error) {
      error_at(SourceLocation{1, 1}, error.message());
      preview.built.reset();
    } catch (const std::exception& error) {
      error_at(SourceLocation{1, 1}, error.what());
      preview.built.reset();
    }
  }
  preview.seconds = std::chrono::duration<double>(
                        std::chrono::steady_clock::now() - start)
                        .count();
  return preview;
}

}  // namespace neqsim::gui
