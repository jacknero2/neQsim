// Views of a quantum state: the largest amplitudes, the probability
// distribution, each qubit's Bloch vector, and entanglement entropies.
// Shown after a run and at every pause while stepping.
#ifndef NEQSIM_GUI_STATE_VIEW_H_
#define NEQSIM_GUI_STATE_VIEW_H_

#include <vector>

#include <QString>
#include <QWidget>

#include "app/analysis.h"
#include "simulator_backend/qubit.h"

class QLabel;
class QTabWidget;
class QTableWidget;

namespace neqsim::gui {

class PlotWidget;

// A grid of Bloch spheres, one per qubit.
class BlochSpheres : public QWidget {
  Q_OBJECT

 public:
  explicit BlochSpheres(QWidget* parent = nullptr);
  void SetVectors(std::vector<BlochVector> vectors, std::vector<QString> names);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  void UpdateHeight();

  std::vector<BlochVector> vectors_;
  std::vector<QString> names_;
};

class StateView : public QWidget {
  Q_OBJECT

 public:
  explicit StateView(QWidget* parent = nullptr);

  // Shows `state`; `caption` says which state it is ("at pause 'oracle'",
  // "final state, T = 5"). `qubit_names` labels the qubits.
  void SetState(const quantum::QuantumState& state, const QString& caption,
                const std::vector<QString>& qubit_names);
  void Clear(const QString& message);

  // The basis state's bits, qubit 0 first: "0110".
  static QString BasisLabel(std::size_t index, int number_of_qubits);

 private:
  QLabel* caption_;
  QTabWidget* tabs_;
  QTableWidget* amplitudes_;
  PlotWidget* probabilities_;
  BlochSpheres* bloch_;
  QLabel* bloch_note_;
  QTableWidget* entanglement_;
  QLabel* entanglement_note_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_STATE_VIEW_H_
