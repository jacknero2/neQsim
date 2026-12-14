#include "gui/state_view.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QHeaderView>
#include <QLabel>
#include <QContextMenuEvent>
#include <QMenu>
#include <QPainter>
#include <QScrollArea>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include "gui/inspector.h"
#include "gui/math_text.h"
#include "gui/plot_widget.h"
#include "gui/table_sorting.h"
#include "simulator_backend/common.h"

namespace neqsim::gui {

namespace {

constexpr int kSphereCell = 170;
// Room under each sphere for its |1⟩ axis label and its own label.
constexpr int kLabelHeight = 44;
// Per-qubit views cost O(2^n) per qubit; above this they are skipped.
constexpr int kLargestPerQubitState = 22;
constexpr int kAmplitudeRows = 256;

// Binary entropy in bits.
double BinaryEntropy(double p) {
  if (p <= 0.0 || p >= 1.0) return 0.0;
  return -p * std::log2(p) - (1.0 - p) * std::log2(1.0 - p);
}

QTableWidgetItem* Cell(const QString& text, bool right_aligned = true) {
  auto* item = new SortableItem(text);
  if (right_aligned) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
  return item;
}

}  // namespace

BlochSpheres::BlochSpheres(QWidget* parent) : QWidget(parent) {
  setMinimumWidth(kSphereCell);
}

void BlochSpheres::SetVectors(std::vector<BlochVector> vectors,
                              std::vector<QString> names,
                              std::vector<std::vector<BlochVector>> trails) {
  vectors_ = std::move(vectors);
  names_ = std::move(names);
  trails_ = std::move(trails);
  UpdateHeight();
  update();
}

void BlochSpheres::contextMenuEvent(QContextMenuEvent* event) {
  QMenu menu(this);
  QAction* export_action = menu.addAction(QStringLiteral("Export image…"));
  if (menu.exec(event->globalPos()) == export_action) ExportWidgetPicture(this, QStringLiteral("bloch_spheres"));
}

int BlochSpheres::Columns() const {
  const int count = std::max(1, static_cast<int>(vectors_.size()));
  return std::clamp(width() / kSphereCell, 1, count);
}

double BlochSpheres::CellSize() const {
  // Spheres grow into the space there is, up to half again their least.
  return std::min(kSphereCell * 1.5, static_cast<double>(width()) / Columns());
}

void BlochSpheres::UpdateHeight() {
  const int columns = Columns();
  const int rows = (static_cast<int>(vectors_.size()) + columns - 1) / columns;
  setMinimumHeight(static_cast<int>(std::max(1, rows) * (CellSize() + kLabelHeight)));
}

void BlochSpheres::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  UpdateHeight();
}

