#include "gui/qubo_dialog.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "gui/inspector.h"
#include "gui/math_text.h"
#include "gui/state_view.h"
#include "simulator_backend/annealing.h"

namespace neqsim::gui {

namespace {

constexpr int kLargestQubo = 20;
// The brute-force check visits 2^n assignments.
constexpr int kLargestChecked = 16;

QString Number(double value) { return QString::number(value, 'g', 12); }

// f(x) as LaTeX, a few terms to a line.
// A coefficient in front of a variable: 1 and −1 as "" and "-".
QString Coefficient(double value) {
  if (value == 1.0) return QString();
  if (value == -1.0) return QStringLiteral("-");
  return LatexNumber(value) + QStringLiteral("\\,");
}

QStringList ObjectiveLatex(const std::vector<std::vector<double>>& matrix) {
  QStringList terms;
  const std::size_t size = matrix.size();
  for (std::size_t i = 0; i < size; ++i) {
    if (matrix[i][i] != 0.0) terms << QStringLiteral("%1x_{%2}").arg(Coefficient(matrix[i][i])).arg(i);
  }
  for (std::size_t i = 0; i < size; ++i) {
    for (std::size_t j = i + 1; j < size; ++j) {
      const double weight = matrix[i][j] + matrix[j][i];
      if (weight != 0.0) terms << QStringLiteral("%1x_{%2} x_{%3}").arg(Coefficient(weight)).arg(i).arg(j);
    }
  }
  if (terms.isEmpty()) terms << QStringLiteral("0");
  QStringList lines;
  constexpr int kTermsPerLine = 5;
  for (int start = 0; start < terms.size(); start += kTermsPerLine) {
    QString line = terms.mid(start, kTermsPerLine).join(QStringLiteral(" + "));
    line.replace(QStringLiteral("+ -"), QStringLiteral("- "));
    lines << (start == 0 ? QStringLiteral("f(x) = ") : QStringLiteral("\\quad ")) +
                 (start == 0 || line.startsWith('-') ? QString() : QStringLiteral("+ ")) + line;
  }
  return lines;
}

}  // namespace

QString QuboProgramText(const std::vector<std::vector<double>>& matrix, double time, int shots) {
  const quantum::IsingProblem problem = quantum::IsingProblem::FromQubo(matrix);
  QString text = QStringLiteral("neqsim 1\n");
  text += QStringLiteral(
      "# Generated from a QUBO: minimize f(x) = xᵀQx over x ∈ {0,1}^%1, with\n"
      "#   Q = ")
              .arg(matrix.size());
  for (std::size_t i = 0; i < matrix.size(); ++i) {
    QStringList row;
    for (double value : matrix[i]) row << Number(value);
    text += (i == 0 ? QStringLiteral("[") : QStringLiteral("#        ")) + QStringLiteral("[") +
            row.join(QStringLiteral(", ")) + QStringLiteral("]") +
            (i + 1 == matrix.size() ? QStringLiteral("]\n") : QStringLiteral(",\n"));
  }
  text += QStringLiteral(
      "# Substituting x_i = (1 - z_i) / 2 (z_i = +1 is qubit |0>, x_i = 0) turns f\n"
      "# into the Ising problem below: H_P = Σ J_ij Z_i Z_j + Σ h_i Z_i + c equals\n"
      "# f(x) for every x, so its ground state is the QUBO's minimum, and a\n"
      "# measured bit string reads directly as x.\n"
      "problem ising {\n");
  for (int spin = 0; spin < problem.number_of_spins(); ++spin) {
    const double field = problem.fields()[static_cast<std::size_t>(spin)];
    if (field != 0.0) text += QStringLiteral("  field %1, %2\n").arg(spin).arg(Number(field));
  }
  for (const quantum::Coupling& coupling : problem.couplings()) {
    text += QStringLiteral("  coupling %1, %2, %3\n")
                .arg(coupling.first)
                .arg(coupling.second)
                .arg(Number(coupling.strength));
  }
  if (problem.offset() != 0.0) text += QStringLiteral("  offset %1\n").arg(Number(problem.offset()));
  text += QStringLiteral("}\n\n");
  text += QStringLiteral("anneal { time = %1 }      # longer anneals find the minimum more often\n")
              .arg(Number(time));
  text += QStringLiteral("measure q shots %1\n").arg(shots);
  text += QStringLiteral("run { seed = 1 }\n");
  return text;
}

QuboDialog::QuboDialog(QWidget* parent) : QDialog(parent) {
  setWindowTitle(QStringLiteral("New program from a QUBO"));
  resize(1080, 700);
  auto* layout = new QVBoxLayout(this);
  auto* intro = new QLabel(
      QStringLiteral("Type the matrix <b>Q</b> of a QUBO, <i>minimize xᵀQx over bits x</i>. "
                     "The diagonal holds the linear terms; Q<sub>ij</sub> and Q<sub>ji</sub> "
                     "together are the weight of x<sub>i</sub>x<sub>j</sub>. The right side "
                     "shows the Ising problem and Hamiltonian it becomes, and checks that "
                     "both have the same minimum."),
      this);
  intro->setWordWrap(true);
  layout->addWidget(intro);

  auto* splitter = new QSplitter(Qt::Horizontal, this);

  splitter->setChildrenCollapsible(false);  // Panes shrink to a minimum, never vanish.
  auto* left = new QWidget(splitter);
  auto* left_layout = new QVBoxLayout(left);
  left_layout->setContentsMargins(0, 0, 0, 0);
  auto* size_row = new QHBoxLayout;
  size_row->addWidget(new QLabel(QStringLiteral("Variables"), left));
  size_ = new QSpinBox(left);
  size_->setRange(1, kLargestQubo);
  size_->setValue(3);
  size_row->addWidget(size_);
  size_row->addStretch(1);
  auto* paste = new QPushButton(QStringLiteral("Paste matrix"), left);
  paste->setToolTip(QStringLiteral(
      "Rows on separate lines, numbers separated by spaces, commas or tabs (as copied from a "
      "spreadsheet)."));
  size_row->addWidget(paste);
  left_layout->addLayout(size_row);
  table_ = new QTableWidget(left);
  table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  left_layout->addWidget(table_, 1);
  auto* settings = new QFormLayout;
  time_ = new QDoubleSpinBox(left);
  time_->setRange(0.1, 10000.0);
  time_->setValue(10.0);
  time_->setToolTip(QStringLiteral("The anneal time T; see anneal(5)."));
  settings->addRow(QStringLiteral("Anneal time T"), time_);
  shots_ = new QSpinBox(left);
  shots_->setRange(1, 1000000);
  shots_->setValue(1000);
  settings->addRow(QStringLiteral("Shots"), shots_);
  left_layout->addLayout(settings);
  preview_ = new QTextBrowser(splitter);
  splitter->addWidget(left);
  splitter->addWidget(preview_);
  splitter->setSizes({420, 660});
  layout->addWidget(splitter, 1);

  status_ = new QLabel(this);
  layout->addWidget(status_);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
  create_ = buttons->addButton(QStringLiteral("Create program"), QDialogButtonBox::AcceptRole);
  create_->setDefault(true);
  layout->addWidget(buttons);

  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(size_, &QSpinBox::valueChanged, this, &QuboDialog::SetSize);
  connect(paste, &QPushButton::clicked, this, &QuboDialog::PasteMatrix);
  connect(table_, &QTableWidget::cellChanged, this, [this] {
    if (!updating_) UpdatePreview();
  });

  SetSize(3);
  // A small example to start from: pick exactly one of three items, the
  // cheapest (x = 010 is the minimum).
  const double example[3][3] = {{-1, 2, 2}, {0, -2, 2}, {0, 0, -1}};
  updating_ = true;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) table_->item(i, j)->setText(Number(example[i][j]));
  }
  updating_ = false;
  UpdatePreview();
}

