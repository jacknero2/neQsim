#include "gui/results_view.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>

#include <QCheckBox>
#include <QAbstractItemView>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>

#include "app/analysis.h"
#include "app/platform.h"
#include "app/run_record.h"
#include "gui/plot_widget.h"
#include "gui/table_sorting.h"
#include "gui/state_view.h"

namespace neqsim::gui {

namespace {

constexpr char kPointIndex[] = "point";

QTableWidgetItem* Cell(const QString& text) {
  auto* item = new SortableItem(text);
  item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
  return item;
}

QString Value(double value) {
  if (std::isinf(value)) return value > 0 ? QStringLiteral("∞") : QStringLiteral("−∞");
  if (std::isnan(value)) return QStringLiteral("—");
  return QString::number(value, 'g', 8);
}

std::optional<double> SweepValue(const SweepPoint& point, const std::string& name) {
  for (const auto& [variable, value] : point) {
    if (variable == name) return value;
  }
  return std::nullopt;
}

std::optional<double> MetricValue(const PointResult& point, const std::string& name) {
  for (const auto& [metric, value] : point.metrics) {
    if (metric == name) return value;
  }
  return std::nullopt;
}

}  // namespace

QString MetricTooltip(const std::string& metric) {
  for (const auto& [name, description] : MetricDescriptions()) {
    if (name == metric) return QString::fromStdString(description);
  }
  return QString();
}

ResultsView::ResultsView(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);

  auto* header = new QHBoxLayout;
  summary_ = new QLabel(QStringLiteral("No results yet: run the program (F5)."), this);
  summary_->setTextFormat(Qt::RichText);
  summary_->setWordWrap(true);
  connect(summary_, &QLabel::linkActivated, this,
          [this](const QString& link) { Q_EMIT OpenRecordRequested(link); });
  header->addWidget(summary_, 1);
  auto* export_button = new QPushButton(QStringLiteral("Export CSV…"), this);
  connect(export_button, &QPushButton::clicked, this, &ResultsView::ExportCsv);
  header->addWidget(export_button);
  layout->addLayout(header);

  auto* splitter = new QSplitter(Qt::Vertical, this);

  splitter->setChildrenCollapsible(false);  // Panes shrink to a minimum, never vanish.
  layout->addWidget(splitter, 1);

  table_ = new QTableWidget(this);
  table_->setObjectName(QStringLiteral("results"));
  table_->setAlternatingRowColors(true);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->verticalHeader()->setVisible(false);
  MakeSortable(table_);
  // Rows may be sorted: each row's first cell knows its sweep point.
  connect(table_, &QTableWidget::currentCellChanged, this, [this](int row, int, int, int) {
    if (row >= 0 && table_->item(row, 0)) ShowPoint(table_->item(row, 0)->data(kRowDataRole).toInt());
  });
  splitter->addWidget(table_);

  auto* tabs = new QTabWidget(this);
  tabs_ = tabs;
  splitter->addWidget(tabs);
  splitter->setStretchFactor(0, 2);
  splitter->setStretchFactor(1, 3);

  // Plot of a metric against a sweep variable.
  auto* plot_page = new QWidget(this);
  plot_page_ = plot_page;
  auto* plot_layout = new QVBoxLayout(plot_page);
  plot_layout->setContentsMargins(0, 0, 0, 0);
  auto* choices = new QHBoxLayout;
  x_choice_ = new QComboBox(plot_page);
  y_choice_ = new QComboBox(plot_page);
  group_choice_ = new QComboBox(plot_page);
  logarithmic_ = new QCheckBox(QStringLiteral("log y"), plot_page);
  // Two rows, so the controls never force the window wider.
  choices->addWidget(new QLabel(QStringLiteral("Plot"), plot_page));
  choices->addWidget(y_choice_);
  choices->addWidget(new QLabel(QStringLiteral("against"), plot_page));
  choices->addWidget(x_choice_);
  auto* more_choices = new QHBoxLayout;
  more_choices->addWidget(new QLabel(QStringLiteral("One line per"), plot_page));
  more_choices->addWidget(group_choice_);
  more_choices->addWidget(logarithmic_);
  auto* export_plot = new QPushButton(QStringLiteral("Export plot…"), plot_page);
  more_choices->addWidget(export_plot);
  plot_layout->addLayout(choices);
  plot_layout->addLayout(more_choices);
  plot_ = new PlotWidget(plot_page);
  plot_layout->addWidget(plot_, 1);
  connect(export_plot, &QPushButton::clicked, plot_, &PlotWidget::ExportWithDialog);
  for (QComboBox* box : {x_choice_, y_choice_, group_choice_}) {
    // Room for a typical metric name, growing with the space available;
    // sized to the longest name, the row would force the whole window
    // wider and crush the side panels. The open list shows full names.
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->setMinimumContentsLength(12);
    box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    box->view()->setMinimumWidth(240);
    connect(box, &QComboBox::currentIndexChanged, this, &ResultsView::UpdatePlot);
  }
  connect(logarithmic_, &QCheckBox::toggled, this, &ResultsView::UpdatePlot);
  tabs->addTab(plot_page, QStringLiteral("Plot"));