void BlochSpheres::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.fillRect(rect(), Qt::white);
  QFont font = painter.font();
  font.setPixelSize(11);
  painter.setFont(font);

  // A fixed oblique view: azimuth -55°, elevation 20°.
  const double azimuth = -55.0 * std::numbers::pi / 180.0;
  const double elevation = 20.0 * std::numbers::pi / 180.0;
  auto project = [&](double x, double y, double z) {
    const double rotated_x = x * std::cos(azimuth) - y * std::sin(azimuth);
    const double rotated_y = x * std::sin(azimuth) + y * std::cos(azimuth);
    const double screen_y = z * std::cos(elevation) - rotated_x * std::sin(elevation);
    return QPointF(rotated_y, -screen_y);
  };

  const int columns = Columns();
  const double cell = CellSize();
  // The grid centred in the width.
  const double left = (width() - cell * columns) / 2.0;
  for (std::size_t i = 0; i < vectors_.size(); ++i) {
    const int column = static_cast<int>(i) % columns;
    const int row = static_cast<int>(i) / columns;
    const QPointF center(left + column * cell + cell / 2.0,
                         row * (cell + kLabelHeight) + cell / 2.0 + 4);
    const double radius = cell * 0.36;
    auto to_screen = [&](double x, double y, double z) {
      return center + project(x, y, z) * radius;
    };

    painter.setPen(QPen(QColor(170, 170, 170), 1.0));
    painter.setBrush(QColor(246, 249, 255));
    painter.drawEllipse(center, radius, radius);
    painter.setBrush(Qt::NoBrush);
    // Equator.
    QPolygonF equator;
    for (int k = 0; k <= 64; ++k) {
      const double angle = 2 * std::numbers::pi * k / 64;
      equator << to_screen(std::cos(angle), std::sin(angle), 0.0);
    }
    painter.setPen(QPen(QColor(200, 200, 200), 1.0, Qt::DashLine));
    painter.drawPolyline(equator);
    // Axes.
    painter.setPen(QPen(QColor(150, 150, 150), 1.0));
    const char* const kAxisNames[] = {"x", "y", "|0⟩"};
    const double axes[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int a = 0; a < 3; ++a) {
      const QPointF tip = to_screen(axes[a][0] * 1.15, axes[a][1] * 1.15, axes[a][2] * 1.15);
      painter.drawLine(to_screen(-axes[a][0], -axes[a][1], -axes[a][2]), tip);
      painter.drawText(tip + QPointF(2, a == 2 ? -2 : 10), QString::fromUtf8(kAxisNames[a]));
    }
    painter.drawText(to_screen(0, 0, -1.15) + QPointF(2, 12), QStringLiteral("|1⟩"));

    // Where the vector has been while stepping: a path from faint (oldest)
    // to strong, one dot per stop.
    if (i < trails_.size() && !trails_[i].empty()) {
      const auto& trail = trails_[i];
      QPointF previous = to_screen(trail.front().x, trail.front().y, trail.front().z);
      const double count = static_cast<double>(trail.size());
      for (std::size_t k = 0; k < trail.size(); ++k) {
        const QPointF point = to_screen(trail[k].x, trail[k].y, trail[k].z);
        const int alpha = static_cast<int>(60.0 + 150.0 * static_cast<double>(k + 1) / count);
        painter.setPen(QPen(QColor(213, 94, 0, alpha), 1.4));
        if (k > 0) painter.drawLine(previous, point);
        painter.setBrush(QColor(213, 94, 0, alpha));
        painter.drawEllipse(point, 2.2, 2.2);
        painter.setBrush(Qt::NoBrush);
        previous = point;
      }
      const BlochVector& now = vectors_[i];
      painter.setPen(QPen(QColor(213, 94, 0, 210), 1.4, Qt::DotLine));
      painter.drawLine(previous, to_screen(now.x, now.y, now.z));
    }

    // The vector: blue when pure, fading towards grey as it shortens
    // (the qubit is entangled with the rest, or the state is mixed).
    const BlochVector& vector = vectors_[i];
    const double length = std::min(1.0, vector.Length());
    const float fade = static_cast<float>(1.0 - length);
    const QColor color = QColor::fromRgbF(0.55f * fade, 0.35f + 0.2f * fade, 0.75f - 0.2f * fade);
    painter.setPen(QPen(color, 2.6));
    const QPointF tip = to_screen(vector.x, vector.y, vector.z);
    painter.drawLine(center, tip);
    painter.setBrush(color);
    painter.drawEllipse(tip, 4.0, 4.0);
    painter.setBrush(Qt::NoBrush);

    // The label below the |1⟩ axis label, never on it.
    const QRectF text_box(center.x() - cell / 2.0, center.y() + radius * 1.15 + 16, cell,
                          kLabelHeight + 8);
    QFont bold = font;
    bold.setBold(true);
    painter.setFont(bold);
    painter.setPen(Qt::black);
    painter.drawText(text_box, Qt::AlignHCenter | Qt::AlignTop,
                     i < names_.size() ? names_[i] : QStringLiteral("q%1").arg(i));
    painter.setFont(font);
    painter.setPen(QColor(85, 85, 85));
    const QString detail =
        length < 0.005 ? QStringLiteral("|r| = 0: fully entangled")
                       : QStringLiteral("|r| = %1   (%2, %3, %4)")
                             .arg(length, 0, 'f', 3)
                             .arg(vector.x, 0, 'f', 2)
                             .arg(vector.y, 0, 'f', 2)
                             .arg(vector.z, 0, 'f', 2);
    painter.drawText(text_box.translated(0, 15), Qt::AlignHCenter | Qt::AlignTop, detail);
  }
}

