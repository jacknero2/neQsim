#include "gui/annealing_view.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QContextMenuEvent>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include "app/analysis.h"
#include "gui/inspector.h"
#include "gui/math_text.h"
#include "gui/plot_widget.h"
#include "gui/state_view.h"
#include "gui/table_sorting.h"

namespace neqsim::gui {

namespace {

// Spectra are computed by Lanczos iteration up to this many spins.
constexpr int kLargestSpectrum = 16;
// Up to this many spins the spectrum is computed without being asked.
constexpr int kAutomaticSpectrum = 10;
constexpr int kSpectrumPoints = 41;
constexpr int kControlPoints = 5;

QTableWidgetItem* Cell(const QString& text) { return new SortableItem(text); }

}  // namespace

// ------------------------------------------------------------ ProblemGraph

ProblemGraph::ProblemGraph(QWidget* parent) : QWidget(parent) { setMinimumSize(160, 160); }

void ProblemGraph::SetProblem(std::optional<quantum::IsingProblem> problem) {
  problem_ = std::move(problem);
  update();
}

void ProblemGraph::SetAssignment(std::optional<std::size_t> assignment) {
  assignment_ = assignment;
  update();
}

void ProblemGraph::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.fillRect(rect(), Qt::white);
  QFont font = painter.font();
  font.setPixelSize(11);
  painter.setFont(font);
  if (!problem_ || problem_->number_of_spins() == 0) {
    painter.setPen(QColor(150, 150, 150));
    painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("No problem defined"));
    return;
  }
  const int spins = problem_->number_of_spins();
  // The caption takes as many lines as the width needs (fonts differ by
  // platform); the graph goes in the space below it.
  const QString caption =
      assignment_ ? QStringLiteral("Most likely assignment: white ↑ (0), dark ↓ (1); "
                                   "dotted = unsatisfied coupling")
                  : QStringLiteral("blue J < 0 (aligns), orange J > 0; width ∝ |J|");
  const QRectF caption_box =
      painter.boundingRect(QRectF(4, 2, std::max(10, width() - 8), height()),
                           Qt::AlignLeft | Qt::TextWordWrap, caption);
  const QRectF graph_area(0, caption_box.bottom() + 4, width(),
                          std::max(10.0, height() - caption_box.bottom() - 4));
  const QPointF center = graph_area.center();
  const double radius = std::min(graph_area.width(), graph_area.height()) * 0.38;
  auto position = [&](int spin) {
    const double angle = -std::numbers::pi / 2 + 2 * std::numbers::pi * spin / spins;
    return center + QPointF(std::cos(angle), std::sin(angle)) * radius;
  };
  double largest_coupling = 1e-300;
  for (const quantum::Coupling& coupling : problem_->couplings()) {
    largest_coupling = std::max(largest_coupling, std::abs(coupling.strength));
  }
  double largest_field = 1e-300;
  for (double field : problem_->fields()) largest_field = std::max(largest_field, std::abs(field));

  for (const quantum::Coupling& coupling : problem_->couplings()) {
    if (coupling.strength == 0.0) continue;
    const double weight = std::abs(coupling.strength) / largest_coupling;
    QColor color = coupling.strength < 0 ? QColor(0, 114, 178) : QColor(213, 94, 0);
    bool satisfied = true;
    if (assignment_) {
      // A coupling J z_i z_j is satisfied when it lowers the energy.
      const int bit_first = static_cast<int>((*assignment_ >> (spins - 1 - coupling.first)) & 1U);
      const int bit_second = static_cast<int>((*assignment_ >> (spins - 1 - coupling.second)) & 1U);
      const double product = bit_first == bit_second ? 1.0 : -1.0;
      satisfied = coupling.strength * product < 0;
      if (!satisfied) color.setAlpha(90);
    }
    painter.setPen(QPen(color, 1.0 + 3.5 * weight, satisfied ? Qt::SolidLine : Qt::DotLine));
    painter.drawLine(position(coupling.first), position(coupling.second));
  }
  const double node_radius = std::clamp(radius * 0.9 / std::max(1, spins), 7.0, 15.0);
  for (int spin = 0; spin < spins; ++spin) {
    const double field = problem_->fields()[static_cast<std::size_t>(spin)];
    QColor fill(245, 245, 245);
    if (assignment_) {
      const bool down = ((*assignment_ >> (spins - 1 - spin)) & 1U) != 0;
      fill = down ? QColor(60, 60, 60) : QColor(255, 255, 255);
    } else if (field != 0.0) {
      const double weight = std::abs(field) / largest_field;
      fill = field < 0 ? QColor::fromRgbF(1 - 0.6f * static_cast<float>(weight),
                                          1 - 0.3f * static_cast<float>(weight), 1)
                       : QColor::fromRgbF(1, 1 - 0.4f * static_cast<float>(weight),
                                          1 - 0.6f * static_cast<float>(weight));
    }
    painter.setPen(QPen(QColor(50, 50, 50), 1.3));
    painter.setBrush(fill);
    painter.drawEllipse(position(spin), node_radius, node_radius);
    painter.setPen(assignment_ && fill.lightness() < 128 ? Qt::white : Qt::black);
    painter.drawText(QRectF(position(spin) - QPointF(node_radius, node_radius),
                            QSizeF(2 * node_radius, 2 * node_radius)),
                     Qt::AlignCenter, QString::number(spin));
  }
  painter.setPen(QColor(90, 90, 90));
  painter.drawText(caption_box, Qt::AlignLeft | Qt::TextWordWrap, caption);
}