  counts_ = new PlotWidget(this);
  tabs->addTab(counts_, QStringLiteral("Counts"));

  measurements_ = new QTableWidget(0, 4, this);
  measurements_->setObjectName(QStringLiteral("measurements"));
  measurements_->setHorizontalHeaderLabels({QStringLiteral("Label"), QStringLiteral("Qubits"),
                                            QStringLiteral("Outcome"),
                                            QStringLiteral("Probability of outcome")});
  measurements_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  measurements_->verticalHeader()->setVisible(false);
  MakeSortable(measurements_);
  tabs->addTab(measurements_, QStringLiteral("Measurements"));

  diagnostics_ = new QTextBrowser(this);
  tabs->addTab(diagnostics_, QStringLiteral("Diagnostics"));
}

void ResultsView::SetResults(std::shared_ptr<const ExperimentResults> results,
                             const QString& provenance, const QString& record_directory) {
  results_ = std::move(results);
  provenance_ = provenance;
  record_directory_ = record_directory;
  if (!results_) return;

  ++run_number_;
  QString summary = QStringLiteral("<b>Run %1</b>, finished %2 — <b>%3 sweep point%4</b> in %5")
                        .arg(run_number_)
                        .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")))
                        .arg(results_->points.size())
                        .arg(results_->points.size() == 1 ? "" : "s")
                        .arg(QString::fromStdString(FormatSeconds(results_->total_seconds)));
  if (results_->cancelled) {
    summary += QStringLiteral(" — <span style='color:#c62828'>stopped early; only the "
                              "finished points are shown</span>");
  }
  if (!record_directory_.isEmpty()) {
    summary += QStringLiteral(" — saved to <a href='%1'>%2</a>")
                   .arg(record_directory_.toHtmlEscaped(),
                        QFileInfo(record_directory_).fileName().toHtmlEscaped());
  } else {
    summary += QStringLiteral(" — <span style='color:#777'>not saved (save the file to "
                              "keep a record of each run)</span>");
  }
  for (const Diagnostic& warning : results_->warnings) {
    summary += QStringLiteral("<br><span style='color:#b26a00'>Warning: %1</span>")
                   .arg(QString::fromStdString(warning.message).toHtmlEscaped());
  }
  summary_->setText(summary);
  // A brief highlight, so a run that reproduces the last numbers exactly
  // still visibly happened.
  summary_->setStyleSheet(QStringLiteral("background: #fff1b8; border-radius: 3px;"));
  QTimer::singleShot(900, summary_, [label = summary_] { label->setStyleSheet(QString()); });
  FillTable();
  FillChoices();
  UpdatePlot();
  if (!results_->points.empty()) {
    // The last point, wherever sorting put its row.
    const int last = static_cast<int>(results_->points.size()) - 1;
    for (int row = 0; row < table_->rowCount(); ++row) {
      if (table_->item(row, 0)->data(kRowDataRole).toInt() == last) table_->setCurrentCell(row, 0);
    }
    ShowPoint(last);
  }
  // Only the pages that have something to show can be opened: a plot of
  // one point says nothing, and a run without shots has no counts.
  bool sampled = false;
  for (const PointResult& point : results_->points) sampled = sampled || point.shots > 0;
  const bool sweep = results_->points.size() > 1;
  const bool measured = measurements_->rowCount() > 0;
  auto enable = [this](QWidget* page, bool on, const QString& why) {
    const int index = tabs_->indexOf(page);
    tabs_->setTabEnabled(index, on);
    tabs_->setTabToolTip(index, on ? QString() : why);
  };
  enable(plot_page_, sweep,
         QStringLiteral("One sweep point: nothing to plot against. Add a sweep, such as "
                        "sweep theta in [0:0.25:3.14], to plot a metric against it."));
  enable(counts_, sampled,
         QStringLiteral("No sampled measurement: add measure q shots 1000 to count outcomes."));
  enable(measurements_, measured,
         QStringLiteral("No measure, expect or observe statements in the program."));
  tabs_->setCurrentWidget(sweep ? plot_page_ : sampled ? counts_ : measured
                                                ? static_cast<QWidget*>(measurements_)
                                                : static_cast<QWidget*>(diagnostics_));
}

