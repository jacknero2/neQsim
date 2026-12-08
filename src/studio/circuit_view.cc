#include "gui/circuit_view.h"

#include <algorithm>
#include <cmath>

#include <QContextMenuEvent>
#include <QDrag>
#include <QDragEnterEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include "simulator_backend/gates.h"
#include "simulator_backend/observable.h"

namespace neqsim::gui {

namespace {

constexpr double kTopMargin = 34.0;
constexpr double kWireSpacing = 46.0;
constexpr double kBoxHeight = 30.0;
constexpr double kColumnGap = 12.0;
constexpr double kMinimumColumnWidth = 34.0;
constexpr double kAnnealWidth = 170.0;

const QColor kWireColor(90, 90, 90);
const QColor kGateFill(232, 240, 254);
const QColor kGateBorder(52, 92, 170);
const QColor kSelectedFill(255, 214, 120);
const QColor kLinkedFill(255, 240, 190);

QFont DiagramFont() {
  QFont font;
  font.setPixelSize(13);
  return font;
}

QString Readable(const std::string& label) {
  QString text = QString::fromStdString(label);
  text.replace(QStringLiteral("<"), QStringLiteral("⟨"));
  text.replace(QStringLiteral(">"), QStringLiteral("⟩"));
  return text;
}

}  // namespace

CircuitView::CircuitView(QWidget* parent) : QWidget(parent) {
  setAcceptDrops(true);
  setFocusPolicy(Qt::ClickFocus);
  setAutoFillBackground(true);
  QPalette background = palette();
  background.setColor(QPalette::Window, Qt::white);
  setPalette(background);
  UpdateSize();
}

void CircuitView::SetExperiment(std::shared_ptr<const BuiltExperiment> built) {
  built_ = std::move(built);
  Layout();
  if (!built_ || selected_operation_ >= static_cast<int>(item_of_operation_.size())) {
    selected_operation_ = -1;
  }
  UpdateSize();
  update();
}

void CircuitView::SetLinkedOperations(std::set<int> operations) {
  linked_operations_ = std::move(operations);
  update();
}

void CircuitView::SetExecutionMarker(int next_operation) {
  execution_marker_ = next_operation;
  update();
}

void CircuitView::SelectOperation(int operation) {
  selected_operation_ = operation;
  update();
}

void CircuitView::SetZoom(double zoom) {
  zoom_ = std::clamp(zoom, 0.3, 3.0);
  UpdateSize();
  update();
}

void CircuitView::Layout() {
  items_.clear();
  column_widths_.clear();
  item_of_operation_.clear();
  number_of_qubits_ = 0;
  if (!built_ || !built_->simulator) return;

  const auto& operations = built_->simulator->operations();
  number_of_qubits_ = built_->simulator->number_of_qubits();
  item_of_operation_.assign(operations.size(), -1);
  std::vector<int> next_free(static_cast<std::size_t>(number_of_qubits_), 0);
  auto barrier = [&] {
    const int column = *std::max_element(next_free.begin(), next_free.end());
    std::fill(next_free.begin(), next_free.end(), column);
  };
  const QFontMetricsF metrics(DiagramFont());
  auto widen = [&](int column, double width) {
    if (static_cast<int>(column_widths_.size()) <= column) {
      column_widths_.resize(static_cast<std::size_t>(column) + 1, kMinimumColumnWidth);
    }
    column_widths_[static_cast<std::size_t>(column)] =
        std::max(column_widths_[static_cast<std::size_t>(column)], width);
  };

  const int count = static_cast<int>(operations.size());
  for (int index = 0; index < count; ++index) {
    const bool anneal = index < static_cast<int>(built_->origins.size()) &&
                        built_->origins[static_cast<std::size_t>(index)].from_anneal;
    Item item;
    item.first_operation = index;
    item.last_operation = index;
    item.anneal = anneal;
    if (anneal) {
      // The whole anneal is one block across the register.
      int last = index;
      while (last + 1 < count &&
             last + 1 < static_cast<int>(built_->origins.size()) &&
             built_->origins[static_cast<std::size_t>(last + 1)].from_anneal &&
             !operations[static_cast<std::size_t>(last)]->pause_after()) {
        ++last;
      }
      item.last_operation = last;
      item.top_qubit = 0;
      item.bottom_qubit = std::max(0, number_of_qubits_ - 1);
      barrier();
      item.column = next_free.empty() ? 0 : next_free.front();
      QString details;
      if (built_->schedule) {
        details = QStringLiteral("T = %1 · %2 steps")
                      .arg(built_->schedule->total_time)
                      .arg(built_->schedule->number_of_steps);
      }
      item.label = QStringLiteral("anneal\n%1\n%2 gates")
                       .arg(details)
                       .arg(last - index + 1);
      std::fill(next_free.begin(), next_free.end(), item.column + 1);
      widen(item.column, kAnnealWidth);
      index = last;
    } else {
      const quantum::Operation& operation = *operations[static_cast<std::size_t>(index)];
      const auto& qubits = operation.qubits();
      if (qubits.empty()) continue;
      item.top_qubit = *std::min_element(qubits.begin(), qubits.end());
      item.bottom_qubit = *std::max_element(qubits.begin(), qubits.end());
      int column = 0;
      for (int q = item.top_qubit; q <= item.bottom_qubit; ++q) {
        column = std::max(column, next_free[static_cast<std::size_t>(q)]);
      }
      item.column = column;
      for (int q = item.top_qubit; q <= item.bottom_qubit; ++q) {
        next_free[static_cast<std::size_t>(q)] = column + 1;
      }
      switch (operation.kind()) {
        case quantum::OperationKind::kGate: {
          const auto& gate = static_cast<const quantum::Gate&>(operation);
          item.label = QString::fromStdString(
              gate.number_of_controls() > 0 ? gate.TargetLabel() : gate.Label());
          break;
        }
        case quantum::OperationKind::kMeasurement:
          item.label = Readable(operation.Label());
          break;
        case quantum::OperationKind::kExpectationValue:
          item.label = Readable(operation.Label());
          break;
      }
      widen(column, metrics.horizontalAdvance(item.label) + 16.0);
    }
    for (int operation = item.first_operation; operation <= item.last_operation;
         ++operation) {
      item_of_operation_[static_cast<std::size_t>(operation)] =
          static_cast<int>(items_.size());
    }
    items_.push_back(item);
    if (operations[static_cast<std::size_t>(item.last_operation)]->pause_after()) {
      barrier();
      for (int& column : next_free) column = std::max(column, item.column + 1);
    }
  }

  label_width_ = 40.0;
  const auto& labels = built_->simulator->initial_state_labels();
  for (int q = 0; q < number_of_qubits_; ++q) {
    QString name = QStringLiteral("q[%1]").arg(q);
    int offset = q;
    for (const auto& [register_name, size] : built_->registers) {
      if (offset < size) {
        name = QStringLiteral("%1[%2]").arg(QString::fromStdString(register_name)).arg(offset);
        break;
      }
      offset -= size;
    }
    const QString initial = q < static_cast<int>(labels.size())
                                ? QString::fromStdString(labels[static_cast<std::size_t>(q)])
                                : QString();
    label_width_ = std::max(label_width_, metrics.horizontalAdvance(name + "  " + initial) + 16.0);
  }
}

double CircuitView::ColumnLeft(int column) const {
  double left = label_width_ + 14.0;
  for (int c = 0; c < column && c < static_cast<int>(column_widths_.size()); ++c) {
    left += column_widths_[static_cast<std::size_t>(c)] + kColumnGap;
  }
  if (column > static_cast<int>(column_widths_.size())) {
    left += (column - static_cast<int>(column_widths_.size())) *
            (kMinimumColumnWidth + kColumnGap);
  }
  return left;
}

double CircuitView::WireY(int qubit) const {
  return kTopMargin + kWireSpacing * (qubit + 0.5);
}

int CircuitView::QubitAt(double y) const {
  const int qubit = static_cast<int>(std::floor((y - kTopMargin) / kWireSpacing));
  return (qubit >= 0 && qubit < number_of_qubits_) ? qubit : -1;
}

int CircuitView::ColumnAt(double x) const {
  const int columns = static_cast<int>(column_widths_.size());
  for (int c = 0; c < columns; ++c) {
    if (x < ColumnLeft(c) + column_widths_[static_cast<std::size_t>(c)] + kColumnGap / 2) {
      return c;
    }
  }
  return columns;
}

QRectF CircuitView::ItemRect(const Item& item) const {
  const double width = column_widths_[static_cast<std::size_t>(item.column)];
  const double top = WireY(item.top_qubit) - kBoxHeight / 2;
  const double bottom = WireY(item.bottom_qubit) + kBoxHeight / 2;
  return QRectF(ColumnLeft(item.column), top, width, bottom - top);
}

QSize CircuitView::DiagramSize() const {
  const double width =
      ColumnLeft(static_cast<int>(column_widths_.size())) + 40.0;
  const double height = kTopMargin + kWireSpacing * std::max(1, number_of_qubits_) + 16.0;
  return QSize(static_cast<int>(std::ceil(width)), static_cast<int>(std::ceil(height)));
}

void CircuitView::UpdateSize() {
  const QSize size = DiagramSize();
  setMinimumSize(static_cast<int>(size.width() * zoom_),
                 static_cast<int>(size.height() * zoom_));
}

void CircuitView::PaintItem(QPainter& painter, const Item& item, bool selected,
                            bool linked) const {
  const QRectF box = ItemRect(item);
  const QColor fill = selected ? kSelectedFill : linked ? kLinkedFill : kGateFill;
  const double center_x = box.center().x();

  if (item.anneal) {
    painter.setPen(QPen(QColor(150, 90, 20), 1.4));
    painter.setBrush(selected ? kSelectedFill : linked ? kLinkedFill : QColor(255, 244, 228));
    painter.drawRoundedRect(box, 8, 8);
    painter.setPen(QColor(110, 60, 10));
    painter.drawText(box, Qt::AlignCenter, item.label);
    return;
  }

  const quantum::Operation& operation =
      *built_->simulator->operations()[static_cast<std::size_t>(item.first_operation)];
  const auto& qubits = operation.qubits();

  if (operation.kind() == quantum::OperationKind::kGate) {
    const auto& gate = static_cast<const quantum::Gate&>(operation);
    const int controls = gate.number_of_controls();
    std::vector<int> targets(qubits.begin() + controls, qubits.end());
    const bool is_x_target = controls > 0 && targets.size() == 1 &&
                             (gate.target_name() == "X" || gate.target_name() == "x");
    const bool is_swap = targets.size() == 2 &&
                         (gate.target_name() == "SWAP" || gate.name() == "SWAP" ||
                          gate.target_name() == "swap");
    painter.setPen(QPen(kGateBorder, 1.4));
    if (item.top_qubit != item.bottom_qubit) {
      painter.drawLine(QPointF(center_x, WireY(item.top_qubit)),
                       QPointF(center_x, WireY(item.bottom_qubit)));
    }
    for (int c = 0; c < controls; ++c) {
      painter.setBrush(selected ? QColor(200, 120, 0) : kGateBorder);
      painter.drawEllipse(QPointF(center_x, WireY(qubits[static_cast<std::size_t>(c)])), 4.5, 4.5);
    }
    if (is_x_target) {
      const double y = WireY(targets.front());
      painter.setBrush(selected || linked ? fill : Qt::white);
      painter.drawEllipse(QPointF(center_x, y), 10.0, 10.0);
      painter.drawLine(QPointF(center_x - 10, y), QPointF(center_x + 10, y));
      painter.drawLine(QPointF(center_x, y - 10), QPointF(center_x, y + 10));
    } else if (is_swap) {
      for (int target : targets) {
        const double y = WireY(target);
        if (selected || linked) {
          painter.fillRect(QRectF(center_x - 9, y - 9, 18, 18), fill);
        }
        painter.drawLine(QPointF(center_x - 6, y - 6), QPointF(center_x + 6, y + 6));
        painter.drawLine(QPointF(center_x - 6, y + 6), QPointF(center_x + 6, y - 6));
      }
    } else {
      // One box over the targets (which may skip wires; the box covers them).
      const int top = *std::min_element(targets.begin(), targets.end());
      const int bottom = *std::max_element(targets.begin(), targets.end());
      const QRectF target_box(box.left(), WireY(top) - kBoxHeight / 2, box.width(),
                              WireY(bottom) - WireY(top) + kBoxHeight);
      painter.setBrush(fill);
      painter.drawRoundedRect(target_box, 4, 4);
      painter.setPen(Qt::black);
      painter.drawText(target_box, Qt::AlignCenter, item.label);
      if (targets.size() > 1 && bottom - top + 1 != static_cast<int>(targets.size())) {
        // Mark which wires inside the box are targets.
        painter.setPen(QPen(kGateBorder, 1.0));
        for (int target : targets) {
          painter.drawLine(QPointF(target_box.left(), WireY(target)),
                           QPointF(target_box.left() + 5, WireY(target)));
        }
      }
    }
    painter.setBrush(Qt::NoBrush);
    return;
  }

  if (operation.kind() == quantum::OperationKind::kMeasurement) {
    painter.setPen(QPen(kGateBorder, 1.4));
    for (int qubit : qubits) {
      const QRectF meter(box.left(), WireY(qubit) - kBoxHeight / 2, box.width(), kBoxHeight);
      painter.setBrush(fill);
      painter.drawRoundedRect(meter, 4, 4);
      const QPointF center(meter.center().x(), meter.center().y() + 5);
      painter.drawArc(QRectF(center.x() - 9, center.y() - 9, 18, 18), 0, 180 * 16);
      painter.drawLine(center, center + QPointF(6, -10));
    }
    if (qubits.size() > 1) {
      painter.drawLine(QPointF(center_x - 2, WireY(item.top_qubit) + kBoxHeight / 2),
                       QPointF(center_x - 2, WireY(item.bottom_qubit) - kBoxHeight / 2));
    }
    painter.setBrush(Qt::NoBrush);
    return;
  }

  // Expectation value: dashed, since it does not change the state.
  painter.setPen(QPen(QColor(0, 120, 90), 1.3, Qt::DashLine));
  painter.setBrush(selected ? kSelectedFill : linked ? kLinkedFill : QColor(232, 248, 240));
  painter.drawRoundedRect(box, 4, 4);
  painter.setPen(QColor(0, 90, 60));
  painter.drawText(box, Qt::AlignCenter, item.label);
  painter.setBrush(Qt::NoBrush);
}

void CircuitView::RenderDiagram(QPainter& painter) const {
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setFont(DiagramFont());
  const QSize size = DiagramSize();
  if (!built_ || !built_->simulator) {
    painter.setPen(QColor(140, 140, 140));
    painter.drawText(QRectF(0, 0, std::max(size.width(), 300), 80), Qt::AlignCenter,
                     QStringLiteral("No circuit: fix the errors in the file"));
    return;
  }

  const double right = size.width() - 16.0;
  const auto& labels = built_->simulator->initial_state_labels();
  for (int q = 0; q < number_of_qubits_; ++q) {
    const double y = WireY(q);
    painter.setPen(QPen(kWireColor, 1.0));
    painter.drawLine(QPointF(label_width_, y), QPointF(right, y));
    QString name = QStringLiteral("q[%1]").arg(q);
    int offset = q;
    for (const auto& [register_name, register_size] : built_->registers) {
      if (offset < register_size) {
        name = QStringLiteral("%1[%2]").arg(QString::fromStdString(register_name)).arg(offset);
        break;
      }
      offset -= register_size;
    }
    const QString initial = q < static_cast<int>(labels.size())
                                ? QString::fromStdString(labels[static_cast<std::size_t>(q)])
                                : QString();
    painter.setPen(Qt::black);
    painter.drawText(QRectF(4, y - 10, label_width_ - 8, 20),
                     Qt::AlignRight | Qt::AlignVCenter, name + "  " + initial);
  }

  // Drop preview.
  if (drop_qubit_ >= 0 && drop_column_ >= 0) {
    const double left = ColumnLeft(drop_column_) - kColumnGap / 2 - 1;
    painter.setPen(QPen(QColor(0, 140, 70), 2.0));
    painter.drawLine(QPointF(left, WireY(drop_qubit_) - kBoxHeight / 2),
                     QPointF(left, WireY(drop_qubit_) + kBoxHeight / 2));
  }

  const auto& operations = built_->simulator->operations();
  int pause_index = 0;
  for (std::size_t i = 0; i < items_.size(); ++i) {
    const Item& item = items_[i];
    bool selected = false;
    bool linked = false;
    for (int operation = item.first_operation; operation <= item.last_operation; ++operation) {
      selected = selected || operation == selected_operation_;
      linked = linked || linked_operations_.count(operation) > 0;
    }
    PaintItem(painter, item, selected, linked);
    for (int operation = item.first_operation; operation <= item.last_operation; ++operation) {
      if (!operations[static_cast<std::size_t>(operation)]->pause_after()) continue;
      const double x = ItemRect(item).right() + kColumnGap / 2;
      painter.setPen(QPen(QColor(200, 40, 40), 1.4, Qt::DashLine));
      painter.drawLine(QPointF(x, kTopMargin - 6), QPointF(x, WireY(number_of_qubits_ - 1) + 18));
      painter.setPen(QColor(170, 30, 30));
      const QString label =
          pause_index < static_cast<int>(built_->pause_labels.size())
              ? QString::fromStdString(built_->pause_labels[static_cast<std::size_t>(pause_index)])
              : QStringLiteral("pause");
      painter.drawText(QPointF(x + 3, kTopMargin - 10), QStringLiteral("⏸ ") + label);
      ++pause_index;
    }
  }

  // How far a stepped run has got.
  if (execution_marker_ >= 0) {
    double x = label_width_ + 6;
    const int last_run = execution_marker_ - 1;
    if (last_run >= static_cast<int>(item_of_operation_.size())) {
      x = right - 4;
    } else if (last_run >= 0 && item_of_operation_[static_cast<std::size_t>(last_run)] >= 0) {
      x = ItemRect(items_[static_cast<std::size_t>(
                       item_of_operation_[static_cast<std::size_t>(last_run)])])
              .right() +
          3;
    }
    painter.setPen(QPen(QColor(0, 150, 60), 3.0));
    painter.drawLine(QPointF(x, kTopMargin - 4), QPointF(x, WireY(number_of_qubits_ - 1) + 20));
    painter.setPen(QColor(0, 120, 50));
    painter.drawText(QPointF(x + 4, WireY(number_of_qubits_ - 1) + 32),
                     execution_marker_ >= static_cast<int>(item_of_operation_.size())
                         ? QStringLiteral("finished")
                         : QStringLiteral("state shown here"));
  }
}

void CircuitView::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  painter.scale(zoom_, zoom_);
  RenderDiagram(painter);
}