// ---------------------------------------------------------- ScheduleEditor

void ProblemGraph::contextMenuEvent(QContextMenuEvent* event) {
  QMenu menu(this);
  QAction* export_action = menu.addAction(QStringLiteral("Export image…"));
  if (menu.exec(event->globalPos()) == export_action) ExportWidgetPicture(this, QStringLiteral("problem_graph"));
}

void ScheduleEditor::contextMenuEvent(QContextMenuEvent* event) {
  QMenu menu(this);
  QAction* export_action = menu.addAction(QStringLiteral("Export image…"));
  if (menu.exec(event->globalPos()) == export_action) ExportWidgetPicture(this, QStringLiteral("schedule"));
}

ScheduleEditor::ScheduleEditor(QWidget* parent) : QWidget(parent) {
  setMinimumSize(220, 180);
  setMouseTracking(true);
  setToolTip(QStringLiteral(
      "Blue A(s): the driver, a transverse field that holds every qubit in superposition; it "
      "starts strong. Orange B(s): the problem H_P, which takes over by the end so the qubits "
      "settle into the answer.\n\nDrag a point to change the schedule; double-click to add a "
      "point, double-click a point to remove it. Changes are written to the file."));
}

void ScheduleEditor::SetSchedule(const std::optional<quantum::AnnealingSchedule>& schedule) {
  if (dragged_curve_ >= 0) return;  // Our own edit coming back; keep the points.
  schedule_ = schedule;
  points_[0].clear();
  points_[1].clear();
  maximum_value_ = 1.0;
  if (!schedule_) {
    update();
    return;
  }
  for (int i = 0; i < kControlPoints; ++i) {
    const double s = static_cast<double>(i) / (kControlPoints - 1);
    points_[0].push_back(QPointF(s, schedule_->driver_strength(s)));
    points_[1].push_back(QPointF(s, schedule_->problem_strength(s)));
  }
  for (int k = 0; k <= 100; ++k) {
    const double s = k / 100.0;
    maximum_value_ = std::max({maximum_value_, schedule_->driver_strength(s),
                               schedule_->problem_strength(s)});
  }
  update();
}