void ResultsView::ShowPage(const QString& name) {
  for (int i = 0; i < tabs_->count(); ++i) {
    if (tabs_->tabText(i) == name) tabs_->setCurrentIndex(i);
  }
}

void ResultsView::FillTable() {
  table_->clear();
  if (!results_ || results_->points.empty()) {
    table_->setRowCount(0);
    table_->setColumnCount(0);
    return;
  }
  const PointResult& first = results_->points.front();
  // Sweep variables, then the program's own metrics, then the run's
  // diagnostics (norm drift, time, seed), greyed: what was asked for comes
  // first.
  auto diagnostic = [](const std::string& name) { return name == "norm_drift" || name == "seconds"; };
  std::vector<std::size_t> metric_order;
  for (int pass = 0; pass < 2; ++pass) {
    for (std::size_t i = 0; i < first.metrics.size(); ++i) {
      if (diagnostic(first.metrics[i].first) == (pass == 1)) metric_order.push_back(i);
    }
  }
  QStringList headers;
  for (const auto& [name, value] : first.point) headers << QString::fromStdString(name);
  for (std::size_t i : metric_order) headers << QString::fromStdString(first.metrics[i].first);
  headers << QStringLiteral("seed");
  table_->setColumnCount(static_cast<int>(headers.size()));
  table_->setHorizontalHeaderLabels(headers);
  const int sweep_columns = static_cast<int>(first.point.size());
  for (std::size_t k = 0; k < metric_order.size(); ++k) {
    table_->horizontalHeaderItem(sweep_columns + static_cast<int>(k))
        ->setToolTip(MetricTooltip(first.metrics[metric_order[k]].first));
  }
  table_->horizontalHeaderItem(static_cast<int>(headers.size()) - 1)
      ->setToolTip(QStringLiteral("The random seed of this point: rerunning with it gives the "
                                  "same samples."));
  const QColor faint(120, 120, 120);
  table_->setRowCount(static_cast<int>(results_->points.size()));
  for (std::size_t row = 0; row < results_->points.size(); ++row) {
    const PointResult& point = results_->points[row];
    int column = 0;
    const int r = static_cast<int>(row);
    for (const auto& entry : point.point) table_->setItem(r, column++, Cell(Value(entry.second)));
    for (std::size_t i : metric_order) {
      const auto& entry = point.metrics[i];
      QTableWidgetItem* item = Cell(Value(entry.second));
      if (diagnostic(entry.first)) item->setForeground(faint);
      if (entry.first == "norm_drift" && entry.second > 1e-10) {
        item->setForeground(QColor(198, 40, 40));
        item->setToolTip(QStringLiteral("The norm drifted by more than 1e-10: rounding is "
                                        "accumulating. Check the result with the convergence check."));
      }
      table_->setItem(r, column++, item);
    }
    QTableWidgetItem* seed = Cell(QString::number(point.diagnostics.seed));
    seed->setForeground(faint);
    table_->setItem(r, column++, seed);
  }
  for (int row = 0; row < table_->rowCount(); ++row) {
    table_->item(row, 0)->setData(kRowDataRole, row);  // The sweep point.
  }
  Resort(table_);
  table_->resizeColumnsToContents();
  // No taller than its rows need: a run of one point is one row, and the
  // plots below get the rest of the space.
  int height = table_->horizontalHeader()->height() + 2 * table_->frameWidth() + 2;
  for (int row = 0; row < table_->rowCount(); ++row) height += table_->rowHeight(row);
  if (table_->horizontalScrollBar()->isVisible() ||
      table_->horizontalHeader()->length() > table_->viewport()->width()) {
    height += table_->horizontalScrollBar()->sizeHint().height();
  }
  table_->setMaximumHeight(std::max(height, 60));
}

