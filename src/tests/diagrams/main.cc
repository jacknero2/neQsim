// Tests for the text, PDF, and LaTeX circuit diagram writers.
//
// Build and run:  make tests/diagrams && ./build/debug/bin/tests/diagrams
// All test programs:  make test

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "simulator_backend/circuit_diagram.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/observable.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;
using testing::Placed;

// Scratch directory for files written by the diagram tests.
std::filesystem::path TemporaryDirectory() {
  std::filesystem::path directory =
      std::filesystem::temp_directory_path() / "quantum_simulator_tests";
  std::filesystem::create_directories(directory);
  return directory;
}

// Entire contents of a file.
std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), {});
}


void TestDiagrams(TestContext& test) {
  std::vector<std::unique_ptr<Operation>> operations;
  operations.push_back(Placed(Gate::Hadamard(), {0}));
  operations.push_back(Placed(Gate::CNOT(), {0, 1}, /*pause=*/true));
  operations.push_back(Placed(Gate::Swap(), {1, 2}));
  auto measurement = std::make_unique<Measurement>();
  measurement->set_qubits({0, 1, 2});
  operations.push_back(std::move(measurement));

  CircuitDiagram diagram(operations, 3);
  diagram.set_initial_state_labels({"|0⟩", "|0⟩", "|ψ_{2}⟩"});

  const std::string text = diagram.ToText();
  for (const char* symbol :
       {"┤ H ├", "●", "⊕", "×", "░", "┤ M ├", "|ψ2⟩"}) {
    test.Expect(text.find(symbol) != std::string::npos,
                std::string("Text diagram contains ") + symbol);
  }

  const std::filesystem::path directory = TemporaryDirectory();
  const std::filesystem::path pdf = directory / "diagram.pdf";
  test.Expect(diagram.WritePdf(pdf.string()), "PDF written");
  const std::string pdf_bytes = ReadFile(pdf);
  test.Expect(pdf_bytes.rfind("%PDF-1.4", 0) == 0, "PDF header present");
  test.Expect(pdf_bytes.find("%%EOF") != std::string::npos,
              "PDF trailer present");

  const std::filesystem::path tex = directory / "diagram.tex";
  test.Expect(diagram.WriteLatex(tex.string()), "LaTeX written");
  const std::string latex = ReadFile(tex);
  for (const char* command : {"\\ctrl{1}", "\\targ{}", "\\swap{1}",
                              "\\meter{}", "\\slice", "\\psi"}) {
    test.Expect(latex.find(command) != std::string::npos,
                std::string("LaTeX contains ") + command);
  }
  std::filesystem::remove_all(directory);
}

constexpr testing::TestCase kTestCases[] = {
    {"Diagrams", TestDiagrams},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Diagrams", quantum::kTestCases);
}