void QuboDialog::SetSize(int size) {
  updating_ = true;
  const int old_size = table_->rowCount();
  table_->setRowCount(size);
  table_->setColumnCount(size);
  QStringList labels;
  for (int i = 0; i < size; ++i) labels << QStringLiteral("x%1").arg(i);
  table_->setHorizontalHeaderLabels(labels);
  table_->setVerticalHeaderLabels(labels);
  for (int i = 0; i < size; ++i) {
    for (int j = 0; j < size; ++j) {
      if (i < old_size && j < old_size && table_->item(i, j)) continue;
      auto* item = new QTableWidgetItem(QStringLiteral("0"));
      item->setTextAlignment(Qt::AlignCenter);
      if (i == j) item->setBackground(QColor(238, 244, 255));
      item->setToolTip(i == j ? QStringLiteral("Q%1%1: the linear term of x%1").arg(i)
                              : QStringLiteral("Q%1%2: with Q%2%1, the weight of x%3·x%4")
                                    .arg(i).arg(j).arg(std::min(i, j)).arg(std::max(i, j)));
      table_->setItem(i, j, item);
    }
  }
  updating_ = false;
  if (size_->value() != size) size_->setValue(size);
  UpdatePreview();
}

void QuboDialog::PasteMatrix() {
  const QStringList lines =
      QApplication::clipboard()->text().split(QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts);
  std::vector<QStringList> rows;
  for (const QString& line : lines) {
    QString cleaned = line;
    cleaned.remove(QRegularExpression(QStringLiteral("[\\[\\]]")));
    const QStringList cells =
        cleaned.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
    if (!cells.isEmpty()) rows.push_back(cells);
  }
  if (rows.empty()) {
    status_->setText(QStringLiteral("The clipboard holds no numbers."));
    return;
  }
  const int size = static_cast<int>(rows.size());
  for (const QStringList& row : rows) {
    if (row.size() != size) {
      status_->setText(QStringLiteral("<span style='color:#c62828'>The pasted matrix is not square: "
                                      "%1 rows, but a row has %2 entries.</span>")
                           .arg(size)
                           .arg(row.size()));
      return;
    }
  }
  if (size > kLargestQubo) {
    status_->setText(QStringLiteral("At most %1 variables.").arg(kLargestQubo));
    return;
  }
  SetSize(size);
  updating_ = true;
  for (int i = 0; i < size; ++i) {
    for (int j = 0; j < size; ++j) table_->item(i, j)->setText(rows[static_cast<std::size_t>(i)][j]);
  }
  updating_ = false;
  UpdatePreview();
}