void ResultsView::FillChoices() {
  for (QComboBox* box : {x_choice_, y_choice_, group_choice_}) {
    box->blockSignals(true);
    box->clear();
  }
  if (results_ && !results_->points.empty()) {
    const PointResult& first = results_->points.front();
    for (const auto& [name, value] : first.point) {
      x_choice_->addItem(QString::fromStdString(name));
      group_choice_->addItem(QString::fromStdString(name));
    }
    x_choice_->addItem(QString::fromUtf8(kPointIndex));
    group_choice_->insertItem(0, QStringLiteral("(none)"));
    group_choice_->setCurrentIndex(0);
    for (const auto& [name, value] : first.metrics) {
      y_choice_->addItem(QString::fromStdString(name));
      y_choice_->setItemData(y_choice_->count() - 1, MetricTooltip(name), Qt::ToolTipRole);
    }
    // Start with the success probability of an anneal, else the first
    // metric the program asked for (not the run's norm drift or time).
    int preferred = first.anneal ? y_choice_->findText(QStringLiteral("success_probability")) : -1;
    for (int i = 0; preferred < 0 && i < y_choice_->count(); ++i) {
      const QString name = y_choice_->itemText(i);
      if (name != QStringLiteral("norm_drift") && name != QStringLiteral("seconds")) preferred = i;
    }
    if (preferred >= 0) y_choice_->setCurrentIndex(preferred);
  }
  for (QComboBox* box : {x_choice_, y_choice_, group_choice_}) box->blockSignals(false);
}

void ResultsView::UpdatePlot() {
  PlotData plot_data;
  plot_data.provenance = provenance_;
  if (!results_ || results_->points.empty() || y_choice_->currentIndex() < 0) {
    plot_->SetData(plot_data);
    return;
  }
  const std::string x_name = x_choice_->currentText().toStdString();
  const std::string y_name = y_choice_->currentText().toStdString();
  const bool by_index = x_name == kPointIndex;
  const std::string group_name =
      group_choice_->currentIndex() <= 0 ? std::string() : group_choice_->currentText().toStdString();
  plot_data.x_label = QString::fromStdString(x_name);
  plot_data.y_label = QString::fromStdString(y_name);
  plot_data.logarithmic_y = logarithmic_->isChecked();
  if (y_name == "success_probability" || y_name == "approximation_ratio" ||
      y_name == "most_likely_probability") {
    plot_data.y_minimum = 0.0;
    plot_data.y_maximum = 1.0;
  }

  // With statistics over the instance variable: medians and 95% intervals
  // against the remaining sweep variable.
  bool used_statistics = false;
  if (!results_->statistics.empty()) {
    std::map<std::string, PlotSeries> series_by_group;
    std::vector<std::string> order;
    for (const StatisticsRow& row : results_->statistics) {
      if (row.metric != y_name) continue;
      const std::optional<double> x = SweepValue(row.group, x_name);
      if (!x) continue;
      std::string key;
      QString label = QStringLiteral("median, 95% interval");
      if (!group_name.empty() && group_name != x_name) {
        const std::optional<double> group = SweepValue(row.group, group_name);
        if (group) {
          key = std::to_string(*group);
          label = QStringLiteral("%1 = %2").arg(QString::fromStdString(group_name)).arg(*group);
        }
      }
      if (!series_by_group.count(key)) {
        order.push_back(key);
        series_by_group[key].name = label;
      }
      PlotSeries& series = series_by_group[key];
      series.x.push_back(*x);
      series.y.push_back(row.median);
      series.low.push_back(row.low);
      series.high.push_back(row.high);
    }
    for (const std::string& key : order) plot_data.series.push_back(series_by_group[key]);
    used_statistics = !plot_data.series.empty();
    if (used_statistics) {
      plot_data.title = QStringLiteral("Median of %1 over instances, with 95% bootstrap intervals")
                       .arg(QString::fromStdString(y_name));
    }
  }

  if (!used_statistics) {
    std::map<std::string, PlotSeries> series_by_group;
    std::vector<std::string> order;
    for (std::size_t index = 0; index < results_->points.size(); ++index) {
      const PointResult& point = results_->points[index];
      const std::optional<double> y = MetricValue(point, y_name);
      const std::optional<double> x =
          by_index ? std::optional<double>(static_cast<double>(index)) : SweepValue(point.point, x_name);
      if (!x || !y) continue;
      std::string key;
      QString label = QString::fromStdString(y_name);
      if (!group_name.empty() && group_name != x_name) {
        const std::optional<double> group = SweepValue(point.point, group_name);
        if (group) {
          key = std::to_string(*group);
          label = QStringLiteral("%1 = %2").arg(QString::fromStdString(group_name)).arg(*group);
        }
      }
      if (!series_by_group.count(key)) {
        order.push_back(key);
        series_by_group[key].name = label;
      }
      series_by_group[key].x.push_back(*x);
      series_by_group[key].y.push_back(*y);
    }
    for (const std::string& key : order) {
      PlotSeries& series = series_by_group[key];
      // Plot in order of x so lines do not double back.
      std::vector<std::size_t> permutation(series.x.size());
      for (std::size_t i = 0; i < permutation.size(); ++i) permutation[i] = i;
      std::sort(permutation.begin(), permutation.end(),
                [&](std::size_t a, std::size_t b) { return series.x[a] < series.x[b]; });
      PlotSeries sorted = series;
      for (std::size_t i = 0; i < permutation.size(); ++i) {
        sorted.x[i] = series.x[permutation[i]];
        sorted.y[i] = series.y[permutation[i]];
      }
      plot_data.series.push_back(sorted);
    }
  }
  plot_->SetData(plot_data);
}

