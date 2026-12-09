// New program from a QUBO: the user types (or pastes) the matrix Q of
// "minimize xᵀQx over x ∈ {0,1}ⁿ"; the dialog shows the Ising problem it
// becomes under x_i = (1 − z_i)/2 and the problem Hamiltonian, checks by
// brute force that both have the same minimum, and writes an editable
// program that anneals it.
#ifndef NEQSIM_GUI_QUBO_DIALOG_H_
#define NEQSIM_GUI_QUBO_DIALOG_H_

#include <optional>
#include <vector>

#include <QDialog>
#include <QString>

class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTextBrowser;

namespace neqsim::gui {

// The text of a program that anneals the QUBO `matrix`: an explicit
// `problem ising` block (fields, couplings, offset), with the QUBO and the
// substitution in comments, then an anneal of `time` and `shots` samples.
QString QuboProgramText(const std::vector<std::vector<double>>& matrix, double time, int shots);

class QuboDialog : public QDialog {
  Q_OBJECT

 public:
  explicit QuboDialog(QWidget* parent = nullptr);

  // The program to open, once the dialog is accepted.
  QString ProgramText();

 private:
  void SetSize(int size);
  void PasteMatrix();
  void UpdatePreview();
  // The matrix in the table, or nothing if a cell is not a number (those
  // cells are marked).
  std::optional<std::vector<std::vector<double>>> Matrix();

  QSpinBox* size_;
  QTableWidget* table_;
  QTextBrowser* preview_;
  QDoubleSpinBox* time_;
  QSpinBox* shots_;
  QLabel* status_;
  QPushButton* create_;
  bool updating_ = false;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_QUBO_DIALOG_H_