QString ScheduleEditor::PiecewiseExpression(const std::vector<QPointF>& points) {
  QStringList parts{QStringLiteral("s")};
  for (const QPointF& point : points) {
    parts << QString::number(point.x(), 'g', 4) << QString::number(point.y(), 'g', 4);
  }
  return QStringLiteral("piecewise(") + parts.join(QStringLiteral(", ")) + ")";
}

QRectF ScheduleEditor::Frame() const {
  return QRectF(46, 28, std::max(10, width() - 64), std::max(10, height() - 62));
}

QPointF ScheduleEditor::ToScreen(double s, double value) const {
  const QRectF frame = Frame();
  return QPointF(frame.left() + s * frame.width(),
                 frame.bottom() - value / (maximum_value_ * 1.1) * frame.height());
}

QPointF ScheduleEditor::FromScreen(const QPointF& point) const {
  const QRectF frame = Frame();
  return QPointF(std::clamp((point.x() - frame.left()) / frame.width(), 0.0, 1.0),
                 std::max(0.0, (frame.bottom() - point.y()) / frame.height() * maximum_value_ * 1.1));
}

std::pair<int, int> ScheduleEditor::PointAt(const QPointF& position) const {
  for (int curve = 0; curve < 2; ++curve) {
    for (std::size_t i = 0; i < points_[curve].size(); ++i) {
      const QPointF screen = ToScreen(points_[curve][i].x(), points_[curve][i].y());
      if (std::hypot(screen.x() - position.x(), screen.y() - position.y()) < 8.0) {
        return {curve, static_cast<int>(i)};
      }
    }
  }
  return {-1, -1};
}

void ScheduleEditor::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.fillRect(rect(), Qt::white);
  QFont font = painter.font();
  font.setPixelSize(12);
  painter.setFont(font);
  const QRectF frame = Frame();
  painter.setPen(QColor(60, 60, 60));
  painter.drawRect(frame);
  for (int k = 0; k <= 4; ++k) {
    const double s = k / 4.0;
    painter.drawText(QRectF(ToScreen(s, 0).x() - 20, frame.bottom() + 3, 40, 14),
                     Qt::AlignCenter, QString::number(s));
    const double value = maximum_value_ * k / 4.0;
    painter.drawText(QRectF(2, ToScreen(0, value).y() - 7, 40, 14),
                     Qt::AlignRight | Qt::AlignVCenter, QString::number(value, 'g', 3));
  }
  painter.drawText(QRectF(frame.left(), height() - 18, frame.width(), 16), Qt::AlignCenter,
                   QStringLiteral("s = t / T"));
  if (!schedule_) {
    painter.setPen(QColor(150, 150, 150));
    painter.drawText(frame, Qt::AlignCenter, QStringLiteral("No anneal in this program"));
    return;
  }
  const QColor colors[2] = {PaletteColor(0), PaletteColor(1)};
  const char* const kNames[2] = {"A(s): driver", "B(s): problem"};
  double legend_x = frame.left() + 8;
  for (int curve = 0; curve < 2; ++curve) {
    // The curve as it will run: from the file, or from the points being dragged.
    QPolygonF line;
    const bool editing = dragged_curve_ >= 0;
    for (int k = 0; k <= 200; ++k) {
      const double s = k / 200.0;
      double value = 0.0;
      if (editing) {
        const auto& points = points_[curve];
        if (s <= points.front().x()) {
          value = points.front().y();
        } else if (s >= points.back().x()) {
          value = points.back().y();
        } else {
          for (std::size_t i = 1; i < points.size(); ++i) {
            if (s <= points[i].x()) {
              const double width = points[i].x() - points[i - 1].x();
              const double fraction = width > 0 ? (s - points[i - 1].x()) / width : 0.0;
              value = points[i - 1].y() + fraction * (points[i].y() - points[i - 1].y());
              break;
            }
          }
        }
      } else {
        value = curve == 0 ? schedule_->driver_strength(s) : schedule_->problem_strength(s);
      }
      line << ToScreen(s, value);
    }
    painter.setPen(QPen(colors[curve], 2.2));
    painter.drawPolyline(line);
    painter.setBrush(Qt::white);
    for (const QPointF& point : points_[curve]) {
      painter.drawEllipse(ToScreen(point.x(), point.y()), 4.5, 4.5);
    }
    painter.setBrush(Qt::NoBrush);
    // Legend above the frame, each name in its curve's colour; wrapped
    // onto a second line when the two do not fit side by side.
    const QString name = QString::fromUtf8(kNames[curve]);
    const double name_width = painter.fontMetrics().horizontalAdvance(name);
    QPointF at(legend_x, frame.top() - 8);
    if (curve == 1 && legend_x + name_width > frame.right()) at = QPointF(frame.left() + 8, frame.top() + 14);
    painter.drawText(at, name);
    legend_x += name_width + 18;
  }
}

