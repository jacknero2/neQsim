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
  // `trails` holds, per qubit, its earlier vectors (oldest first), drawn
  // as a fading path: how each qubit moved while stepping.
  void SetVectors(std::vector<BlochVector> vectors, std::vector<QString> names,
                  std::vector<std::vector<BlochVector>> trails = {});

 protected:
  void contextMenuEvent(QContextMenuEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  void UpdateHeight();
  // Spheres per row, and the size of each one's square.
  int Columns() const;
  double CellSize() const;

  std::vector<BlochVector> vectors_;
  std::vector<QString> names_;
  std::vector<std::vector<BlochVector>> trails_;
};

class StateView : public QWidget {
  Q_OBJECT

 public:
  explicit StateView(QWidget* parent = nullptr);

  // Shows `state`; `caption` says which state it is ("at pause 'oracle'",
  // "final state, T = 5"). `qubit_names` labels the qubits.
  // With `continue_trail`, the Bloch view keeps the vectors of the states
  // shown before (stepping) and draws each qubit's path; otherwise it
  // starts afresh.
  void SetState(const quantum::QuantumState& state, const QString& caption,
                const std::vector<QString>& qubit_names, bool continue_trail = false);
  void Clear(const QString& message);

  // Shows one of the pages: "Amplitudes", "Probabilities", "Bloch vectors"
  // or "Entanglement".
  void ShowPage(const QString& name);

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
  std::vector<std::vector<BlochVector>> trails_;  // Per qubit, oldest first.
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_STATE_VIEW_H_