void CircuitView::mousePressEvent(QMouseEvent* event) {
  const QPointF point = event->position() / zoom_;
  int found = -1;
  for (const Item& item : items_) {
    if (ItemRect(item).adjusted(-3, -3, 3, 3).contains(point)) {
      found = item.first_operation;
      break;
    }
  }
  selected_operation_ = found;
  update();
  Q_EMIT OperationSelected(found);
}

void CircuitView::keyPressEvent(QKeyEvent* event) {
  if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) &&
      selected_operation_ >= 0) {
    Q_EMIT DeleteRequested(selected_operation_);
    return;
  }
  if (event->key() == Qt::Key_Escape) {
    selected_operation_ = -1;
    update();
    Q_EMIT OperationSelected(-1);
    return;
  }
  QWidget::keyPressEvent(event);
}

void CircuitView::wheelEvent(QWheelEvent* event) {
  if (event->modifiers() & Qt::ControlModifier) {
    SetZoom(zoom_ * (event->angleDelta().y() > 0 ? 1.1 : 1.0 / 1.1));
    event->accept();
    return;
  }
  QWidget::wheelEvent(event);
}

void CircuitView::dragEnterEvent(QDragEnterEvent* event) {
  if (event->mimeData()->hasFormat(kGateMimeType) && number_of_qubits_ > 0) {
    event->acceptProposedAction();
  }
}

