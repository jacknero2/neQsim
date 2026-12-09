// A small plotting widget for publication figures. The same drawing code
// renders to the screen and to PDF, SVG and PNG files, and every export
// carries its data: a CSV file with the exact plotted numbers next to each
// figure, and pgfplots LaTeX that re-plots from the numbers themselves.
//
// Correctness rules: no data point is ever dropped silently. Points that
// cannot be drawn (not finite, or not positive on a logarithmic axis) are
// counted and the count is printed on the figure. Error bars are drawn
// whenever a series has them.
#ifndef NEQSIM_GUI_PLOT_WIDGET_H_
#define NEQSIM_GUI_PLOT_WIDGET_H_

#include <utility>
#include <vector>

#include <QColor>
#include <QRectF>
#include <QString>
#include <QWidget>

class QPainter;

namespace neqsim::gui {

struct PlotSeries {
  enum class Style { kLine, kPoints, kLineAndPoints, kBars };

  QString name;
  std::vector<double> x;
  std::vector<double> y;
  // Optional error bars: the lower and upper ends (absolute values, not
  // offsets), one per point; empty for none.
  std::vector<double> low;
  std::vector<double> high;
  Style style = Style::kLineAndPoints;
  QColor color;  // Invalid: the next colour of the palette.
  bool dashed = false;
};

struct PlotData {
  QString title;
  QString x_label;
  QString y_label;
  std::vector<PlotSeries> series;
  bool logarithmic_x = false;
  bool logarithmic_y = false;
  // Fixed y range, used when low < high (e.g. probabilities in [0, 1]).
  double y_minimum = 0.0;
  double y_maximum = 0.0;
  // Fixed x range, used when low < high (e.g. s in [0, 1]), so a plot with
  // one point so far does not stretch around it.
  double x_minimum = 0.0;
  double x_maximum = 0.0;
  // Labels for integer x positions (bar charts of basis states).
  std::vector<QString> category_labels;
  // Vertical marker lines at x, with a label.
  std::vector<std::pair<double, QString>> markers;
  // Where the numbers came from (experiment, commit, seeds); written into
  // exported files.
  QString provenance;
};

// Asks for a file and saves `widget` as it looks: PNG (at three times
// the screen resolution), SVG or PDF, from the extension. For pictures
// that are not plots: the problem graph, the schedule, Bloch spheres.
void ExportWidgetPicture(QWidget* widget, const QString& suggested_name);

// Colour-blind-safe palette (Okabe and Ito), in order of use.
QColor PaletteColor(int index);

class PlotWidget : public QWidget {
  Q_OBJECT

 public:
  explicit PlotWidget(QWidget* parent = nullptr);

  void SetData(PlotData data);
  const PlotData& data() const { return data_; }
  void Clear();

  // Draws `data` into `area`. Used for the screen and for every export.
  static void Render(const PlotData& data, QPainter& painter,
                     const QRectF& area);

  // Writes the plot to `path`; the format follows the extension: .pdf,
  // .svg, .png, .tex (pgfplots) or .csv. Figures also get a .csv with the
  // same data next to them. Returns false and fills `error` on failure.
  static bool ExportFile(const PlotData& data, const QString& path,
                         QString* error);

  // The plotted numbers as CSV, at full precision, with the provenance
  // as comment lines.
  static QString DataCsv(const PlotData& data);

  // pgfplots source that plots the same numbers.
  static QString PgfplotsSource(const PlotData& data);

 public Q_SLOTS:
  // Asks for a file name and exports.
  void ExportWithDialog();

 protected:
  void paintEvent(QPaintEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;

 private:
  PlotData data_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_PLOT_WIDGET_H_