void ResultsView::ShowPoint(int index) {
  if (!results_ || index < 0 || index >= static_cast<int>(results_->points.size())) return;
  const PointResult& point = results_->points[static_cast<std::size_t>(index)];

  QString point_text;
  for (const auto& [name, value] : point.point) {
    point_text += QStringLiteral("%1 = %2  ").arg(QString::fromStdString(name)).arg(value);
  }

  // Counts with 95% Wilson intervals, so a reader sees the sampling error.
  PlotData counts;
  counts.provenance = provenance_ + QStringLiteral("\nseed %1").arg(point.diagnostics.seed);
  counts.x_label = QStringLiteral("outcome");
  counts.y_label = QStringLiteral("frequency");
  counts.y_minimum = 0.0;
  counts.y_maximum = 1.0;
  if (point.shots > 0 && !point.counts.empty()) {
    const int width = static_cast<int>(point.measured_qubits.size());
    std::vector<std::pair<std::size_t, int>> sorted = point.counts;
    std::sort(sorted.begin(), sorted.end());
    const bool too_many = sorted.size() > 64;
    if (too_many) {
      std::sort(sorted.begin(), sorted.end(),
                [](const auto& a, const auto& b) { return a.second > b.second; });
      sorted.resize(64);
      std::sort(sorted.begin(), sorted.end());
    }
    PlotSeries bars;
    bars.name = QStringLiteral("frequency, 95% Wilson interval");
    bars.style = PlotSeries::Style::kBars;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
      const Interval interval = WilsonInterval(sorted[i].second, point.shots);
      bars.x.push_back(static_cast<double>(i));
      bars.y.push_back(interval.estimate);
      bars.low.push_back(interval.low);
      bars.high.push_back(interval.high);
      counts.category_labels.push_back(StateView::BasisLabel(sorted[i].first, width));
    }
    counts.series.push_back(bars);
    counts.title = QStringLiteral("%1 shots%2 %3")
                       .arg(point.shots)
                       .arg(too_many ? QStringLiteral(" (64 most frequent outcomes)") : QString())
                       .arg(point_text);
  } else {
    counts.title = QStringLiteral("No sampled measurement (add 'measure q shots 1000')");
  }
  counts_->SetData(counts);

  measurements_->setRowCount(0);
  int row = 0;
  for (const quantum::MeasurementResult& result : point.measurements) {
    measurements_->insertRow(row);
    QStringList qubits;
    for (int qubit : result.qubits) qubits << QString::number(qubit);
    QString outcome;
    if (result.type == quantum::MeasurementResult::Type::kComputationalBasis) {
      for (int bit : result.bits) outcome += QString::number(bit);
    } else {
      outcome = QString::number(result.value, 'g', 10);
    }
    measurements_->setItem(row, 0, Cell(QString::fromStdString(result.label)));
    measurements_->setItem(row, 1, Cell(qubits.join(", ")));
    measurements_->setItem(row, 2, Cell(outcome));
    measurements_->setItem(
        row, 3,
        Cell(result.type == quantum::MeasurementResult::Type::kExpectationValue
                 ? QStringLiteral("(not a collapse)")
                 : QString::number(result.probability, 'g', 8)));
    ++row;
  }
  for (const auto& [label, value] : point.expectations) {
    measurements_->insertRow(row);
    measurements_->setItem(row, 0, Cell(QStringLiteral("expect ") + QString::fromStdString(label)));
    measurements_->setItem(row, 2, Cell(QString::number(value, 'g', 12)));
    ++row;
  }
  for (const auto& [label, value] : point.observables) {
    measurements_->insertRow(row);
    measurements_->setItem(row, 0, Cell(QStringLiteral("observe ") + QString::fromStdString(label)));
    measurements_->setItem(row, 2, Cell(QString::number(value, 'g', 12)));
    ++row;
  }
  Resort(measurements_);

  const RunDiagnostics& diagnostics = point.diagnostics;
  QString blocks;
  for (const auto& [size, count] : diagnostics.block_sizes) {
    blocks += QStringLiteral("%1×%2-qubit  ").arg(count).arg(size);
  }
  QString html = QStringLiteral("<h3>Point %1 %2</h3><table cellpadding='2'>")
                     .arg(index + 1)
                     .arg(point_text.toHtmlEscaped());
  auto add = [&](const QString& name, const QString& value, bool bad = false) {
    html += QStringLiteral("<tr><td style='color:#555'>%1</td><td%3>%2</td></tr>")
                .arg(name, value, bad ? QStringLiteral(" style='color:#c62828'") : QString());
  };
  add(QStringLiteral("Qubits"), QString::number(diagnostics.qubits));
  add(QStringLiteral("Operations"), QString::number(diagnostics.operations));
  add(QStringLiteral("Compiled steps"), QString::number(diagnostics.compiled_steps));
  add(QStringLiteral("Fused blocks"), blocks);
  add(QStringLiteral("Norm drift | ‖ψ‖ − 1 |"), QString::number(diagnostics.norm_drift, 'e', 2),
      diagnostics.norm_drift > 1e-10);
  add(QStringLiteral("Kernels"), QStringLiteral("%1, %2 thread%3")
                                     .arg(QString::fromStdString(diagnostics.backend))
                                     .arg(diagnostics.threads)
                                     .arg(diagnostics.threads == 1 ? "" : "s"));
  add(QStringLiteral("Seed"), QString::number(diagnostics.seed));
  add(QStringLiteral("Build"), QString::fromStdString(FormatSeconds(diagnostics.build_seconds)));
  add(QStringLiteral("Compile"), QString::fromStdString(FormatSeconds(diagnostics.compile_seconds)));
  add(QStringLiteral("Simulate"), QString::fromStdString(FormatSeconds(diagnostics.simulate_seconds)));
  add(QStringLiteral("Analyse"), QString::fromStdString(FormatSeconds(diagnostics.analysis_seconds)));
  html += "</table>";
  if (point.anneal) {
    const AnnealMetrics& anneal = *point.anneal;
    html += QStringLiteral("<h4>Anneal</h4><table cellpadding='2'>");
    add(QStringLiteral("Anneal time T"), QString::number(anneal.anneal_time));
    add(QStringLiteral("Trotter steps"), QString::number(anneal.steps));
    add(QStringLiteral("Ground energy"), QString::number(anneal.result.ground_state_energy, 'g', 10));
    add(QStringLiteral("Optimal assignments"), QString::number(anneal.result.ground_states.size()));
    add(QStringLiteral("P(optimal)"), QString::number(anneal.result.ground_state_probability, 'g', 8));
    add(QStringLiteral("⟨H_P⟩"), QString::number(anneal.result.expected_energy, 'g', 10));
    add(QStringLiteral("Approximation ratio"), QString::number(anneal.approximation_ratio, 'g', 8));
    add(QStringLiteral("TTS99"), Value(anneal.tts99));
    add(QStringLiteral("Most likely"),
        QStringLiteral("|%1⟩, p = %2, E = %3")
            .arg(StateView::BasisLabel(anneal.result.most_likely_state, diagnostics.qubits))
            .arg(anneal.result.most_likely_probability, 0, 'g', 6)
            .arg(anneal.result.most_likely_energy, 0, 'g', 8));
    html += "</table>";
  }
  diagnostics_->setHtml(html);
}

void ResultsView::ExportCsv() {
  if (!results_) return;
  const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export results"),
                                                    QStringLiteral("results.csv"),
                                                    QStringLiteral("CSV (*.csv)"));
  if (path.isEmpty()) return;
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    QMessageBox::warning(this, QStringLiteral("Export failed"), file.errorString());
    return;
  }
  QString header;
  for (const QString& line : provenance_.split('\n', Qt::SkipEmptyParts)) {
    header += QStringLiteral("# ") + line + '\n';
  }
  file.write(header.toUtf8());
  file.write(QByteArray::fromStdString(ResultsCsv(*results_)));
}

}  // namespace neqsim::gui