void CircuitView::dragMoveEvent(QDragMoveEvent* event) {
  const QPointF point = event->position() / zoom_;
  drop_qubit_ = QubitAt(point.y());
  drop_column_ = drop_qubit_ >= 0 ? ColumnAt(point.x()) : -1;
  update();
  if (drop_qubit_ >= 0) {
    event->acceptProposedAction();
  } else {
    event->ignore();
  }
}

void CircuitView::dragLeaveEvent(QDragLeaveEvent* /*event*/) {
  drop_qubit_ = -1;
  drop_column_ = -1;
  update();
}

void CircuitView::dropEvent(QDropEvent* event) {
  const QPointF point = event->position() / zoom_;
  const int qubit = QubitAt(point.y());
  const int column = ColumnAt(point.x());
  drop_qubit_ = -1;
  drop_column_ = -1;
  update();
  if (qubit < 0) return;
  // The new gate goes after the last operation (in program order) drawn
  // left of the drop point, so it lands where it was dropped.
  int after = -1;
  for (const Item& item : items_) {
    if (item.column < column) after = std::max(after, item.last_operation);
  }
  const QString gate = QString::fromUtf8(event->mimeData()->data(kGateMimeType));
  event->acceptProposedAction();
  Q_EMIT GateDropped(gate, qubit, after);
}

