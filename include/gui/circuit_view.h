// The live circuit diagram, drawn from the built experiment so it shows
// exactly what will run: loops unrolled, custom gates expanded, anneals as
// one block. Clicking a gate selects it (and its line in the editor);
// gates dragged from the palette are written into the file; Delete removes
// the selected gate's statement.
#ifndef NEQSIM_GUI_CIRCUIT_VIEW_H_
#define NEQSIM_GUI_CIRCUIT_VIEW_H_

#include <memory>
#include <set>
#include <vector>

#include <QListWidget>
#include <QWidget>

#include "app/builder.h"

namespace neqsim::gui {

// MIME type of a gate dragged from the palette; the data is its name.
inline constexpr char kGateMimeType[] = "application/x-neqsim-gate";

class CircuitView : public QWidget {
  Q_OBJECT

 public:
  explicit CircuitView(QWidget* parent = nullptr);

  // Shows `built` (may be null: an empty diagram).
  void SetExperiment(std::shared_ptr<const BuiltExperiment> built);

  // Highlights operations without selecting them (those built from the
  // editor's current line).
  void SetLinkedOperations(std::set<int> operations);

  // Marks how far a stepped run has got: every operation before
  // `next_operation` has run. -1 hides the marker.
  void SetExecutionMarker(int next_operation);

  int selected_operation() const { return selected_operation_; }
  void SelectOperation(int operation);

  // Draws the whole diagram (for export) at its natural size.
  QSize DiagramSize() const;
  void RenderDiagram(QPainter& painter) const;

  void SetZoom(double zoom);
  double zoom() const { return zoom_; }

 Q_SIGNALS:
  void OperationSelected(int operation);  // -1: nothing selected.
  // A palette gate dropped on `qubit`, to go after `after_operation`
  // (-1: before every operation).
  void GateDropped(const QString& gate, int qubit, int after_operation);
  void DeleteRequested(int operation);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dragLeaveEvent(QDragLeaveEvent* event) override;
  void dropEvent(QDropEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;

 private:
  // One drawn element: an operation, or a whole anneal.
  struct Item {
    int column = 0;
    int first_operation = 0;
    int last_operation = 0;  // Equal to first unless it is an anneal.
    int top_qubit = 0;
    int bottom_qubit = 0;
    bool anneal = false;
    QString label;
  };

  void Layout();
  QRectF ItemRect(const Item& item) const;
  double ColumnLeft(int column) const;
  double WireY(int qubit) const;
  int QubitAt(double y) const;
  int ColumnAt(double x) const;
  void PaintItem(QPainter& painter, const Item& item, bool selected,
                 bool linked) const;
  void UpdateSize();

  std::shared_ptr<const BuiltExperiment> built_;
  std::vector<Item> items_;
  std::vector<double> column_widths_;
  std::vector<int> item_of_operation_;
  std::set<int> linked_operations_;
  int selected_operation_ = -1;
  int execution_marker_ = -1;
  int number_of_qubits_ = 0;
  double label_width_ = 70.0;
  double zoom_ = 1.0;
  // Drop preview: wire and column under the dragged gate.
  int drop_qubit_ = -1;
  int drop_column_ = -1;
};

// The palette of gates to drag into the diagram.
class GatePalette : public QListWidget {
  Q_OBJECT

 public:
  explicit GatePalette(QWidget* parent = nullptr);

  // The line written into the file for `gate` dropped on qubit `qubit`
  // (0-based within the register) of a register `register_name` with
  // `register_size` qubits that starts at qubit `register_offset` of the
  // whole register (for `expect`, which uses global indices). Multi-qubit
  // gates take the next qubits down.
  static QString StatementFor(const QString& gate, const QString& register_name,
                              int qubit, int register_size, int register_offset);

 protected:
  QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override;
  QStringList mimeTypes() const override;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_CIRCUIT_VIEW_H_