StateView::StateView(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  caption_ = new QLabel(this);
  caption_->setStyleSheet(QStringLiteral("font-weight: bold; padding: 4px;"));
  caption_->setWordWrap(true);
  layout->addWidget(caption_);
  tabs_ = new QTabWidget(this);
  layout->addWidget(tabs_);

  amplitudes_ = new QTableWidget(0, 5, this);
  amplitudes_->setObjectName(QStringLiteral("amplitudes"));
  amplitudes_->setHorizontalHeaderLabels({QStringLiteral("Basis state"), QStringLiteral("Amplitude"),
                                          QStringLiteral("Probability"), QStringLiteral("|amplitude|"),
                                          QStringLiteral("Phase / π")});
  amplitudes_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  // Basis states are as long as the register: never cut them off.
  amplitudes_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  amplitudes_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  amplitudes_->verticalHeader()->setVisible(false);
  amplitudes_->setAlternatingRowColors(true);
  MakeSortable(amplitudes_);
  tabs_->addTab(amplitudes_, QStringLiteral("Amplitudes"));

  probabilities_ = new PlotWidget(this);
  tabs_->addTab(probabilities_, QStringLiteral("Probabilities"));

  auto* bloch_page = new QWidget(this);
  auto* bloch_layout = new QVBoxLayout(bloch_page);
  bloch_layout->setContentsMargins(0, 0, 0, 0);
  bloch_note_ = new QLabel(bloch_page);
  bloch_note_->setWordWrap(true);
  bloch_note_->setStyleSheet(QStringLiteral("color: #555; padding: 4px;"));
  bloch_layout->addWidget(bloch_note_);
  auto* scroll = new QScrollArea(bloch_page);
  bloch_ = new BlochSpheres(scroll);
  scroll->setWidget(bloch_);
  scroll->setWidgetResizable(true);
  bloch_layout->addWidget(scroll);
  tabs_->addTab(bloch_page, QStringLiteral("Bloch vectors"));

  auto* entanglement_page = new QWidget(this);
  auto* entanglement_layout = new QVBoxLayout(entanglement_page);
  entanglement_layout->setContentsMargins(0, 0, 0, 0);
  entanglement_note_ = new QLabel(entanglement_page);
  entanglement_note_->setWordWrap(true);
  entanglement_note_->setStyleSheet(QStringLiteral("color: #555; padding: 4px;"));
  entanglement_layout->addWidget(entanglement_note_);
  entanglement_ = new QTableWidget(0, 2, entanglement_page);
  entanglement_->setObjectName(QStringLiteral("entanglement"));
  entanglement_->setHorizontalHeaderLabels(
      {QStringLiteral("Subsystem"), QStringLiteral("Entropy S (bits)")});
  entanglement_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  entanglement_->verticalHeader()->setVisible(false);
  MakeSortable(entanglement_);
  entanglement_layout->addWidget(entanglement_);
  tabs_->addTab(entanglement_page, QStringLiteral("Entanglement"));

  Clear(QStringLiteral("Run the program, or step through it, to see its state."));
}

QString StateView::BasisLabel(std::size_t index, int number_of_qubits) {
  QString bits;
  for (int q = 0; q < number_of_qubits; ++q) {
    bits += ((index >> (number_of_qubits - 1 - q)) & 1U) ? '1' : '0';
  }
  return bits;
}

void StateView::ShowPage(const QString& name) {
  for (int i = 0; i < tabs_->count(); ++i) {
    if (tabs_->tabText(i) == name) tabs_->setCurrentIndex(i);
  }
}

void StateView::Clear(const QString& message) {
  caption_->setText(message);
  amplitudes_->setRowCount(0);
  probabilities_->Clear();
  bloch_->SetVectors({}, {});
  bloch_note_->clear();
  entanglement_->setRowCount(0);
  entanglement_note_->clear();
}