void CircuitView::contextMenuEvent(QContextMenuEvent* event) {
  QMenu menu(this);
  QAction* zoom_in = menu.addAction(QStringLiteral("Zoom in"));
  QAction* zoom_out = menu.addAction(QStringLiteral("Zoom out"));
  QAction* zoom_reset = menu.addAction(QStringLiteral("Actual size"));
  QAction* remove = nullptr;
  if (selected_operation_ >= 0) {
    menu.addSeparator();
    remove = menu.addAction(QStringLiteral("Delete this statement"));
  }
  QAction* chosen = menu.exec(event->globalPos());
  if (chosen == zoom_in) SetZoom(zoom_ * 1.25);
  if (chosen == zoom_out) SetZoom(zoom_ / 1.25);
  if (chosen == zoom_reset) SetZoom(1.0);
  if (chosen != nullptr && chosen == remove) Q_EMIT DeleteRequested(selected_operation_);
}

GatePalette::GatePalette(QWidget* parent) : QListWidget(parent) {
  setViewMode(QListView::IconMode);
  setMovement(QListView::Static);
  setResizeMode(QListView::Adjust);
  setGridSize(QSize(54, 34));
  setDragEnabled(true);
  setDragDropMode(QAbstractItemView::DragOnly);
  setSelectionMode(QAbstractItemView::SingleSelection);
  setToolTip(QStringLiteral("Drag a gate onto a wire of the diagram"));
  const char* const kGates[][2] = {
      {"H", "Hadamard"},
      {"X", "Pauli X (NOT)"},
      {"Y", "Pauli Y"},
      {"Z", "Pauli Z"},
      {"S", "Phase π/2"},
      {"T", "Phase π/4"},
      {"SX", "√X"},
      {"RX", "Rotation about x: e^{-iθX/2}"},
      {"RY", "Rotation about y"},
      {"RZ", "Rotation about z"},
      {"P", "Phase gate diag(1, e^{iλ})"},
      {"CX", "Controlled NOT (control on the wire dropped on)"},
      {"CZ", "Controlled Z"},
      {"CP", "Controlled phase"},
      {"SWAP", "Swap two qubits"},
      {"RZZ", "Ising coupling e^{-iθZZ/2}"},
      {"CCX", "Toffoli (two controls)"},
      {"M", "Measure (collapses the state)"},
      {"⟨Z⟩", "Expectation value of Z (does not collapse)"},
      {"⏸", "Pause: inspect the state here"},
  };
  for (const auto& [name, description] : kGates) {
    auto* item = new QListWidgetItem(QString::fromUtf8(name), this);
    item->setToolTip(QString::fromUtf8(description));
    item->setTextAlignment(Qt::AlignCenter);
    item->setData(Qt::UserRole, QString::fromUtf8(name));
  }
  setMaximumHeight(90);
}

