// Circuit diagrams, rendered either as text for the terminal or as a PDF.
//
// The layout is computed once in the constructor and shared by both
// renderers. Each operation is placed in the leftmost column whose span
// (lowest to highest qubit touched, including qubits a vertical connector
// crosses) is free, so diagrams stay compact without overlapping. A pause
// is drawn as a dashed barrier across every wire.
//
// All renderers use standard textbook notation: boxed gates with math
// labels (R_x(θ), S^†), control dots joined to their targets, ⊕ for
// controlled-X, × for swaps, meter symbols for measurements, and dashed
// red cuts for pauses. The PDF writer has no external dependencies: it
// emits PDF 1.4 drawing commands directly, using the built-in Times-Roman
// and Symbol fonts. A quantikz LaTeX export is also available.

#ifndef NEQSIM_SIMULATOR_BACKEND_CIRCUIT_DIAGRAM_H_
#define NEQSIM_SIMULATOR_BACKEND_CIRCUIT_DIAGRAM_H_

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "simulator_backend/gates.h"

namespace quantum {

class CircuitDiagram {
 public:
  // Lays out `operations` (insertion order) on a `number_of_qubits` register.
  CircuitDiagram(const std::vector<std::unique_ptr<Operation>>& operations,
                 int number_of_qubits);

  // Initial-state labels drawn at the left of each wire, one per qubit,
  // e.g. "|0⟩" or "|ψ_{2}⟩" ("_{...}" marks a subscript, "^{...}" a
  // superscript). Wires without a label show only their index.
  void set_initial_state_labels(std::vector<std::string> labels) {
    initial_state_labels_ = std::move(labels);
  }

  // Box-drawing text diagram in standard notation, e.g.
  //       ┌───┐
  //   q0 ─┤ H ├──●──
  //       └───┘  │
  //   q1 ────────⊕──
  std::string ToText() const;

  // Writes a vector PDF of the diagram to `path`. Returns false (and
  // prints the reason to stderr) if the file cannot be written.
  bool WritePdf(const std::string& path) const;

  // Writes a standalone LaTeX document using the quantikz package, for
  // publication-quality output (compile with pdflatex or on Overleaf).
  // Returns false (and prints the reason to stderr) on failure.
  bool WriteLatex(const std::string& path) const;

 private:
  // How one qubit of an operation is drawn.
  enum class Symbol {
    kControl,  // Filled dot.
    kTargetX,  // Circled plus (target of CNOT / Toffoli).
    kSwap,     // Cross.
    kBox,      // Labeled box.
    kMeter,    // Measurement meter (dial and needle).
  };

  struct Cell {
    int qubit;
    Symbol symbol;
  };

  // One operation as drawn: its symbols plus the vertical span they cover.
  struct Element {
    std::vector<Cell> cells;
    std::string label;      // Plain label, e.g. "RX(π/2)" or "M[ZZ]".
    std::string caption;    // Observable name above a meter, else empty.
    int lowest_qubit = 0;   // Span reserved in the layout...
    int highest_qubit = 0;  // ...from here to here.
    // Join the cells with a vertical line (false for independent
    // per-qubit meters).
    bool connects_cells = true;
    // Draw one tall box over the whole span (multi-qubit gates without
    // controls, multi-qubit observables) instead of per-qubit symbols.
    bool spans_one_box = false;
    bool is_meter = false;  // The tall box holds a meter, not a label.
  };

  struct Column {
    bool is_pause_barrier = false;
    std::vector<Element> elements;
  };

  // Builds the drawable element for one operation.
  static Element MakeElement(const Operation& operation);

  // Initial-state label of `qubit`, or "" if none was set.
  std::string InitialStateLabel(int qubit) const;

  int number_of_qubits_ = 0;
  std::vector<Column> columns_;
  std::vector<std::string> initial_state_labels_;
};

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_CIRCUIT_DIAGRAM_H_
