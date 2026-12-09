#include "gui/circuit_view.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

#include <QContextMenuEvent>
#include <QDrag>
#include <QDragEnterEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QWheelEvent>

#include "gui/plot_widget.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/observable.h"

namespace neqsim::gui {

namespace {

constexpr double kTopMargin = 34.0;
constexpr double kWireSpacing = 46.0;
constexpr double kBoxHeight = 30.0;
constexpr double kColumnGap = 12.0;
constexpr double kMinimumColumnWidth = 34.0;
constexpr double kAnnealWidth = 240.0;
// Wire spacing when expanded custom gates are framed: room for the
// frame's name between wires.
constexpr double kFramedWireSpacing = 58.0;
// Pause labels: baseline of the first row, and the height of a row.
constexpr double kPauseLabelBaseline = 24.0;
constexpr double kPauseLabelRow = 16.0;
// Small diagrams are enlarged to the space available, up to this factor.
constexpr double kMaximumFit = 1.6;
// Height of the arrow drawn over a folded loop, back to its start.
constexpr double kLoopArrowHeight = 14.0;
const QColor kLoopColor(120, 70, 170);
// From the lowest thing drawn to the baseline of the stepping marker's label.
constexpr double kMarkerLabelGap = 20.0;
// One gate of the palette.
constexpr int kPaletteCellWidth = 52;
constexpr int kPaletteCellHeight = 34;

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
  setMouseTracking(true);  // To show when the green bar can be dragged.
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

void CircuitView::SetStale(const QString& reason) {
  if (reason == stale_reason_) return;
  stale_reason_ = reason;
  update();
}

void CircuitView::SetLinkedOperations(std::set<int> operations) {
  linked_operations_ = std::move(operations);
  update();
}

void CircuitView::SetExecutionMarker(int next_operation, const QString& label) {
  execution_marker_ = next_operation;
  execution_label_ = label;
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

void CircuitView::SetFoldLoops(bool fold) {
  if (fold == fold_loops_) return;
  fold_loops_ = fold;
  Layout();
  UpdateSize();
  update();
}

void CircuitView::SetExpandCustomGates(bool expand) {
  if (expand == expand_custom_gates_) return;
  expand_custom_gates_ = expand;
  Layout();
  UpdateSize();
  update();
}

double CircuitView::Scale() const {
  const QSize natural = DiagramSize();
  if (natural.width() <= 0 || natural.height() <= 0) return zoom_;
  const double fit = std::min(width() / (natural.width() * zoom_),
                              height() / (natural.height() * zoom_));
  return zoom_ * std::clamp(fit, 1.0, kMaximumFit);
}

void CircuitView::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  update();
}

const quantum::Operation& CircuitView::ItemOperation(const Item& item) const {
  if (item.part >= 0) {
    return built_->origins[static_cast<std::size_t>(item.first_operation)]
        .parts[static_cast<std::size_t>(item.part)];
  }
  return *built_->simulator->operations()[static_cast<std::size_t>(item.first_operation)];
}

void CircuitView::Layout() {
  items_.clear();
  frames_.clear();
  pause_labels_.clear();
  column_widths_.clear();
  item_of_operation_.clear();
  number_of_qubits_ = 0;
  top_margin_ = kTopMargin;
  wire_spacing_ = kWireSpacing;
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
  // Places a gate, measurement or expectation value in the first column
  // free on every wire it spans. Returns false for one without qubits.
  auto place = [&](const quantum::Operation& operation, Item* item) {
    const auto& qubits = operation.qubits();
    if (qubits.empty()) return false;
    item->top_qubit = *std::min_element(qubits.begin(), qubits.end());
    item->bottom_qubit = *std::max_element(qubits.begin(), qubits.end());
    int column = 0;
    for (int q = item->top_qubit; q <= item->bottom_qubit; ++q) {
      column = std::max(column, next_free[static_cast<std::size_t>(q)]);
    }
    item->column = column;
    for (int q = item->top_qubit; q <= item->bottom_qubit; ++q) {
      next_free[static_cast<std::size_t>(q)] = column + 1;
    }
    switch (operation.kind()) {
      case quantum::OperationKind::kGate: {
        const auto& gate = static_cast<const quantum::Gate&>(operation);
        item->label = QString::fromStdString(
            gate.number_of_controls() > 0 ? gate.TargetLabel() : gate.Label());
        break;
      }
      case quantum::OperationKind::kMeasurement:
      case quantum::OperationKind::kExpectationValue:
        item->label = Readable(operation.Label());
        break;
    }
    widen(column, metrics.horizontalAdvance(item->label) + 16.0);
    return true;
  };
  auto add_item = [&](const Item& item) {
    for (int operation = item.first_operation; operation <= item.last_operation; ++operation) {
      item_of_operation_[static_cast<std::size_t>(operation)] = static_cast<int>(items_.size());
    }
    items_.push_back(item);
  };
  // After a pause nothing may be drawn left of it.
  auto pause_barrier = [&](int operation, int column) {
    if (!operations[static_cast<std::size_t>(operation)]->pause_after()) return;
    barrier();
    for (int& free : next_free) free = std::max(free, column + 1);
  };

  const int count = static_cast<int>(operations.size());
  pause_number_.assign(operations.size(), -1);
  folded_passes_.assign(operations.size(), 0);
  int pauses = 0;
  for (int index = 0; index < count; ++index) {
    if (operations[static_cast<std::size_t>(index)]->pause_after()) pause_number_[static_cast<std::size_t>(index)] = pauses++;
  }

  // Folded loops: where each starts, where its first pass ends, and the
  // later passes to skip.
  std::map<int, const LoopInfo*> loop_starting_at;
  if (fold_loops_) {
    for (const LoopInfo& loop : built_->loops) {
      if (loop.passes.size() < 2 || loop.passes.front().first == loop.passes.front().second) continue;
      loop_starting_at[loop.passes.front().first] = &loop;
      for (int operation = loop.passes.front().first; operation < loop.passes.back().second; ++operation) {
        folded_passes_[static_cast<std::size_t>(operation)] = static_cast<int>(loop.passes.size());
      }
    }
  }
  const LoopInfo* open_loop = nullptr;
  Frame loop_frame;
  std::size_t loop_first_item = 0;
  auto close_loop = [&] {
    int last_column = loop_frame.first_column;
    for (std::size_t i = loop_first_item; i < items_.size(); ++i) {
      last_column = std::max(last_column, items_[i].column);
    }
    for (const Frame& inner : frames_) {
      if (inner.passes == 0 && inner.first_column >= loop_frame.first_column) {
        last_column = std::max(last_column, inner.last_column);
      }
    }
    widen(last_column, kMinimumColumnWidth);
    loop_frame.last_column = last_column;
    double span = -kColumnGap;
    for (int c = loop_frame.first_column; c <= last_column; ++c) {
      span += column_widths_[static_cast<std::size_t>(c)] + kColumnGap;
    }
    const double needed = metrics.horizontalAdvance(loop_frame.label) + 16.0;
    if (span < needed) {
      widen(last_column, column_widths_[static_cast<std::size_t>(last_column)] + needed - span);
    }
    for (int q = loop_frame.top_qubit; q <= loop_frame.bottom_qubit; ++q) {
      next_free[static_cast<std::size_t>(q)] =
          std::max(next_free[static_cast<std::size_t>(q)], last_column + 1);
    }
    loop_frame.last_operation = open_loop->passes.back().second - 1;
    loop_frame.first_pass_last_operation = open_loop->passes.front().second - 1;
    // A pause right after the loop: nothing may be drawn left of it.
    if (operations[static_cast<std::size_t>(loop_frame.last_operation)]->pause_after()) {
      barrier();
      for (int& free : next_free) free = std::max(free, last_column + 1);
    }
    frames_.push_back(loop_frame);
    // The later passes are not drawn: their operations stand for the end
    // of the first pass (where the stepping marker goes).
    const int last_item = items_.size() > loop_first_item ? static_cast<int>(items_.size()) - 1 : -1;
    for (int operation = open_loop->passes[1].first; operation < open_loop->passes.back().second;
         ++operation) {
      item_of_operation_[static_cast<std::size_t>(operation)] = last_item;
    }
    const int skip_to = open_loop->passes.back().second;
    open_loop = nullptr;
    return skip_to;
  };

  for (int index = 0; index < count; ++index) {
    if (open_loop && index >= open_loop->passes.front().second) {
      index = close_loop();
      if (index >= count) break;
    }
    if (const auto starting = loop_starting_at.find(index); starting != loop_starting_at.end()) {
      open_loop = starting->second;
      const LoopInfo& loop = *open_loop;
      loop_frame = Frame();
      loop_frame.passes = static_cast<int>(loop.passes.size());
      int top = number_of_qubits_;
      int bottom = -1;
      for (int operation = loop.passes.front().first; operation < loop.passes.back().second; ++operation) {
        for (int qubit : operations[static_cast<std::size_t>(operation)]->qubits()) {
          top = std::min(top, qubit);
          bottom = std::max(bottom, qubit);
        }
      }
      if (bottom < 0) {
        top = 0;
        bottom = std::max(0, number_of_qubits_ - 1);
      }
      loop_frame.top_qubit = top;
      loop_frame.bottom_qubit = bottom;
      int start = 0;
      for (int q = top; q <= bottom; ++q) start = std::max(start, next_free[static_cast<std::size_t>(q)]);
      for (int q = top; q <= bottom; ++q) next_free[static_cast<std::size_t>(q)] = start;
      loop_frame.first_column = start;
      auto number = [](double value) { return QString::number(value, 'g', 6); };
      const double first = loop.values.front();
      const double last = loop.values.back();
      const double step = loop.values[1] - loop.values[0];
      const QString range = step == 1.0 ? QStringLiteral("[%1:%2]").arg(number(first), number(last))
                                        : QStringLiteral("[%1:%2:%3]").arg(number(first), number(step),
                                                                           number(last));
      loop_frame.label = QStringLiteral("for %1 in %2   ×%3")
                             .arg(QString::fromStdString(loop.variable), range)
                             .arg(loop.passes.size());
      loop_first_item = items_.size();
    }
    const OperationOrigin* origin =
        index < static_cast<int>(built_->origins.size())
            ? &built_->origins[static_cast<std::size_t>(index)]
            : nullptr;
    Item item;
    item.first_operation = index;
    item.last_operation = index;
    if (origin && origin->from_anneal) {
      // The whole anneal is one block across the register.
      item.anneal = true;
      int last = index;
      // One block for the whole anneal: its pauses are drawn inside it.
      while (last + 1 < count &&
             last + 1 < static_cast<int>(built_->origins.size()) &&
             built_->origins[static_cast<std::size_t>(last + 1)].from_anneal) {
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
      add_item(item);
      pause_barrier(last, item.column);
      index = last;
      continue;
    }

    const quantum::Operation& operation = *operations[static_cast<std::size_t>(index)];
    if (expand_custom_gates_ && origin && !origin->parts.empty()) {
      // The parts, side by side inside a frame over the call's wires.
      const auto& qubits = operation.qubits();
      Frame frame;
      frame.operation = index;
      frame.label = QString::fromStdString(operation.Label());
      frame.top_qubit = *std::min_element(qubits.begin(), qubits.end());
      frame.bottom_qubit = *std::max_element(qubits.begin(), qubits.end());
      int start = 0;
      for (int q = frame.top_qubit; q <= frame.bottom_qubit; ++q) {
        start = std::max(start, next_free[static_cast<std::size_t>(q)]);
      }
      for (int q = frame.top_qubit; q <= frame.bottom_qubit; ++q) {
        next_free[static_cast<std::size_t>(q)] = start;
      }
      int last_column = start;
      const int parts = static_cast<int>(origin->parts.size());
      for (int part = 0; part < parts; ++part) {
        Item part_item = item;
        part_item.part = part;
        part_item.last_part = part + 1 == parts;
        if (!place(origin->parts[static_cast<std::size_t>(part)], &part_item)) continue;
        last_column = std::max(last_column, part_item.column);
        add_item(part_item);
      }
      widen(last_column, kMinimumColumnWidth);
      for (int q = frame.top_qubit; q <= frame.bottom_qubit; ++q) {
        next_free[static_cast<std::size_t>(q)] = last_column + 1;
      }
      frame.first_column = start;
      frame.last_column = last_column;
      // The frame is at least as wide as its name.
      double span = -kColumnGap;
      for (int c = start; c <= last_column; ++c) {
        span += column_widths_[static_cast<std::size_t>(c)] + kColumnGap;
      }
      const double needed = QFontMetricsF(DiagramFont()).horizontalAdvance(frame.label) + 12.0;
      if (span < needed) {
        widen(last_column, column_widths_[static_cast<std::size_t>(last_column)] + needed - span);
      }
      frames_.push_back(frame);
      pause_barrier(index, last_column);
      continue;
    }

    if (!place(operation, &item)) continue;
    add_item(item);
    pause_barrier(index, item.column);
  }
  if (open_loop) close_loop();
  if (!frames_.empty()) wire_spacing_ = kFramedWireSpacing;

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
  LayoutPauseLabels();
}

void CircuitView::LayoutPauseLabels() {
  pause_labels_.clear();
  const QFontMetricsF metrics(DiagramFont());
  const auto& operations = built_->simulator->operations();
  std::vector<double> row_ends;  // Right end of the last label in each row.
  auto pause_text = [&](int operation) {
    const int pause_index = pause_number_[static_cast<std::size_t>(operation)];
    return QStringLiteral("⏸ ") +
           (pause_index >= 0 && pause_index < static_cast<int>(built_->pause_labels.size())
                ? QString::fromStdString(built_->pause_labels[static_cast<std::size_t>(pause_index)])
                : QStringLiteral("pause"));
  };
  // A pause straight after a folded loop belongs to its hidden last pass:
  // it is drawn at the loop's right edge.
  for (const Frame& frame : frames_) {
    if (frame.passes == 0 || frame.last_operation < 0) continue;
    const auto& last = operations[static_cast<std::size_t>(frame.last_operation)];
    const auto& first_pass_last = operations[static_cast<std::size_t>(frame.first_pass_last_operation)];
    if (!last->pause_after() || first_pass_last->pause_after()) continue;
    PauseLabel label;
    label.x = FrameRect(frame).right() + kColumnGap / 2;
    label.text = pause_text(frame.last_operation);
    pause_labels_.push_back(label);
  }
  for (const Item& item : items_) {
    if (!item.last_part) continue;
    for (int operation = item.first_operation; operation <= item.last_operation; ++operation) {
      if (!operations[static_cast<std::size_t>(operation)]->pause_after()) continue;
      // An anneal's own pauses are ticks inside its block; only a pause
      // after the whole anneal gets a line.
      if (item.anneal && operation != item.last_operation) continue;
      PauseLabel label;
      label.x = ItemRect(item).right() + kColumnGap / 2;
      label.text = pause_text(operation);
      // A pause inside a folded loop stops once per pass.
      const int passes = folded_passes_[static_cast<std::size_t>(operation)];
      if (passes > 1) label.text += QStringLiteral(" ×%1").arg(passes);
      pause_labels_.push_back(label);
    }
  }
  // Left to right, each in the first row where it does not run into the
  // label before it.
  std::stable_sort(pause_labels_.begin(), pause_labels_.end(),
                   [](const PauseLabel& a, const PauseLabel& b) { return a.x < b.x; });
  for (PauseLabel& label : pause_labels_) {
    label.row = 0;
    while (label.row < static_cast<int>(row_ends.size()) &&
           row_ends[static_cast<std::size_t>(label.row)] + 8.0 > label.x) {
      ++label.row;
    }
    if (label.row == static_cast<int>(row_ends.size())) row_ends.push_back(0.0);
    row_ends[static_cast<std::size_t>(label.row)] = label.x + 3.0 + metrics.horizontalAdvance(label.text);
  }
  const int rows = std::max<int>(1, static_cast<int>(row_ends.size()));
  top_margin_ = kTopMargin + kPauseLabelRow * (rows - 1);
  // Room for the arrow over a loop frame on the first wire.
  for (const Frame& frame : frames_) {
    if (frame.passes > 0 && frame.top_qubit == 0) {
      top_margin_ += kLoopArrowHeight;
      break;
    }
  }
}

double CircuitView::ContentBottom() const {
  double bottom = WireY(std::max(0, number_of_qubits_ - 1)) + kBoxHeight / 2;
  for (const Frame& frame : frames_) bottom = std::max(bottom, FrameRect(frame).bottom());
  return bottom;
}

QRectF CircuitView::FrameRect(const Frame& frame) const {
  const double inset = frame.passes > 0 ? 0.0 : 2.0;
  const double left = ColumnLeft(frame.first_column) - kColumnGap / 2 + inset;
  const double right = ColumnLeft(frame.last_column) +
                       column_widths_[static_cast<std::size_t>(frame.last_column)] +
                       kColumnGap / 2 - inset;
  // Custom gates have their name in a band at the top; loops have theirs
  // in a band at the bottom, so nested frames do not collide.
  const double top = WireY(frame.top_qubit) - kBoxHeight / 2 - (frame.passes > 0 ? 19.0 : 15.0);
  const double bottom = WireY(frame.bottom_qubit) + kBoxHeight / 2 + (frame.passes > 0 ? 24.0 : 6.0);
  return QRectF(left, top, right - left, bottom - top);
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
  return top_margin_ + wire_spacing_ * (qubit + 0.5);
}

int CircuitView::QubitAt(double y) const {
  const int qubit = static_cast<int>(std::floor((y - top_margin_) / wire_spacing_));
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
  double width = ColumnLeft(static_cast<int>(column_widths_.size())) + 40.0;
  // Room for the last pause label, which may reach past the last column.
  const QFontMetricsF metrics(DiagramFont());
  for (const PauseLabel& label : pause_labels_) {
    width = std::max(width, label.x + 3.0 + metrics.horizontalAdvance(label.text) + 8.0);
  }
  const double height = std::max(top_margin_ + wire_spacing_ * std::max(1, number_of_qubits_) + 22.0,
                                 ContentBottom() + kMarkerLabelGap + 8.0);
  return QSize(static_cast<int>(std::ceil(width)), static_cast<int>(std::ceil(height)));
}

void CircuitView::UpdateSize() {
  const QSize size = DiagramSize();
  setMinimumSize(static_cast<int>(size.width() * zoom_),
                 static_cast<int>(size.height() * zoom_));
}

double CircuitView::AnnealProgress(const Item& item) const {
  // Every Trotter step has the same gates, so s grows in step with the
  // number of operations applied.
  const int applied = execution_marker_ - item.first_operation;
  const int total = item.last_operation - item.first_operation + 1;
  if (execution_marker_ < 0 || applied <= 0 || applied >= total) return -1.0;
  return static_cast<double>(applied) / total;
}

void CircuitView::PaintAnneal(QPainter& painter, const Item& item, const QRectF& box, bool selected,
                              bool linked) const {
  const auto& operations = built_->simulator->operations();
  painter.setPen(QPen(QColor(150, 90, 20), 1.4));
  painter.setBrush(selected ? kSelectedFill : linked ? kLinkedFill : QColor(255, 247, 236));
  painter.drawRoundedRect(box, 6, 6);
  painter.setBrush(Qt::NoBrush);

  QFont small = DiagramFont();
  small.setPixelSize(11);
  painter.setFont(small);
  QString heading = QStringLiteral("anneal");
  if (built_->schedule) {
    heading += QStringLiteral("   T = %1 · %2 steps")
                   .arg(built_->schedule->total_time)
                   .arg(built_->schedule->number_of_steps);
  }
  painter.setPen(QColor(110, 60, 10));
  painter.drawText(QRectF(box.left() + 8, box.top() + 3, box.width() - 16, 14),
                   Qt::AlignLeft | Qt::AlignVCenter, heading);

  // The schedule, as a small plot across the block: s from 0 to 1.
  const QRectF plot(box.left() + 10, box.top() + 21, box.width() - 20, box.height() - 29);
  const double progress = AnnealProgress(item);
  if (progress > 0.0) {
    QRectF done = plot;
    done.setWidth(plot.width() * progress);
    painter.fillRect(done, QColor(0, 150, 60, 28));
  }
  if (built_->schedule && plot.height() >= 14) {
    const quantum::AnnealingSchedule& schedule = *built_->schedule;
    constexpr int kSamples = 64;
    double largest = 1.0;
    for (int k = 0; k <= kSamples; ++k) {
      const double s = static_cast<double>(k) / kSamples;
      largest = std::max({largest, schedule.driver_strength(s), schedule.problem_strength(s)});
    }
    painter.setPen(QPen(QColor(200, 185, 165), 1.0));
    painter.drawLine(plot.bottomLeft(), plot.bottomRight());
    for (int curve = 0; curve < 2; ++curve) {
      QPolygonF line;
      for (int k = 0; k <= kSamples; ++k) {
        const double s = static_cast<double>(k) / kSamples;
        const double value = curve == 0 ? schedule.driver_strength(s) : schedule.problem_strength(s);
        line << QPointF(plot.left() + s * plot.width(), plot.bottom() - value / largest * plot.height());
      }
      painter.setPen(QPen(PaletteColor(curve), 1.8));
      painter.drawPolyline(line);
    }
    painter.setPen(PaletteColor(0));
    painter.drawText(QPointF(plot.left() + 12, plot.top() + 10), QStringLiteral("A(s)"));
    painter.setPen(PaletteColor(1));
    painter.drawText(QRectF(plot.right() - 52, plot.top(), 40, 12), Qt::AlignRight | Qt::AlignVCenter,
                     QStringLiteral("B(s)"));
  }
  // Where stepping stops: ticks along the bottom.
  const double total = item.last_operation - item.first_operation + 1;
  painter.setPen(QPen(QColor(170, 120, 60), 1.2));
  for (int operation = item.first_operation; operation < item.last_operation; ++operation) {
    if (!operations[static_cast<std::size_t>(operation)]->pause_after()) continue;
    const double x = plot.left() + plot.width() * (operation + 1 - item.first_operation) / total;
    painter.drawLine(QPointF(x, plot.bottom() - 4), QPointF(x, plot.bottom() + 3));
  }
  painter.setFont(DiagramFont());
}

void CircuitView::PaintItem(QPainter& painter, const Item& item, bool selected,
                            bool linked) const {
  const QRectF box = ItemRect(item);
  const QColor fill = selected ? kSelectedFill : linked ? kLinkedFill : kGateFill;
  const double center_x = box.center().x();

  if (item.anneal) {
    PaintAnneal(painter, item, box, selected, linked);
    return;
  }

  const quantum::Operation& operation = ItemOperation(item);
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

  // Frames behind their contents: folded loops first, then the custom
  // gates they may contain.
  QFont small = DiagramFont();
  small.setPixelSize(11);
  small.setItalic(true);
  for (const bool loops : {true, false}) {
    for (const Frame& frame : frames_) {
      if ((frame.passes > 0) != loops) continue;
      const QRectF rectangle = FrameRect(frame);
      painter.setFont(small);
      if (loops) {
        painter.setPen(QPen(kLoopColor, 1.2));
        painter.setBrush(QColor(245, 238, 252, 110));
        painter.drawRoundedRect(rectangle, 3, 3);
        painter.setBrush(Qt::NoBrush);
        painter.drawText(QRectF(rectangle.left() + 8, rectangle.bottom() - 16, rectangle.width() - 12, 14),
                         Qt::AlignLeft | Qt::AlignVCenter, frame.label);
        // The arrow back to the start, with square corners: up from the
        // end of the pass, back along the top, down into its beginning.
        const double inset = std::min(12.0, rectangle.width() / 4);
        const double rise = kLoopArrowHeight - 3.0;
        const QPointF from(rectangle.right() - inset, rectangle.top());
        const QPointF to(rectangle.left() + inset, rectangle.top());
        QPainterPath arrow(from);
        arrow.lineTo(from.x(), from.y() - rise);
        arrow.lineTo(to.x(), to.y() - rise);
        arrow.lineTo(to.x(), to.y() - 5.0);  // The head covers the last bit.
        QPen arrow_pen(kLoopColor, 1.6);
        arrow_pen.setJoinStyle(Qt::MiterJoin);
        arrow_pen.setCapStyle(Qt::FlatCap);
        painter.setPen(arrow_pen);
        painter.drawPath(arrow);
        QPolygonF head;
        head << to << to + QPointF(-4.0, -6.0) << to + QPointF(4.0, -6.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(kLoopColor);
        painter.drawPolygon(head);
        painter.setBrush(Qt::NoBrush);
      } else {
        const bool selected = frame.operation == selected_operation_;
        const bool linked = linked_operations_.count(frame.operation) > 0;
        painter.setPen(QPen(kGateBorder, 1.0, Qt::DashLine));
        painter.setBrush(selected ? QColor(255, 214, 120, 70)
                         : linked ? QColor(255, 240, 190, 90)
                                  : QColor(232, 240, 254, 90));
        painter.drawRoundedRect(rectangle, 6, 6);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(kGateBorder);
        painter.drawText(QRectF(rectangle.left() + 6, rectangle.top() + 1, rectangle.width() - 8, 13),
                         Qt::AlignLeft | Qt::AlignVCenter, frame.label);
      }
      painter.setFont(DiagramFont());
    }
  }

  for (std::size_t i = 0; i < items_.size(); ++i) {
    const Item& item = items_[i];
    bool selected = false;
    bool linked = false;
    for (int operation = item.first_operation; operation <= item.last_operation; ++operation) {
      selected = selected || operation == selected_operation_;
      linked = linked || linked_operations_.count(operation) > 0;
    }
    PaintItem(painter, item, selected, linked);
  }

  // Pauses, each label in its own row when it would overlap the last.
  for (const PauseLabel& label : pause_labels_) {
    const double baseline = kPauseLabelBaseline + kPauseLabelRow * label.row;
    painter.setPen(QPen(QColor(200, 40, 40), 1.4, Qt::DashLine));
    painter.drawLine(QPointF(label.x, baseline + 4), QPointF(label.x, WireY(number_of_qubits_ - 1) + 18));
    painter.setPen(QColor(170, 30, 30));
    painter.drawText(QPointF(label.x + 3, baseline), label.text);
  }

  // How far a stepped run has got (or, while the bar is dragged, where
  // the run will go).
  if (execution_marker_ >= 0 || dragging_marker_) {
    auto [x, marker_text] = MarkerPosition();
    if (dragging_marker_) {
      const auto [snapped, target] = DragTarget(drag_x_);
      x = snapped;
      marker_text = QStringLiteral("release to run to here");
    }
    // The line runs past everything drawn, frames included, and its label
    // sits below all of it, where nothing else is.
    const double bottom = ContentBottom();
    painter.setPen(QPen(QColor(0, 150, 60), 3.0));
    painter.drawLine(QPointF(x, top_margin_ - 4), QPointF(x, bottom + 6));
    // A grip at the top: the bar can be dragged.
    painter.setBrush(QColor(0, 150, 60));
    painter.drawRoundedRect(QRectF(x - 5, top_margin_ - 12, 10, 9), 2, 2);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QColor(0, 120, 50));
    painter.drawText(QPointF(x + 4, bottom + kMarkerLabelGap), marker_text);
  }
}

std::pair<double, QString> CircuitView::MarkerPosition() const {
  const double right = DiagramSize().width() - 16.0;
  double x = label_width_ + 6;
  if (execution_marker_ < 0) return {x, QString()};
  QString text = QStringLiteral("state shown here");
  const int last_run = execution_marker_ - 1;
  if (last_run >= static_cast<int>(item_of_operation_.size())) {
    return {right - 4, QStringLiteral("finished")};
  }
  if (last_run >= 0 && item_of_operation_[static_cast<std::size_t>(last_run)] >= 0) {
    const Item& item = items_[static_cast<std::size_t>(item_of_operation_[static_cast<std::size_t>(last_run)])];
    const QRectF box = ItemRect(item);
    x = box.right() + 3;
    // Part way through an anneal: inside its block, at the current s.
    const double progress = item.anneal ? AnnealProgress(item) : -1.0;
    if (progress > 0.0) {
      x = box.left() + 10 + (box.width() - 20) * progress;
      // The stop's own name is exact ("s = 0.5"); the drawing's position
      // counts gates, which is close but not exact.
      // A stop the bar was dragged to has no s of its own: give it.
      text = execution_label_.isEmpty() || execution_label_ == QStringLiteral("dragged here")
                 ? QStringLiteral("s ≈ %1").arg(progress, 0, 'f', 2)
                 : execution_label_;
    }
  }
  return {x, text};
}

std::pair<double, int> CircuitView::DragTarget(double x) const {
  const auto& operations = built_->simulator->operations();
  const int total = static_cast<int>(operations.size());
  // Inside an anneal: anywhere along its schedule.
  for (const Item& item : items_) {
    if (!item.anneal) continue;
    const QRectF box = ItemRect(item);
    const double left = box.left() + 10;
    const double width = box.width() - 20;
    if (x > left && x < left + width) {
      const double fraction = (x - left) / width;
      const int count = item.last_operation - item.first_operation + 1;
      return {x, item.first_operation + static_cast<int>(std::lround(fraction * count))};
    }
  }
  // Elsewhere: the nearest gap between columns. Everything drawn left of
  // it will have run.
  const int columns = static_cast<int>(column_widths_.size());
  int best = 0;
  double best_distance = std::numeric_limits<double>::infinity();
  for (int c = 0; c <= columns; ++c) {
    const double gap = ColumnLeft(c) - kColumnGap / 2;
    if (std::abs(gap - x) < best_distance) {
      best_distance = std::abs(gap - x);
      best = c;
    }
  }
  if (best == columns) return {ColumnLeft(columns) - kColumnGap / 2, total};
  int target = 0;
  for (const Item& item : items_) {
    if (item.column < best) target = std::max(target, item.last_operation + 1);
  }
  for (const Frame& frame : frames_) {
    if (frame.passes > 0 && frame.last_column < best) target = std::max(target, frame.last_operation + 1);
  }
  return {ColumnLeft(best) - kColumnGap / 2, target};
}

void CircuitView::DropMarkerAt(double fraction) {
  if (!built_ || !built_->simulator) return;
  Q_EMIT ExecutionMarkerDragged(DragTarget(fraction * DiagramSize().width()).second);
}

bool CircuitView::NearMarker(const QPointF& point) const {
  if (!built_ || !built_->simulator || !stale_reason_.isEmpty()) return false;
  const double x = MarkerPosition().first;
  return std::abs(point.x() - x) <= 7.0 && point.y() >= top_margin_ - 14 && point.y() <= ContentBottom() + 8;
}

void CircuitView::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  const double scale = Scale();
  painter.save();
  painter.scale(scale, scale);
  if (!stale_reason_.isEmpty()) painter.setOpacity(0.4);
  RenderDiagram(painter);
  // Not stepping: a faint bar at the start, to drag along (on screen only,
  // never in exports).
  if (execution_marker_ < 0 && !dragging_marker_ && built_ && built_->simulator &&
      stale_reason_.isEmpty() && number_of_qubits_ > 0) {
    const double x = MarkerPosition().first;
    painter.setPen(QPen(QColor(0, 150, 60, 90), 2.0, Qt::DashLine));
    painter.drawLine(QPointF(x, top_margin_ - 4), QPointF(x, ContentBottom() + 6));
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 150, 60, 110));
    painter.drawRoundedRect(QRectF(x - 5, top_margin_ - 12, 10, 9), 2, 2);
  }
  painter.restore();
  if (!stale_reason_.isEmpty()) {
    // Not part of the diagram (exports never show it): a note over it.
    QFont font = DiagramFont();
    font.setPixelSize(12);
    painter.setFont(font);
    const QString text = QStringLiteral("The file has errors; this is the last version without them.  %1")
                             .arg(stale_reason_);
    const QRectF banner(0, 0, width(), 24);
    painter.fillRect(banner, QColor(255, 243, 205));
    painter.setPen(QColor(120, 80, 0));
    painter.drawText(banner.adjusted(8, 0, -8, 0), Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(font).elidedText(text, Qt::ElideRight, width() - 16));
  }
}