QStringList GatePalette::mimeTypes() const { return {QString::fromUtf8(kGateMimeType)}; }

QMimeData* GatePalette::mimeData(const QList<QListWidgetItem*>& items) const {
  auto* mime = new QMimeData;
  if (!items.isEmpty()) {
    mime->setData(kGateMimeType, items.front()->data(Qt::UserRole).toString().toUtf8());
  }
  return mime;
}

QString GatePalette::StatementFor(const QString& gate, const QString& register_name,
                                  int qubit, int register_size, int register_offset) {
  auto reference = [&](int index) {
    return QStringLiteral("%1[%2]").arg(register_name).arg(index);
  };
  // Multi-qubit gates take the wires below the drop point, or above it at
  // the bottom of the register.
  auto span = [&](int count) {
    int first = qubit;
    if (first + count > register_size) first = std::max(0, register_size - count);
    QStringList references;
    for (int i = 0; i < count; ++i) references << reference(first + i);
    return references.join(QStringLiteral(", "));
  };
  const QString name = gate.toLower();
  if (name == "m") return QStringLiteral("measure ") + reference(qubit);
  if (gate == QStringLiteral("⟨Z⟩")) return QStringLiteral("expect Z%1").arg(register_offset + qubit);
  if (gate == QStringLiteral("⏸")) return QStringLiteral("pause \"here\"");
  if (name == "rx" || name == "ry" || name == "rz" || name == "p") {
    return name + QStringLiteral("(pi/2) ") + reference(qubit);
  }
  if (name == "cp" || name == "rzz") return name + QStringLiteral("(pi/2) ") + span(2);
  if (name == "cx" || name == "cz" || name == "swap") return name + " " + span(2);
  if (name == "ccx") return name + " " + span(3);
  return name + " " + reference(qubit);
}

}  // namespace neqsim::gui
