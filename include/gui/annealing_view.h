// The Annealing tab: the problem as a table and a graph, the schedule
// A(s), B(s) with points that can be dragged (written back into the file
// as piecewise(...)), the low spectrum of H(s) with its minimum gap, and a
// watched anneal that plots the success probability and the overlap with
// the instantaneous ground state as the anneal runs.
#ifndef NEQSIM_GUI_ANNEALING_VIEW_H_
#define NEQSIM_GUI_ANNEALING_VIEW_H_

#include <memory>
#include <optional>
#include <vector>

#include <QFutureWatcher>
#include <QWidget>

#include "app/builder.h"
#include "gui/run_controller.h"

class QLabel;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTableWidget;

namespace neqsim::gui {

class PlotWidget;

// Spins on a circle, couplings as edges (blue J < 0, red J > 0, width
// |J|), fields as the fill of each spin; after a run, each spin shows the
// most likely assignment.
class ProblemGraph : public QWidget {
  Q_OBJECT

 public:
  explicit ProblemGraph(QWidget* parent = nullptr);
  void SetProblem(std::optional<quantum::IsingProblem> problem);
  // Basis state to colour the spins by (bit = 1: spin down); none clears.
  void SetAssignment(std::optional<std::size_t> assignment);

 protected:
  void contextMenuEvent(QContextMenuEvent* event) override;
  void paintEvent(QPaintEvent* event) override;

 private:
  std::optional<quantum::IsingProblem> problem_;
  std::optional<std::size_t> assignment_;
};

// A(s) and B(s) on [0, 1], with draggable control points.
class ScheduleEditor : public QWidget {
  Q_OBJECT

 public:
  explicit ScheduleEditor(QWidget* parent = nullptr);
  void SetSchedule(const std::optional<quantum::AnnealingSchedule>& schedule);

  // "piecewise(s, 0, 1, 0.5, 0.3, 1, 0)" for a list of (s, value) points.
  static QString PiecewiseExpression(const std::vector<QPointF>& points);

 Q_SIGNALS:
  // The user moved a point: the new A(s) and B(s), as expressions in s.
  void ScheduleEdited(const QString& driver, const QString& problem);

 protected:
  void contextMenuEvent(QContextMenuEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;

 private:
  QRectF Frame() const;
  QPointF ToScreen(double s, double value) const;
  QPointF FromScreen(const QPointF& point) const;
  // Curve and point list being dragged: 0 = A, 1 = B; -1 none.
  std::pair<int, int> PointAt(const QPointF& position) const;

  std::optional<quantum::AnnealingSchedule> schedule_;
  std::vector<QPointF> points_[2];  // Control points of A and B.
  double maximum_value_ = 1.0;
  int dragged_curve_ = -1;
  int dragged_point_ = -1;
};

class AnnealingView : public QWidget {
  Q_OBJECT

 public:
  explicit AnnealingView(QWidget* parent = nullptr);

  void SetExperiment(std::shared_ptr<const BuiltExperiment> built);
  void SetAssignment(std::optional<std::size_t> assignment);
  void ClearSamples();
  void AddSample(const AnnealSample& sample);
  void SetWatching(bool watching);
  void ComputeSpectrum();
  void ShowSubTab(const QString& name);

 Q_SIGNALS:
  void WatchRequested(int samples);
  void ScheduleEdited(const QString& driver, const QString& problem);

 private:
  void FillProblemTable();
  void ShowSpectrum();
  void UpdateWatchPlots();

  struct Spectrum {
    std::vector<double> s;
    std::vector<std::vector<double>> levels;  // levels[k][i]: level k at s[i].
    std::vector<double> gap;
    bool even_sector = false;  // See LowSpectrum::even_sector.
  };

  std::shared_ptr<const BuiltExperiment> built_;
  std::vector<AnnealSample> samples_;
  // Ground energy of H_P, found by brute force once per problem.
  std::optional<double> ground_energy_;
  QLabel* summary_;
  QTabWidget* tabs_;
  QTableWidget* problem_table_;
  ProblemGraph* graph_;
  ScheduleEditor* schedule_;
  PlotWidget* spectrum_plot_;
  QLabel* spectrum_note_;
  QPushButton* spectrum_button_;
  QFutureWatcher<Spectrum>* spectrum_watcher_;
  QString spectrum_key_;          // Problem and schedule of the spectrum shown.
  bool spectrum_pending_ = false;  // Changed while one was being computed.
  PlotWidget* probability_plot_;
  PlotWidget* energy_plot_;
  QSpinBox* sample_count_;
  QPushButton* watch_button_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_ANNEALING_VIEW_H_
