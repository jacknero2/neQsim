// The Inspector: what the selected operation does, with its numbers
// checked: the gate's matrix, how far it is from unitary, whether an
// observable is Hermitian, and where in the file it came from. With
// nothing selected it summarizes the experiment, including the problem
// Hamiltonian of an anneal.
#ifndef NEQSIM_GUI_INSPECTOR_H_
#define NEQSIM_GUI_INSPECTOR_H_

#include <memory>

#include <QTextBrowser>

#include "app/builder.h"

namespace neqsim::gui {

class Inspector : public QTextBrowser {
  Q_OBJECT

 public:
  explicit Inspector(QWidget* parent = nullptr);

  // `seed_in_file`: the file fixes the seed (run { seed = ... }); otherwise
  // each run picks one at random and records it.
  void SetExperiment(std::shared_ptr<const BuiltExperiment> built,
                     std::size_t sweep_points, bool seed_in_file);
  void ShowOperation(int operation);  // -1: the experiment summary.

  // H_P written out in Unicode, e.g. "−1 Z₀Z₁ + 0.5 Z₂ + 3".
  static QString HamiltonianText(const quantum::IsingProblem& problem,
                                 int maximum_terms = 60);

 Q_SIGNALS:
  void LocationClicked(neqsim::SourceLocation location);

 private:
  QString SummaryHtml() const;
  QString OperationHtml(int operation) const;

  std::shared_ptr<const BuiltExperiment> built_;
  std::size_t sweep_points_ = 1;
  bool seed_in_file_ = false;
};

// "0.7071", "−0.5i", "0.5+0.5i": compact complex numbers for tables.
QString FormatComplex(std::complex<double> value, int precision = 4);

// Subscript digits: 12 -> "₁₂".
QString Subscript(int number);

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_INSPECTOR_H_