void CircuitView::mousePressEvent(QMouseEvent* event) {
  const QPointF point = event->position() / Scale();
  if (event->button() == Qt::LeftButton && NearMarker(point)) {
    dragging_marker_ = true;
    drag_x_ = point.x();
    setCursor(Qt::SizeHorCursor);
    update();
    return;
  }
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

void CircuitView::mouseMoveEvent(QMouseEvent* event) {
  const QPointF point = event->position() / Scale();
  if (dragging_marker_) {
    drag_x_ = point.x();
    update();
    return;
  }
  // Show that the green bar can be dragged.
  if (NearMarker(point)) {
    setCursor(Qt::SizeHorCursor);
    setToolTip(QStringLiteral("Drag the green bar along the circuit to run it to that point"));
  } else {
    unsetCursor();
    setToolTip(QString());
  }
  QWidget::mouseMoveEvent(event);
}

void CircuitView::mouseReleaseEvent(QMouseEvent* event) {
  if (!dragging_marker_) {
    QWidget::mouseReleaseEvent(event);
    return;
  }
  dragging_marker_ = false;
  unsetCursor();
  const int target = DragTarget(drag_x_).second;
  update();
  Q_EMIT ExecutionMarkerDragged(target);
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
  const QPointF point = event->position() / Scale();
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
  const QPointF point = event->position() / Scale();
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
  setGridSize(QSize(kPaletteCellWidth, kPaletteCellHeight));
  setWrapping(true);
  setFrameShape(QFrame::NoFrame);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  // Each gate drawn like a box of the diagram.
  setStyleSheet(QStringLiteral(
      "QListWidget { background: transparent; }"
      "QListWidget::item { border: 1px solid #345caa; border-radius: 4px; background: #e8f0fe;"
      " color: black; padding: 0px; }"
      "QListWidget::item:hover { background: #fff0be; }"
      "QListWidget::item:selected { background: #ffd678; color: black; }"));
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
    item->setSizeHint(QSize(kPaletteCellWidth - 6, kPaletteCellHeight - 6));
  }
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  UpdateHeight();
}

void GatePalette::UpdateHeight() {
  // Exactly as many rows as the gates need at this width: no empty band,
  // no scroll bar.
  const int columns = std::max(1, viewport()->width() / kPaletteCellWidth);
  const int rows = (count() + columns - 1) / columns;
  setFixedHeight(rows * kPaletteCellHeight + 2 * frameWidth() + 2);
}

void GatePalette::resizeEvent(QResizeEvent* event) {
  QListWidget::resizeEvent(event);
  UpdateHeight();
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