void StateView::SetState(const quantum::QuantumState& state, const QString& caption,
                         const std::vector<QString>& qubit_names, bool continue_trail) {
  const int qubits = state.number_of_qubits();
  caption_->setText(QStringLiteral("%1 — %2 qubits, norm %3")
                        .arg(caption)
                        .arg(qubits)
                        .arg(state.Norm(), 0, 'f', 12));
  auto name_of = [&](int q) {
    return q < static_cast<int>(qubit_names.size()) ? qubit_names[static_cast<std::size_t>(q)]
                                                    : QStringLiteral("q%1").arg(q);
  };

  // Amplitudes, largest first.
  const std::vector<AmplitudeEntry> largest =
      LargestAmplitudes(state, static_cast<std::size_t>(kAmplitudeRows));
  amplitudes_->setRowCount(static_cast<int>(largest.size()));
  for (std::size_t row = 0; row < largest.size(); ++row) {
    const AmplitudeEntry& entry = largest[row];
    const int r = static_cast<int>(row);
    auto* basis = Cell(QStringLiteral("|%1⟩").arg(BasisLabel(entry.index, qubits)), false);
    basis->setData(kSortRole, static_cast<double>(entry.index));
    basis->setFont(QFont(QStringLiteral("monospace")));
    amplitudes_->setItem(r, 0, basis);
    QTableWidgetItem* amplitude = Cell(FormatComplex(entry.amplitude, 6));
    amplitude->setData(kSortRole, std::abs(entry.amplitude));  // By size.
    amplitudes_->setItem(r, 1, amplitude);
    amplitudes_->setItem(r, 2, Cell(QString::number(entry.probability, 'g', 8)));
    amplitudes_->setItem(r, 3, Cell(QString::number(std::abs(entry.amplitude), 'g', 8)));
    const double phase = std::abs(entry.amplitude) < 1e-14
                             ? 0.0
                             : std::arg(entry.amplitude) / std::numbers::pi;
    amplitudes_->setItem(r, 4, Cell(QString::number(phase, 'f', 4)));
  }

  Resort(amplitudes_);

  // Probabilities: every basis state for small registers, otherwise the
  // largest ones (said so in the title).
  PlotData plot;
  plot.x_label = QStringLiteral("basis state");
  plot.y_label = QStringLiteral("probability");
  plot.y_minimum = 0.0;
  plot.y_maximum = 1.0;
  PlotSeries bars;
  bars.name = QStringLiteral("probability");
  bars.style = PlotSeries::Style::kBars;
  if (qubits <= 6) {
    plot.title = QStringLiteral("All %1 basis states").arg(state.dimension());
    for (std::size_t index = 0; index < state.dimension(); ++index) {
      bars.x.push_back(static_cast<double>(index));
      bars.y.push_back(state.Probability(index));
      plot.category_labels.push_back(BasisLabel(index, qubits));
    }
  } else {
    const std::size_t shown = std::min<std::size_t>(32, largest.size());
    std::vector<AmplitudeEntry> entries(largest.begin(),
                                        largest.begin() + static_cast<std::ptrdiff_t>(shown));
    std::sort(entries.begin(), entries.end(),
              [](const AmplitudeEntry& a, const AmplitudeEntry& b) { return a.index < b.index; });
    double total = 0.0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
      bars.x.push_back(static_cast<double>(i));
      bars.y.push_back(entries[i].probability);
      plot.category_labels.push_back(BasisLabel(entries[i].index, qubits));
      total += entries[i].probability;
    }
    // Spread over many states, the largest may be tiny: let the axis fit
    // them rather than show empty bars on [0, 1].
    plot.y_minimum = 0.0;
    plot.y_maximum = 0.0;
    plot.title = QStringLiteral("Largest %1 of %2 basis states (together %3 of the probability)")
                     .arg(shown)
                     .arg(state.dimension())
                     .arg(CompactNumber(total));
  }
  plot.series.push_back(bars);
  plot.provenance = caption;
  probabilities_->SetData(plot);

  // Per-qubit views.
  entanglement_->setRowCount(0);
  if (qubits > kLargestPerQubitState) {
    bloch_->SetVectors({}, {});
    bloch_note_->setText(QStringLiteral("Bloch vectors are not computed above %1 qubits "
                                        "(each needs a pass over all 2^n amplitudes).")
                             .arg(kLargestPerQubitState));
    entanglement_note_->setText(bloch_note_->text());
    return;
  }
  std::vector<BlochVector> vectors;
  std::vector<QString> names;
  for (int q = 0; q < qubits; ++q) {
    vectors.push_back(QubitBlochVector(state, q));
    names.push_back(name_of(q));
  }
  // The trail: earlier vectors of this stepped run (not of another run).
  if (!continue_trail || trails_.size() != vectors.size()) trails_.assign(vectors.size(), {});
  bloch_note_->setText(QStringLiteral(
      "Each qubit's reduced state. |r| = 1: the qubit is in a pure state of its own; "
      "|r| < 1: it is entangled with the other qubits.%1")
                           .arg(continue_trail ? QStringLiteral(" Orange dots: where it was at the "
                                                                "earlier stops of this stepped run.")
                                               : QString()));
  bloch_->SetVectors(vectors, names, trails_);
  for (std::size_t q = 0; q < vectors.size(); ++q) trails_[q].push_back(vectors[q]);

  // Entropies: each qubit against the rest (from its Bloch vector), then the
  // cut between the first half and the second half of the register.
  entanglement_note_->setText(QStringLiteral(
      "Von Neumann entropy of each subsystem's reduced state. For a pure state, "
      "S(A) = S(rest); 0 means no entanglement across the cut, 1 bit per qubit is maximal."));
  int row = 0;
  for (int q = 0; q < qubits; ++q) {
    const double length = std::min(1.0, vectors[static_cast<std::size_t>(q)].Length());
    entanglement_->insertRow(row);
    entanglement_->setItem(row, 0, Cell(name_of(q) + QStringLiteral(" | rest"), false));
    entanglement_->setItem(row, 1, Cell(QString::number(BinaryEntropy((1.0 + length) / 2.0), 'f', 6)));
    ++row;
  }
  // (With fewer than 4 qubits, half the register is one qubit: a row
  // already shown above.)
  if (qubits >= 4) {
    std::vector<int> half;
    for (int q = 0; q < qubits / 2; ++q) half.push_back(q);
    try {
      const double entropy = EntanglementEntropy(state, half);
      entanglement_->insertRow(row);
      entanglement_->setItem(
          row, 0,
          Cell(QStringLiteral("%1…%2 | %3…%4")
                   .arg(name_of(0), name_of(qubits / 2 - 1), name_of(qubits / 2), name_of(qubits - 1)),
               false));
      entanglement_->setItem(row, 1, Cell(QString::number(entropy, 'f', 6)));
    } catch (const quantum::Error&) {
      // Too large to diagonalize; the per-qubit rows still stand.
    }
  }
  Resort(entanglement_);
}

}  // namespace neqsim::gui
