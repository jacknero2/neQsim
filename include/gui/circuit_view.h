// The live circuit diagram, drawn from the built experiment so it shows
// what will run: each loop once with an arrow back to its start, or
// unrolled (SetFoldLoops); anneals as one block; and custom gates as one
// box each, or expanded into their parts inside a labelled frame
// (SetExpandCustomGates). Clicking a gate selects it (and its line in the editor);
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

  // Marks the diagram as the last version without errors, dimmed under a
  // banner giving `reason` (the file's first error); empty clears it.
  void SetStale(const QString& reason);

  // Highlights operations without selecting them (those built from the
  // editor's current line).
  void SetLinkedOperations(std::set<int> operations);

  // Marks how far a stepped run has got: every operation before
  // `next_operation` has run. -1 hides the marker. `label`, if given,
  // names the stop (an anneal's "s = 0.5") under the marker.
  void SetExecutionMarker(int next_operation, const QString& label = QString());

  int selected_operation() const { return selected_operation_; }
  void SelectOperation(int operation);

  // Draws the whole diagram (for export) at its natural size.
  QSize DiagramSize() const;
  void RenderDiagram(QPainter& painter) const;

  // Drops the green bar at `fraction` of the diagram's width, as a drag
  // there would (for scripted sessions).
  void DropMarkerAt(double fraction);

  void SetZoom(double zoom);
  double zoom() const { return zoom_; }

  // Draws each call of a `gate` definition as the gates it is made of,
  // framed and labelled with its name, instead of one box.
  void SetExpandCustomGates(bool expand);
  bool expand_custom_gates() const { return expand_custom_gates_; }

  // Draws each outermost `for` loop of more than one pass once: its first
  // pass, framed and labelled with the loop, with an arrow back to its
  // start. Off: every pass, unrolled.
  void SetFoldLoops(bool fold);
  bool fold_loops() const { return fold_loops_; }

 Q_SIGNALS:
  void OperationSelected(int operation);  // -1: nothing selected.
  // A palette gate dropped on `qubit`, to go after `after_operation`
  // (-1: before every operation).
  void GateDropped(const QString& gate, int qubit, int after_operation);
  void DeleteRequested(int operation);
  // The green bar dropped: run until every operation before
  // `next_operation` has run.
  void ExecutionMarkerDragged(int next_operation);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dragLeaveEvent(QDragLeaveEvent* event) override;
  void dropEvent(QDropEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;

 private:
  // One drawn element: an operation, a whole anneal, or one part of an
  // expanded custom gate.
  struct Item {
    int column = 0;
    int first_operation = 0;
    int last_operation = 0;  // Equal to first unless it is an anneal.
    int top_qubit = 0;
    int bottom_qubit = 0;
    bool anneal = false;
    int part = -1;           // Index into the origin's parts, or -1.
    bool last_part = true;   // False for every part but an operation's last.
    QString label;
  };

  // The frame around an expanded custom gate, or a folded loop.
  struct Frame {
    int first_column = 0;
    int last_column = 0;
    int top_qubit = 0;
    int bottom_qubit = 0;
    int operation = -1;  // The custom gate's operation; -1 for a loop.
    int passes = 0;      // A folded loop's number of passes; 0 otherwise.
    // A folded loop's last operation (of its last pass), and that of its
    // first pass: a pause on the former but not the latter comes after
    // the loop.
    int last_operation = -1;
    int first_pass_last_operation = -1;
    QString label;
  };

  // A pause line's label and the row it is drawn in, so labels of nearby
  // pauses stack instead of overlapping.
  struct PauseLabel {
    double x = 0.0;
    int row = 0;
    QString text;
  };

  void Layout();
  QRectF ItemRect(const Item& item) const;
  double ColumnLeft(int column) const;
  double WireY(int qubit) const;
  int QubitAt(double y) const;
  int ColumnAt(double x) const;
  void PaintItem(QPainter& painter, const Item& item, bool selected,
                 bool linked) const;
  // An anneal: its schedule A(s), B(s) drawn across the block, ticks where
  // stepping stops, and how far a stepped run has got.
  void PaintAnneal(QPainter& painter, const Item& item, const QRectF& box, bool selected,
                   bool linked) const;
  // How far a stepped run is through the anneal `item`, as s in (0, 1);
  // -1 when it is not inside it.
  double AnnealProgress(const Item& item) const;
  // Where the green bar is (at the start when not stepping), and its label.
  std::pair<double, QString> MarkerPosition() const;
  // Where a bar dragged to `x` snaps, and the operation the run would stop
  // before: the gap between columns nearest x, or anywhere along an anneal.
  std::pair<double, int> DragTarget(double x) const;
  bool NearMarker(const QPointF& point) const;
  // The operation an item draws: the simulator's, or an expanded part.
  const quantum::Operation& ItemOperation(const Item& item) const;
  void LayoutPauseLabels();
  // The rectangle of a frame; loop frames sit just outside the custom-gate
  // frames they may contain.
  QRectF FrameRect(const Frame& frame) const;
  // The lowest point of the wires' gates and of every frame.
  double ContentBottom() const;
  void UpdateSize();
  // Zoom times the automatic enlargement of small diagrams to the space
  // available.
  double Scale() const;

  std::shared_ptr<const BuiltExperiment> built_;
  std::vector<Item> items_;
  std::vector<Frame> frames_;
  std::vector<PauseLabel> pause_labels_;
  std::vector<double> column_widths_;
  std::vector<int> item_of_operation_;
  std::set<int> linked_operations_;
  int selected_operation_ = -1;
  int execution_marker_ = -1;
  QString stale_reason_;  // Non-empty: the file has errors; this is older.
  QString execution_label_;
  bool dragging_marker_ = false;
  double drag_x_ = 0.0;  // Where the dragged bar is, in diagram units.
  int number_of_qubits_ = 0;
  double label_width_ = 70.0;
  double top_margin_ = 34.0;
  double wire_spacing_ = 46.0;
  double zoom_ = 1.0;
  bool expand_custom_gates_ = false;
  bool fold_loops_ = true;
  // Per operation: its pause's number (in circuit order) when it pauses,
  // else -1; and the passes of the folded loop it belongs to, else 0.
  std::vector<int> pause_number_;
  std::vector<int> folded_passes_;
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
  void resizeEvent(QResizeEvent* event) override;

 private:
  void UpdateHeight();
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_CIRCUIT_VIEW_H_