std::optional<std::vector<std::vector<double>>> QuboDialog::Matrix() {
  const int size = table_->rowCount();
  std::vector<std::vector<double>> matrix(static_cast<std::size_t>(size),
                                          std::vector<double>(static_cast<std::size_t>(size), 0.0));
  bool valid = true;
  updating_ = true;
  for (int i = 0; i < size; ++i) {
    for (int j = 0; j < size; ++j) {
      QTableWidgetItem* item = table_->item(i, j);
      bool ok = false;
      const QString text = item->text().trimmed();
      const double value = text.isEmpty() ? 0.0 : text.toDouble(&ok);
      ok = ok || text.isEmpty();
      if (!ok || !std::isfinite(value)) {
        valid = false;
        item->setForeground(QColor(198, 40, 40));
      } else {
        item->setForeground(QPalette().color(QPalette::Text));
        matrix[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = value;
      }
    }
  }
  updating_ = false;
  if (!valid) return std::nullopt;
  return matrix;
}

void QuboDialog::UpdatePreview() {
  const auto matrix = Matrix();
  create_->setEnabled(matrix.has_value());
  if (!matrix) {
    status_->setText(QStringLiteral("<span style='color:#c62828'>Every entry must be a number "
                                    "(the red ones are not).</span>"));
    return;
  }
  QTextDocument* document = preview_->document();
  const quantum::IsingProblem problem = quantum::IsingProblem::FromQubo(*matrix);
  // Each section: the standard form, how its coefficients are defined,
  // then the numbers for this Q.
  auto math = [&](const QString& latex) { return MathImageHtml(document, latex); };
  auto indented = [](const QString& html) {
    return QStringLiteral("<p style='margin-left:12px'>%1</p>").arg(html);
  };
  QString html = QStringLiteral("<h3>1. The QUBO</h3><p>Minimize, over x<sub>i</sub> ∈ {0, 1}:</p>");
  html += indented(math(QStringLiteral(
      "f(x) = x^T Q x = \\sum_i Q_{ii}\\, x_i + \\sum_{i<j} W_{ij}\\, x_i x_j, \\qquad W_{ij} = Q_{ij} + Q_{ji}")));
  html += QStringLiteral("<p>using x<sub>i</sub>² = x<sub>i</sub>. For this Q:</p>");
  for (const QString& line : ObjectiveLatex(*matrix)) html += indented(math(line));

  html += QStringLiteral("<h3>2. From bits to spins</h3>");
  html += indented(math(QStringLiteral("x_i = \\frac{1 - z_i}{2}, \\qquad z_i \\in \\{+1, -1\\}")));
  html += QStringLiteral(
      "<p>A one-to-one map: z<sub>i</sub> = +1 (qubit |0⟩) is x<sub>i</sub> = 0 and "
      "z<sub>i</sub> = −1 (qubit |1⟩) is x<sub>i</sub> = 1, so a measured bit string reads "
      "directly as x. Each term becomes</p>");
  html += indented(math(QStringLiteral("Q_{ii}\\, x_i = \\frac{Q_{ii}}{2} - \\frac{Q_{ii}}{2}\\, z_i")));
  html += indented(math(QStringLiteral(
      "W_{ij}\\, x_i x_j = \\frac{W_{ij}}{4}\\left(1 - z_i - z_j + z_i z_j\\right)")));

  html += QStringLiteral("<h3>3. The problem Hamiltonian</h3><p>Collecting the terms gives the standard Ising form</p>");
  html += indented(math(QStringLiteral(
      "H_P = \\sum_{i<j} J_{ij}\\, Z_i Z_j + \\sum_i h_i\\, Z_i + c")));
  html += QStringLiteral("<p>with</p>");
  html += indented(math(QStringLiteral(
      "J_{ij} = \\frac{W_{ij}}{4}, \\qquad h_i = -\\frac{Q_{ii}}{2} - \\sum_{j \\neq i} \\frac{W_{ij}}{4}, "
      "\\qquad c = \\sum_i \\frac{Q_{ii}}{2} + \\sum_{i<j} \\frac{W_{ij}}{4}")));
  html += QStringLiteral("<p>For this Q:</p>");
  html += indented(math(Inspector::HamiltonianLatex(problem, 6)));
  // The coefficients, side by side: fields, couplings, constant.
  html += QStringLiteral("<table cellspacing='0' cellpadding='0'><tr><td valign='top' style='padding-right:28px'>"
                         "<table cellpadding='3'><tr><th align='left'>i</th><th align='right'>h<sub>i</sub></th></tr>");
  for (int spin = 0; spin < problem.number_of_spins(); ++spin) {
    html += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
                .arg(spin)
                .arg(Number(problem.fields()[static_cast<std::size_t>(spin)]));
  }
  html += QStringLiteral("</table></td><td valign='top'><table cellpadding='3'><tr><th align='left'>i, j</th>"
                         "<th align='right'>J<sub>ij</sub></th></tr>");
  for (const quantum::Coupling& coupling : problem.couplings()) {
    html += QStringLiteral("<tr><td>%1, %2</td><td align='right'>%3</td></tr>")
                .arg(coupling.first)
                .arg(coupling.second)
                .arg(Number(coupling.strength));
  }
  if (problem.couplings().empty()) html += QStringLiteral("<tr><td colspan='2' style='color:#777'>none</td></tr>");
  html += QStringLiteral("</table></td></tr></table>");
  html += indented(math(QStringLiteral("c = ") + LatexNumber(problem.offset())));

  // The check: the same minimum, at the same bit string.
  const int size = static_cast<int>(matrix->size());
  if (size <= kLargestChecked) {
    double best = std::numeric_limits<double>::infinity();
    std::size_t best_index = 0;
    double largest_difference = 0.0;
    for (std::size_t index = 0; index < (std::size_t{1} << size); ++index) {
      double cost = 0.0;
      for (int i = 0; i < size; ++i) {
        const bool xi = (index >> (size - 1 - i)) & 1U;
        if (!xi) continue;
        for (int j = 0; j < size; ++j) {
          const bool xj = (index >> (size - 1 - j)) & 1U;
          if (xj) cost += (*matrix)[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)];
        }
      }
      largest_difference = std::max(largest_difference, std::abs(cost - problem.Energy(index)));
      if (cost < best - 1e-12) {
        best = cost;
        best_index = index;
      }
    }
    const auto ground = problem.FindGroundStates();
    const bool agree = largest_difference < 1e-9 && std::abs(ground.energy - best) < 1e-9;
    html += QStringLiteral(
                "<h3>4. Check</h3><p>Minimum of f: <b>%1</b> at x = <b>%2</b>. Ground energy of "
                "H<sub>P</sub>: <b>%3</b>, at |%4⟩. Over all %5 assignments, f(x) and the energy "
                "differ by at most %6.</p><p style='color:%7'>%8</p>")
                .arg(Number(best), StateView::BasisLabel(best_index, size), Number(ground.energy),
                     StateView::BasisLabel(ground.states.empty() ? 0 : ground.states.front(), size))
                .arg(std::size_t{1} << size)
                .arg(largest_difference, 0, 'g', 2)
                .arg(agree ? QStringLiteral("#1a7f37") : QStringLiteral("#c62828"),
                     agree ? QStringLiteral("✔ The Ising problem is the QUBO, term for term.")
                           : QStringLiteral("✘ They differ: please report this."));
  } else {
    html += QStringLiteral("<h3>4. Check</h3><p>Not checked above %1 variables (2ⁿ assignments).</p>")
                .arg(kLargestChecked);
  }
  preview_->setHtml(html);
  status_->setText(QStringLiteral("%1 variables become %1 qubits. <i>Create program</i> opens it "
                                  "in the editor, where everything can be changed.")
                       .arg(size));
}

QString QuboDialog::ProgramText() {
  const auto matrix = Matrix();
  return matrix ? QuboProgramText(*matrix, time_->value(), shots_->value()) : QString();
}

}  // namespace neqsim::gui
