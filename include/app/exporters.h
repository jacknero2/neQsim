// Writing a built circuit back out as text: OpenQASM 3 for other tools,
// or a flat .nqs file (loops, custom gates and anneal blocks expanded into
// individual gates).

#ifndef NEQSIM_APP_EXPORTERS_H_
#define NEQSIM_APP_EXPORTERS_H_

#include <string>

#include "app/builder.h"

namespace neqsim {

// OpenQASM 3 text of the circuit: preparation of the initial state,
// gates, mid-circuit and final measurements. Gates without an OpenQASM 3
// standard name (RZZ, iSWAP) are emitted with a definition. Throws
// std::runtime_error for what OpenQASM cannot express: matrix-defined
// gates and random initial states. Expectation values and pauses become
// comments.
std::string ExportOpenQasm3(const BuiltExperiment& built);

// A flat .nqs experiment equivalent to the built circuit. Matrix-defined
// gates become unitary definitions.
std::string ExportNeqsim(const BuiltExperiment& built);

}  // namespace neqsim

#endif  // NEQSIM_APP_EXPORTERS_H_