void ScheduleEditor::mousePressEvent(QMouseEvent* event) {
  const auto [curve, point] = PointAt(event->position());
  dragged_curve_ = curve;
  dragged_point_ = point;
}

void ScheduleEditor::mouseMoveEvent(QMouseEvent* event) {
  if (dragged_curve_ < 0) {
    setCursor(PointAt(event->position()).first >= 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
    return;
  }
  auto& points = points_[dragged_curve_];
  QPointF value = FromScreen(event->position());
  // End points stay at s = 0 and 1; inner points stay between neighbours.
  const std::size_t index = static_cast<std::size_t>(dragged_point_);
  if (index == 0) {
    value.setX(0.0);
  } else if (index + 1 == points.size()) {
    value.setX(1.0);
  } else {
    value.setX(std::clamp(value.x(), points[index - 1].x() + 0.01, points[index + 1].x() - 0.01));
  }
  points[index] = value;
  update();
}

void ScheduleEditor::mouseReleaseEvent(QMouseEvent* /*event*/) {
  if (dragged_curve_ < 0) return;
  const QString driver = PiecewiseExpression(points_[0]);
  const QString problem = PiecewiseExpression(points_[1]);
  Q_EMIT ScheduleEdited(driver, problem);
  dragged_curve_ = -1;
  dragged_point_ = -1;
  update();
}

void ScheduleEditor::mouseDoubleClickEvent(QMouseEvent* event) {
  if (!schedule_) return;
  const auto [curve, point] = PointAt(event->position());
  if (curve >= 0) {
    auto& points = points_[curve];
    if (point > 0 && point + 1 < static_cast<int>(points.size())) {
      points.erase(points.begin() + point);
    }
  } else {
    // Add a point to the nearer curve.
    const QPointF value = FromScreen(event->position());
    const double driver = schedule_->driver_strength(value.x());
    const double problem = schedule_->problem_strength(value.x());
    const int target = std::abs(driver - value.y()) < std::abs(problem - value.y()) ? 0 : 1;
    auto& points = points_[target];
    auto position = std::lower_bound(points.begin(), points.end(), value,
                                     [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
    points.insert(position, value);
  }
  Q_EMIT ScheduleEdited(PiecewiseExpression(points_[0]), PiecewiseExpression(points_[1]));
  update();
}

// ----------------------------------------------------------- AnnealingView

AnnealingView::AnnealingView(QWidget* parent)
    : QWidget(parent), spectrum_watcher_(new QFutureWatcher<Spectrum>(this)) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  summary_ = new QLabel(this);
  summary_->setWordWrap(true);
  // A long Hamiltonian scrolls sideways within its line rather than
  // making the whole window wider.
  auto* summary_scroll = new QScrollArea(this);
  summary_scroll->setWidget(summary_);
  summary_scroll->setWidgetResizable(true);
  summary_scroll->setFrameShape(QFrame::NoFrame);
  summary_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  summary_scroll->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
  summary_scroll->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Maximum);
  summary_scroll->setMinimumWidth(100);
  layout->addWidget(summary_scroll);

  auto* splitter = new QSplitter(Qt::Horizontal, this);

  splitter->setChildrenCollapsible(false);  // Panes shrink to a minimum, never vanish.
  layout->addWidget(splitter, 1);

  auto* left = new QSplitter(Qt::Vertical, splitter);

  left->setChildrenCollapsible(false);  // Panes shrink to a minimum, never vanish.
  problem_table_ = new QTableWidget(0, 3, left);
  problem_table_->setObjectName(QStringLiteral("problem_terms"));
  problem_table_->setHorizontalHeaderLabels(
      {QStringLiteral("Term"), QStringLiteral("Spins"), QStringLiteral("Coefficient")});
  MakeSortable(problem_table_);
  // Columns as wide as their contents and headings (with the sort arrow),
  // the last taking the rest: headings are never cut off.
  problem_table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  problem_table_->horizontalHeader()->setStretchLastSection(true);
  problem_table_->verticalHeader()->setVisible(false);
  problem_table_->setToolTip(QStringLiteral("Terms of H_P = Σ J_ij Z_i Z_j + Σ h_i Z_i + c. "
                                            "Edit them in the file's problem block."));
  graph_ = new ProblemGraph(left);
  left->addWidget(problem_table_);
  left->addWidget(graph_);
  splitter->addWidget(left);

  auto* tabs = new QTabWidget(splitter);
  tabs_ = tabs;
  splitter->addWidget(tabs);
  splitter->setStretchFactor(0, 2);
  splitter->setStretchFactor(1, 3);

  schedule_ = new ScheduleEditor(tabs);
  connect(schedule_, &ScheduleEditor::ScheduleEdited, this, &AnnealingView::ScheduleEdited);
  tabs->addTab(schedule_, QStringLiteral("Schedule"));

  auto* spectrum_page = new QWidget(tabs);
  auto* spectrum_layout = new QVBoxLayout(spectrum_page);
  auto* spectrum_bar = new QHBoxLayout;
  spectrum_button_ = new QPushButton(QStringLiteral("Compute spectrum and gap"), spectrum_page);
  connect(spectrum_button_, &QPushButton::clicked, this, &AnnealingView::ComputeSpectrum);
  spectrum_bar->addWidget(spectrum_button_);
  spectrum_bar->addStretch(1);
  spectrum_layout->addLayout(spectrum_bar);
  // Under the button, the full width: a long note beside it was squeezed
  // into a tall, narrow column.
  spectrum_note_ = new QLabel(spectrum_page);
  spectrum_note_->setWordWrap(true);
  spectrum_note_->setStyleSheet(QStringLiteral("color: #333;"));
  spectrum_layout->addWidget(spectrum_note_);
  spectrum_plot_ = new PlotWidget(spectrum_page);
  spectrum_layout->addWidget(spectrum_plot_, 1);
  tabs->addTab(spectrum_page, QStringLiteral("Spectrum"));
  connect(spectrum_watcher_, &QFutureWatcher<Spectrum>::finished, this, &AnnealingView::ShowSpectrum);

  auto* watch_page = new QWidget(tabs);
  auto* watch_layout = new QVBoxLayout(watch_page);
  auto* watch_bar = new QHBoxLayout;
  watch_button_ = new QPushButton(QStringLiteral("Watch the anneal"), watch_page);
  watch_button_->setToolTip(QStringLiteral(
      "Runs the first sweep point, stopping at evenly spaced Trotter steps to record "
      "P(optimal), ⟨H_P⟩ and the overlap with the ground state of H(s)."));
  sample_count_ = new QSpinBox(watch_page);
  sample_count_->setRange(4, 400);
  sample_count_->setValue(50);
  sample_count_->setSuffix(QStringLiteral(" samples"));
  connect(watch_button_, &QPushButton::clicked, this,
          [this] { Q_EMIT WatchRequested(sample_count_->value()); });
  watch_bar->addWidget(watch_button_);
  watch_bar->addWidget(sample_count_);
  watch_bar->addStretch(1);
  watch_layout->addLayout(watch_bar);
  probability_plot_ = new PlotWidget(watch_page);
  energy_plot_ = new PlotWidget(watch_page);
  watch_layout->addWidget(probability_plot_, 1);
  watch_layout->addWidget(energy_plot_, 1);
  tabs->addTab(watch_page, QStringLiteral("Watch"));

  SetExperiment(nullptr);
}

void AnnealingView::SetExperiment(std::shared_ptr<const BuiltExperiment> built) {
  const bool problem_changed =
      !built_ || !built || !built_->problem != !built->problem ||
      (built->problem && built_->problem &&
       (built->problem->ToString() != built_->problem->ToString()));
  built_ = std::move(built);
  const bool has_problem = built_ && built_->problem;
  if (!has_problem) {
    summary_->setWordWrap(true);
    summary_->setText(QStringLiteral(
        "This program has no problem to anneal. Add one, e.g.\n"
        "  problem maxcut { edge 0, 1; edge 1, 2; edge 2, 0 }\n  anneal { time = 10 }"));
  } else {
    const quantum::IsingProblem& problem = *built_->problem;
    SetMathLabel(summary_, Inspector::HamiltonianLatex(problem, 8), 11.0);
    summary_->setToolTip(QStringLiteral("H_P = %1").arg(Inspector::HamiltonianText(problem, 64)));
  }
  FillProblemTable();
  graph_->SetProblem(has_problem ? built_->problem : std::nullopt);
  schedule_->SetSchedule(built_ ? built_->schedule : std::nullopt);
  spectrum_button_->setEnabled(has_problem && built_->schedule &&
                               built_->problem->number_of_spins() <= kLargestSpectrum);
  watch_button_->setEnabled(has_problem && built_->schedule);
  if (has_problem && built_->problem->number_of_spins() > kLargestSpectrum) {
    spectrum_note_->setText(QStringLiteral("Spectra are computed up to %1 spins.")
                                .arg(kLargestSpectrum));
  }
  if (problem_changed) {
    ground_energy_.reset();
    graph_->SetAssignment(std::nullopt);
    spectrum_plot_->Clear();
    if (!has_problem || built_->problem->number_of_spins() <= kLargestSpectrum) {
      spectrum_note_->clear();
    }
  }
  // Small problems: the spectrum is worked out straight away, whenever the
  // problem or the schedule changes, so the tab is never empty.
  if (has_problem && built_->schedule && built_->problem->number_of_spins() <= kAutomaticSpectrum) {
    QString key = QString::fromStdString(built_->problem->ToString());
    for (int k = 0; k <= 8; ++k) {
      key += QStringLiteral(";%1,%2")
                 .arg(built_->schedule->driver_strength(k / 8.0), 0, 'g', 12)
                 .arg(built_->schedule->problem_strength(k / 8.0), 0, 'g', 12);
    }
    if (key != spectrum_key_) {
      spectrum_key_ = key;
      if (spectrum_watcher_->isRunning()) {
        spectrum_pending_ = true;
      } else {
        ComputeSpectrum();
      }
    }
  }
}

void AnnealingView::FillProblemTable() {
  problem_table_->setRowCount(0);
  if (!built_ || !built_->problem) return;
  const quantum::IsingProblem& problem = *built_->problem;
  int row = 0;
  auto add = [&](const QString& term, const QString& spins, double coefficient) {
    problem_table_->insertRow(row);
    problem_table_->setItem(row, 0, Cell(term));
    problem_table_->setItem(row, 1, Cell(spins));
    problem_table_->setItem(row, 2, Cell(QString::number(coefficient, 'g', 10)));
    ++row;
  };
  for (const quantum::Coupling& coupling : problem.couplings()) {
    add(QStringLiteral("J Z%1Z%2").arg(Subscript(coupling.first), Subscript(coupling.second)),
        QStringLiteral("%1, %2").arg(coupling.first).arg(coupling.second), coupling.strength);
  }
  for (int spin = 0; spin < problem.number_of_spins(); ++spin) {
    const double field = problem.fields()[static_cast<std::size_t>(spin)];
    if (field != 0.0) add(QStringLiteral("h Z%1").arg(Subscript(spin)), QString::number(spin), field);
  }
  if (problem.offset() != 0.0) add(QStringLiteral("offset"), QString(), problem.offset());
  Resort(problem_table_);
}

void AnnealingView::SetAssignment(std::optional<std::size_t> assignment) {
  graph_->SetAssignment(assignment);
}

void AnnealingView::ComputeSpectrum() {
  if (!built_ || !built_->problem || !built_->schedule || spectrum_watcher_->isRunning()) return;
  spectrum_button_->setEnabled(false);
  spectrum_note_->setText(QStringLiteral("Computing…"));
  const quantum::IsingProblem problem = *built_->problem;
  const quantum::AnnealingSchedule schedule = *built_->schedule;
  spectrum_watcher_->setFuture(QtConcurrent::run([problem, schedule]() {
    Spectrum spectrum;
    spectrum.levels.resize(2);
    for (int i = 0; i < kSpectrumPoints; ++i) {
      const double s = static_cast<double>(i) / (kSpectrumPoints - 1);
      const LowSpectrum low = IsingLowSpectrum(problem, schedule.driver_strength(s),
                                               schedule.problem_strength(s));
      spectrum.s.push_back(s);
      for (std::size_t k = 0; k < 2; ++k) {
        spectrum.levels[k].push_back(k < low.energies.size()
                                         ? low.energies[k]
                                         : std::numeric_limits<double>::quiet_NaN());
      }
      spectrum.gap.push_back(low.Gap());
      spectrum.even_sector = low.even_sector;
    }
    return spectrum;
  }));
}

void AnnealingView::ShowSpectrum() {
  spectrum_button_->setEnabled(true);
  if (spectrum_pending_) {
    // The problem changed while this one was computed: do the new one.
    spectrum_pending_ = false;
    ComputeSpectrum();
    return;
  }
  const Spectrum spectrum = spectrum_watcher_->result();
  PlotData plot_data;
  plot_data.title = QStringLiteral("Lowest levels of H(s) = A(s) H_D + B(s) H_P");
  plot_data.x_label = QStringLiteral("s");
  plot_data.x_minimum = 0.0;
  plot_data.x_maximum = 1.0;
  plot_data.y_label = QStringLiteral("energy");
  const char* const kNames[] = {"E₀ (ground)", "E₁"};
  for (std::size_t k = 0; k < spectrum.levels.size(); ++k) {
    PlotSeries series;
    series.name = QString::fromUtf8(kNames[k]);
    series.style = PlotSeries::Style::kLine;
    series.x = spectrum.s;
    series.y = spectrum.levels[k];
    plot_data.series.push_back(series);
  }
  PlotSeries gap;
  gap.name = QStringLiteral("gap E₁ − E₀");
  gap.style = PlotSeries::Style::kLine;
  gap.dashed = true;
  gap.x = spectrum.s;
  gap.y = spectrum.gap;
  plot_data.series.push_back(gap);

  // The minimum gap before s = 1, where a degenerate ground state of H_P
  // closes the gap without making the anneal harder.
  std::size_t best = 0;
  double minimum = std::numeric_limits<double>::infinity();
  for (std::size_t i = 0; i + 1 < spectrum.gap.size(); ++i) {
    if (spectrum.gap[i] < minimum) {
      minimum = spectrum.gap[i];
      best = i;
    }
  }
  if (std::isfinite(minimum)) {
    plot_data.markers.push_back({spectrum.s[best], QStringLiteral("Δ_min")});
    QString note = QStringLiteral("Minimum gap Δ = %1 at s ≈ %2 (sampled at %3 points). "
                                  "Adiabatic time scale 1/Δ² ≈ %4.")
                       .arg(minimum, 0, 'g', 4)
                       .arg(spectrum.s[best], 0, 'g', 3)
                       .arg(kSpectrumPoints)
                       .arg(1.0 / (minimum * minimum), 0, 'g', 3);
    if (spectrum.even_sector) {
      note += QStringLiteral(" H_P has no fields, so levels are those even under flipping every "
                             "spin: the only sector an anneal from |+⟩ⁿ reaches.");
    }
    if (spectrum.gap.back() < 1e-9) {
      note += QStringLiteral(" The gap closes at s = 1 because H_P has a degenerate ground "
                             "state; that point is not counted.");
    }
    spectrum_note_->setText(note);
  }
  plot_data.provenance = QStringLiteral("Lanczos low spectrum, %1 points in s").arg(kSpectrumPoints);
  spectrum_plot_->SetData(plot_data);
}

void AnnealingView::ShowSubTab(const QString& name) {
  for (int i = 0; i < tabs_->count(); ++i) {
    if (tabs_->tabText(i) == name) tabs_->setCurrentIndex(i);
  }
}

void AnnealingView::ClearSamples() {
  samples_.clear();
  UpdateWatchPlots();
}

void AnnealingView::AddSample(const AnnealSample& sample) {
  samples_.push_back(sample);
  UpdateWatchPlots();
}

void AnnealingView::SetWatching(bool watching) {
  watch_button_->setEnabled(!watching && built_ && built_->problem && built_->schedule);
}

void AnnealingView::UpdateWatchPlots() {
  PlotData probabilities;
  probabilities.title = QStringLiteral("During the anneal");
  probabilities.x_label = QStringLiteral("s");
  probabilities.x_minimum = 0.0;
  probabilities.x_maximum = 1.0;
  probabilities.y_label = QStringLiteral("probability");
  probabilities.y_minimum = 0.0;
  probabilities.y_maximum = 1.0;
  PlotSeries ground;
  ground.name = QStringLiteral("P(optimal)");
  PlotSeries overlap;
  overlap.name = QStringLiteral("overlap with ground state of H(s)");
  overlap.dashed = true;
  PlotData energies;
  energies.x_label = QStringLiteral("s");
  energies.x_minimum = 0.0;
  energies.x_maximum = 1.0;
  energies.y_label = QStringLiteral("energy");
  PlotSeries expected;
  expected.name = QStringLiteral("⟨H_P⟩");
  for (const AnnealSample& sample : samples_) {
    ground.x.push_back(sample.s);
    ground.y.push_back(sample.ground_probability);
    expected.x.push_back(sample.s);
    expected.y.push_back(sample.expected_energy);
    if (!std::isnan(sample.instantaneous_overlap)) {
      overlap.x.push_back(sample.s);
      overlap.y.push_back(sample.instantaneous_overlap);
    }
  }
  probabilities.series.push_back(ground);
  if (!overlap.x.empty()) probabilities.series.push_back(overlap);
  energies.series.push_back(expected);
  if (built_ && built_->problem && !samples_.empty() && built_->problem->number_of_spins() <= 24) {
    if (!ground_energy_) ground_energy_ = built_->problem->FindGroundStates().energy;
    const double minimum = *ground_energy_;
    PlotSeries floor;
    floor.name = QStringLiteral("ground energy of H_P");
    floor.style = PlotSeries::Style::kLine;
    floor.dashed = true;
    floor.x = {0.0, 1.0};
    floor.y = {minimum, minimum};
    energies.series.push_back(floor);
  }
  probability_plot_->SetData(probabilities);
  energy_plot_->SetData(energies);
}

}  // namespace neqsim::gui
