#include "gui/inspector.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <QResizeEvent>
#include <QTimer>
#include <QScrollBar>
#include <QUrl>

#include "gui/math_text.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/matrix.h"
#include "simulator_backend/observable.h"

namespace neqsim::gui {

namespace {

// Matrices up to this dimension are shown entry by entry.
constexpr std::size_t kLargestShownMatrix = 16;

QString Number(double value, int precision = 4) {
  if (std::abs(value) < 5e-13) return QStringLiteral("0");
  QString text = QString::number(value, 'g', precision);
  if (text.startsWith('-')) text.replace(0, 1, QChar(0x2212));
  return text;
}

QString MatrixHtml(const quantum::Matrix& matrix) {
  if (matrix.rows() > kLargestShownMatrix) {
    return QStringLiteral("<p><i>%1 × %1 matrix (too large to list)</i></p>")
        .arg(matrix.rows());
  }
  // Monospaced text, each column as wide as its widest entry, so the
  // columns line up exactly and stay compact (a lone 0.7071−0.7071i widens
  // only its own column).
  std::vector<QString> texts;
  std::vector<int> widest(matrix.columns(), 1);
  for (std::size_t row = 0; row < matrix.rows(); ++row) {
    for (std::size_t column = 0; column < matrix.columns(); ++column) {
      texts.push_back(FormatComplex(matrix(row, column)));
      widest[column] = std::max(widest[column], static_cast<int>(texts.back().size()));
    }
  }
  // Brackets drawn with text, so a matrix wider than the panel scrolls
  // sideways instead of being cut off.
  const std::size_t rows = matrix.rows();
  auto bracket = [rows](std::size_t row, bool left) {
    if (rows == 1) return QString(left ? QChar('[') : QChar(']'));
    if (row == 0) return QString(left ? QChar(0x23A1) : QChar(0x23A4));
    if (row + 1 == rows) return QString(left ? QChar(0x23A3) : QChar(0x23A6));
    return QString(left ? QChar(0x23A2) : QChar(0x23A5));
  };
  QString html = QStringLiteral("<p style='font-family:monospace; white-space:pre%1'>")
                     .arg(matrix.columns() > 4 ? QStringLiteral("; font-size:small") : QString());
  std::size_t index = 0;
  for (std::size_t row = 0; row < rows; ++row) {
    html += QStringLiteral("<span style='color:#555'>%1</span>").arg(bracket(row, true));
    for (std::size_t column = 0; column < matrix.columns(); ++column, ++index) {
      const QString& text = texts[index];
      const int gap = widest[column] - static_cast<int>(text.size()) + (column == 0 ? 1 : 2);
      const bool zero = std::abs(matrix(row, column)) < 5e-13;
      html += QString(gap, QChar(0x00A0)) +
              QStringLiteral("<span style='color:%1'>%2</span>")
                  .arg(zero ? "#bbb" : "#000", text.toHtmlEscaped());
    }
    html += QStringLiteral("&nbsp;<span style='color:#555'>%1</span>").arg(bracket(row, false));
    if (row + 1 < rows) html += QStringLiteral("<br>");
  }
  return html + "</p>";
}

// "−π/4" when `value` is a simple multiple of π, else empty.
QString PiMultiple(double value) {
  if (value == 0.0) return QString();
  for (int denominator = 1; denominator <= 16; ++denominator) {
    const double numerator = value / std::numbers::pi * denominator;
    const double rounded = std::round(numerator);
    if (rounded == 0.0 || std::abs(numerator - rounded) > 1e-9) continue;
    const long long whole = std::llabs(static_cast<long long>(rounded));
    QString text = value < 0 ? QString(QChar(0x2212)) : QString();
    text += (whole == 1 ? QString() : QString::number(whole)) + QStringLiteral("π");
    if (denominator > 1) text += QStringLiteral("/%1").arg(denominator);
    return text;
  }
  return QString();
}

// Terms of one kind grouped by coefficient, largest magnitude first:
// "0.5 (Z_0 Z_1 + Z_1 Z_2 + ...)", `terms_per_line` terms to a line.
QStringList GroupedTermLines(const std::vector<std::pair<double, QString>>& terms,
                             int terms_per_line) {
  const int kTermsPerLine = terms_per_line;
  std::vector<double> coefficients;
  for (const auto& [coefficient, text] : terms) {
    if (std::find(coefficients.begin(), coefficients.end(), coefficient) == coefficients.end()) {
      coefficients.push_back(coefficient);
    }
  }
  std::stable_sort(coefficients.begin(), coefficients.end(),
                   [](double a, double b) { return std::abs(a) > std::abs(b); });
  QStringList lines;
  for (double coefficient : coefficients) {
    QStringList group;
    for (const auto& [term_coefficient, text] : terms) {
      if (term_coefficient == coefficient) group << text;
    }
    const QString factor = coefficient == 1.0    ? QString()
                           : coefficient == -1.0 ? QStringLiteral("-")
                                                 : LatexNumber(coefficient) + QStringLiteral("\\,");
    const bool bracket = group.size() > 1 && !factor.isEmpty();
    for (int start = 0; start < group.size(); start += kTermsPerLine) {
      QString line = group.mid(start, kTermsPerLine).join(QStringLiteral(" + "));
      const bool first = start == 0;
      const bool last = start + kTermsPerLine >= group.size();
      if (first) line = factor + (bracket ? QStringLiteral("\\left(") : QString()) + line;
      else line = QStringLiteral("\\quad + ") + line;
      if (!last) line += QStringLiteral(" +");
      else if (bracket) line += QStringLiteral("\\right)");
      lines << line;
    }
  }
  return lines;
}

// Largest entry of |A - B|.
double MaximumDifference(const quantum::Matrix& left, const quantum::Matrix& right) {
  double largest = 0.0;
  for (std::size_t i = 0; i < left.entries().size(); ++i) {
    largest = std::max(largest, std::abs(left.entries()[i] - right.entries()[i]));
  }
  return largest;
}

QString Check(bool passed, const QString& text) {
  return QStringLiteral("<p><span style='color:%1'>%2</span> %3</p>")
      .arg(passed ? "#1a7f37" : "#c62828", passed ? "✔" : "✘", text);
}

QString LocationLink(SourceLocation location) {
  return QStringLiteral("<a href='goto:%1:%2'>line %1, column %2</a>")
      .arg(location.line)
      .arg(location.column);
}

}  // namespace

QString FormatComplex(std::complex<double> value, int precision) {
  const double real = std::abs(value.real()) < 5e-13 ? 0.0 : value.real();
  const double imaginary = std::abs(value.imag()) < 5e-13 ? 0.0 : value.imag();
  if (imaginary == 0.0) return Number(real, precision);
  const QString imaginary_part =
      (std::abs(imaginary) == 1.0 ? QString() : Number(std::abs(imaginary), precision)) + "i";
  if (real == 0.0) {
    return (imaginary < 0 ? QString(QChar(0x2212)) : QString()) + imaginary_part;
  }
  return Number(real, precision) + (imaginary < 0 ? QChar(0x2212) : QChar('+')) +
         imaginary_part;
}

QString Subscript(int number) {
  const QString digits = QString::number(number);
  QString result;
  for (const QChar digit : digits) {
    result += QChar(0x2080 + (digit.unicode() - '0'));
  }
  return result;
}

Inspector::Inspector(QWidget* parent) : QTextBrowser(parent) {
  setOpenLinks(false);
  connect(this, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
    const QStringList parts = url.toString().split(':');
    if (parts.size() == 3 && parts[0] == "goto") {
      Q_EMIT LocationClicked(SourceLocation{parts[1].toInt(), parts[2].toInt()});
    }
  });
}

void Inspector::SetExperiment(std::shared_ptr<const BuiltExperiment> built,
                              std::size_t sweep_points, bool seed_in_file) {
  built_ = std::move(built);
  sweep_points_ = sweep_points;
  seed_in_file_ = seed_in_file;
}

void Inspector::ShowOperation(int operation) {
  shown_operation_ = operation;
  rendered_width_ = viewport()->width();
  setHtml(operation < 0 ? SummaryHtml() : OperationHtml(operation));
}

void Inspector::resizeEvent(QResizeEvent* event) {
  QTextBrowser::resizeEvent(event);
  // Formulas and matrices are fitted to the width: draw them again for a
  // new one. Later, not here (drawing can itself add a scroll bar, which
  // resizes the view), and not for a change as small as a scroll bar.
  if (!built_ || std::abs(viewport()->width() - rendered_width_) <= 24 || redraw_pending_) return;
  redraw_pending_ = true;
  QTimer::singleShot(0, this, [this] {
    redraw_pending_ = false;
    const int scroll = verticalScrollBar()->value();
    ShowOperation(shown_operation_);
    verticalScrollBar()->setValue(scroll);
  });
}

QString Inspector::HamiltonianLatex(const quantum::IsingProblem& problem, int maximum_terms) {
  std::vector<std::pair<double, QString>> terms;
  for (const quantum::Coupling& coupling : problem.couplings()) {
    terms.emplace_back(coupling.strength,
                       QStringLiteral("Z_{%1} Z_{%2}").arg(coupling.first).arg(coupling.second));
  }
  for (int spin = 0; spin < problem.number_of_spins(); ++spin) {
    const double field = problem.fields()[static_cast<std::size_t>(spin)];
    if (field != 0.0) terms.emplace_back(field, QStringLiteral("Z_{%1}").arg(spin));
  }
  std::vector<double> coefficients;
  for (const auto& [coefficient, text] : terms) {
    if (std::find(coefficients.begin(), coefficients.end(), coefficient) == coefficients.end()) {
      coefficients.push_back(coefficient);
    }
  }
  QString latex = QStringLiteral("H_P = ");
  int shown = 0;
  bool first_group = true;
  for (double coefficient : coefficients) {
    QStringList group;
    for (const auto& [term_coefficient, text] : terms) {
      if (term_coefficient == coefficient) group << text;
    }
    if (shown >= maximum_terms) {
      latex += QStringLiteral(" + \\cdots");
      break;
    }
    const bool truncated = shown + group.size() > maximum_terms;
    group = group.mid(0, std::max(1, maximum_terms - shown));
    shown += static_cast<int>(group.size());
    QString inner = group.join(QStringLiteral(" + "));
    if (truncated) inner += QStringLiteral(" + \\cdots");
    const double magnitude = std::abs(coefficient);
    const QString sign = coefficient < 0 ? QStringLiteral(" - ") : (first_group ? QString() : QStringLiteral(" + "));
    const bool bracket = magnitude != 1.0 && (group.size() > 1 || truncated);
    latex += (first_group && coefficient < 0 ? QStringLiteral("-") : sign) +
             (magnitude == 1.0 ? QString() : LatexNumber(magnitude) + QStringLiteral("\\,")) +
             (bracket ? QStringLiteral("\\left(") + inner + QStringLiteral("\\right)") : inner);
    first_group = false;
    if (truncated) break;
  }
  if (problem.offset() != 0.0) {
    latex += (problem.offset() < 0 ? QStringLiteral(" - ") : (first_group ? QString() : QStringLiteral(" + "))) +
             LatexNumber(std::abs(problem.offset()));
  } else if (first_group) {
    latex += QStringLiteral("0");
  }
  return latex;
}

QString Inspector::HamiltonianText(const quantum::IsingProblem& problem,
                                   int maximum_terms) {
  QString text;
  int terms = 0;
  auto append = [&](double coefficient, const QString& operators) {
    if (coefficient == 0.0) return;
    if (terms == maximum_terms) {
      text += QStringLiteral(" + …");
    }
    ++terms;
    if (terms > maximum_terms) return;
    const bool negative = coefficient < 0;
    if (text.isEmpty()) {
      if (negative) text += QChar(0x2212);
    } else {
      text += negative ? QStringLiteral(" − ") : QStringLiteral(" + ");
    }
    const double magnitude = std::abs(coefficient);
    if (magnitude != 1.0 || operators.isEmpty()) {
      text += QString::number(magnitude, 'g', 6);
      if (!operators.isEmpty()) text += ' ';
    }
    text += operators;
  };
  for (const quantum::Coupling& coupling : problem.couplings()) {
    append(coupling.strength,
           "Z" + Subscript(coupling.first) + "Z" + Subscript(coupling.second));
  }
  for (int spin = 0; spin < problem.number_of_spins(); ++spin) {
    append(problem.fields()[static_cast<std::size_t>(spin)], "Z" + Subscript(spin));
  }
  append(problem.offset(), QString());
  if (terms > maximum_terms) {
    text += QStringLiteral("  (%1 terms)").arg(terms);
  }
  return text.isEmpty() ? QStringLiteral("0") : text;
}

int Inspector::MathWidth() const { return std::max(120, viewport()->width() - 24); }

QString Inspector::Math(const QString& latex) const {
  return MathImageHtml(document(), latex, 12.0, MathWidth());
}

QString Inspector::MatrixImage(const quantum::Matrix& matrix) const {
  std::vector<std::vector<QString>> entries(matrix.rows());
  std::vector<std::vector<bool>> faint(matrix.rows());
  for (std::size_t row = 0; row < matrix.rows(); ++row) {
    for (std::size_t column = 0; column < matrix.columns(); ++column) {
      const auto value = matrix(row, column);
      entries[row].push_back(CompactComplex(value.real(), value.imag()));
      faint[row].push_back(std::abs(value) < 5e-13);
    }
  }
  return MatrixImageHtml(document(), entries, faint, 11.0, MathWidth());
}

QString Inspector::ProblemHtml(const quantum::IsingProblem& problem) const {
  // The general form, with only the kinds of terms the problem has.
  QStringList general;
  if (!problem.couplings().empty()) general << QStringLiteral("\\sum_{i<j} J_{ij}\\, Z_i Z_j");
  bool any_field = false;
  for (double field : problem.fields()) any_field = any_field || field != 0.0;
  if (any_field) general << QStringLiteral("\\sum_i h_i\\, Z_i");
  if (problem.offset() != 0.0) general << QStringLiteral("c");
  if (general.isEmpty()) general << QStringLiteral("0");
  QString html = QStringLiteral("<h4>Problem Hamiltonian</h4><p>%1</p>")
                     .arg(Math(QStringLiteral("H_P = ") +
                                                        general.join(QStringLiteral(" + "))));
  html += QStringLiteral("<p style='color:#555'>%1 spins; spin <i>i</i> is qubit <i>i</i>, "
                         "Z<sub>i</sub>|0⟩ = +|0⟩.</p>")
              .arg(problem.number_of_spins());
  auto section = [&](const QString& title, int count,
                     const std::vector<std::pair<double, QString>>& terms) {
    html += QStringLiteral("<p><b>%1</b> (%2)</p>").arg(title).arg(count);
    if (terms.empty()) {
      html += QStringLiteral("<p style='color:#777'>none</p>");
      return;
    }
    // As many terms to a line as fit the panel's width (formulas shrink
    // to at most 80% before a line is split further).
    QStringList lines;
    for (int per_line = 4; per_line >= 1; --per_line) {
      lines = GroupedTermLines(terms, per_line);
      double widest = 0.0;
      for (const QString& line : lines) {
        const QImage image = RenderMath(line, 12.0);
        widest = std::max(widest, image.width() / image.devicePixelRatio());
      }
      if (widest * 0.8 <= MathWidth()) break;
    }
    for (const QString& line : lines) {
      html += QStringLiteral("<p style='margin-left:10px'>%1</p>").arg(Math(line));
    }
  };
  std::vector<std::pair<double, QString>> couplings;
  for (const quantum::Coupling& coupling : problem.couplings()) {
    couplings.emplace_back(coupling.strength,
                           QStringLiteral("Z_{%1} Z_{%2}").arg(coupling.first).arg(coupling.second));
  }
  section(QStringLiteral("Couplings J<sub>ij</sub>"), static_cast<int>(couplings.size()), couplings);
  std::vector<std::pair<double, QString>> fields;
  for (int spin = 0; spin < problem.number_of_spins(); ++spin) {
    const double field = problem.fields()[static_cast<std::size_t>(spin)];
    if (field != 0.0) fields.emplace_back(field, QStringLiteral("Z_{%1}").arg(spin));
  }
  section(QStringLiteral("Fields h<sub>i</sub>"), static_cast<int>(fields.size()), fields);
  html += QStringLiteral("<p><b>Constant</b> %1</p>")
              .arg(Math(QStringLiteral("c = ") + LatexNumber(problem.offset())));
  return html;
}

QString Inspector::SummaryHtml() const {
  if (!built_ || !built_->simulator) {
    return QStringLiteral("<p><i>Nothing to inspect: the file has errors.</i></p>");
  }
  const quantum::QuantumSimulator& simulator = *built_->simulator;
  QString html = QStringLiteral("<h3>Program</h3><table cellpadding='2'>");
  auto row = [&](const QString& name, const QString& value) {
    html += QStringLiteral("<tr><td style='color:#555' nowrap>%1</td><td>%2</td></tr>")
                .arg(name, value);
  };
  row(QStringLiteral("Qubits"), QString::number(simulator.number_of_qubits()));
  QStringList registers;
  for (const auto& [name, size] : built_->registers) {
    registers << QStringLiteral("%1[%2]").arg(QString::fromStdString(name)).arg(size);
  }
  row(QStringLiteral("Registers"), registers.join(", "));
  row(QStringLiteral("Operations"), QString::number(simulator.number_of_operations()));
  row(QStringLiteral("Sweep points"), QString::number(sweep_points_));
  if (!built_->sweep_point.empty()) {
    QStringList values;
    for (const auto& [name, value] : built_->sweep_point) {
      values << QStringLiteral("%1 = %2").arg(QString::fromStdString(name)).arg(value);
    }
    row(QStringLiteral("Shown at"), values.join(", "));
  }
  if (!built_->pause_labels.empty()) {
    row(QStringLiteral("Pauses"), QString::number(built_->pause_labels.size()));
  }
  if (built_->shots > 0) {
    row(QStringLiteral("Measured"),
        QStringLiteral("%1 qubits, %2 shots")
            .arg(built_->final_measure_qubits.size())
            .arg(built_->shots));
  }
  row(QStringLiteral("Seed"), seed_in_file_ && built_->seed
                                 ? QString::number(*built_->seed)
                                 : QStringLiteral("random, recorded with each run"));
  row(QStringLiteral("Backend"), QString::fromStdString(built_->backend));
  html += "</table>";

  if (!built_->observables.empty()) {
    html += QStringLiteral("<h4>Observables (final state)</h4><ul>");
    for (const auto& [label, sum] : built_->observables) {
      const QString name = QString::fromStdString(label);
      const QString text = QString::fromStdString(sum.ToString());
      // An unlabelled observable is named by its own text: say it once.
      html += name.simplified() == text.simplified()
                  ? QStringLiteral("<li>%1</li>").arg(text.toHtmlEscaped())
                  : QStringLiteral("<li><b>%1</b>: %2</li>").arg(name.toHtmlEscaped(), text.toHtmlEscaped());
    }
    html += "</ul>";
  }
  if (built_->problem) {
    const quantum::IsingProblem& problem = *built_->problem;
    html += ProblemHtml(problem);
    if (built_->schedule) {
      const quantum::AnnealingSchedule& schedule = *built_->schedule;
      // One short formula to a line, so they fit a narrow panel.
      html += QStringLiteral("<h4>Anneal</h4><p>%1<br>%2</p><p>%3</p><p>%4</p>")
                  .arg(Math(QStringLiteral("H(s) = A(s)\\,H_D")),
                       Math(QStringLiteral("\\qquad\\; + B(s)\\,H_P")),
                       Math(QStringLiteral("H_D = -\\sum_i X_i")),
                       Math(QStringLiteral("s = t/T")));
      html += QStringLiteral("<p>T = %1, %2 steps, Δt = %3, %4-order Trotter splitting</p>")
                  .arg(schedule.total_time)
                  .arg(schedule.number_of_steps)
                  .arg(schedule.time_step(), 0, 'g', 4)
                  .arg(schedule.trotter_order == quantum::TrotterOrder::kSecond
                           ? QStringLiteral("second")
                           : QStringLiteral("first"));
    }
  }
  if (!built_->report.empty()) {
    QStringList names;
    for (const std::string& name : built_->report) names << QString::fromStdString(name);
    html += QStringLiteral("<h4>Reported</h4><p>%1</p>").arg(names.join(", "));
  }
  html += QStringLiteral(
      "<p style='color:#777'>Click a gate in the diagram to see its matrix.</p>");
  return html;
}

QString Inspector::OperationHtml(int operation) const {
  if (!built_ || !built_->simulator ||
      operation >= built_->simulator->number_of_operations()) {
    return SummaryHtml();
  }
  const auto& item = *built_->simulator->operations()[static_cast<std::size_t>(operation)];
  const OperationOrigin* origin =
      operation < static_cast<int>(built_->origins.size())
          ? &built_->origins[static_cast<std::size_t>(operation)]
          : nullptr;
  if (origin && origin->from_anneal) return SummaryHtml();

  QStringList qubit_names;
  for (int qubit : item.qubits()) {
    int offset = qubit;
    QString name = QStringLiteral("q[%1]").arg(qubit);
    for (const auto& [register_name, size] : built_->registers) {
      if (offset < size) {
        name = QStringLiteral("%1[%2]").arg(QString::fromStdString(register_name)).arg(offset);
        break;
      }
      offset -= size;
    }
    qubit_names << name;
  }

  QString html = QStringLiteral("<h3>%1</h3><p>Operation %2 of %3, on %4</p>")
                     .arg(QString::fromStdString(item.Label()).toHtmlEscaped())
                     .arg(operation + 1)
                     .arg(built_->simulator->number_of_operations())
                     .arg(qubit_names.join(", "));
  if (origin) {
    html += QStringLiteral("<p>From %1</p>").arg(LocationLink(origin->location));
  }

  switch (item.kind()) {
    case quantum::OperationKind::kGate: {
      const auto& gate = static_cast<const quantum::Gate&>(item);
      if (gate.number_of_controls() > 0) {
        html += QStringLiteral("<p>%1 control qubit%2 (listed first), target %3</p>")
                    .arg(gate.number_of_controls())
                    .arg(gate.number_of_controls() == 1 ? "" : "s")
                    .arg(QString::fromStdString(gate.TargetLabel()).toHtmlEscaped());
      }
      if (!gate.parameters().empty()) {
        QStringList values;
        for (double parameter : gate.parameters()) {
          const QString pi = PiMultiple(parameter);
          const QString exact = QString::number(parameter, 'g', 15);
          values << (pi.isEmpty() ? exact : QStringLiteral("%1 (%2)").arg(pi, exact));
        }
        html += QStringLiteral("<p>Parameters: %1</p>").arg(values.join(", "));
      }
      const quantum::Matrix& matrix = gate.matrix();
      html += QStringLiteral("<h4>Matrix</h4><p style='color:#555'>Basis order |%1⟩, "
                             "first qubit most significant</p>")
                  .arg(qubit_names.join(QString()));
      html += matrix.columns() <= 8 ? QStringLiteral("<p>%1</p>").arg(MatrixImage(matrix)) : MatrixHtml(matrix);
      const double unitarity = MaximumDifference(
          matrix.Adjoint() * matrix, quantum::Matrix::Identity(matrix.rows()));
      html += QStringLiteral("<h4>Checks</h4>");
      html += Check(unitarity < 1e-9,
                    QStringLiteral("Unitary: max |U†U − I| = %1").arg(unitarity, 0, 'e', 2));
      html += Check(true, matrix.IsHermitian() ? QStringLiteral("Hermitian (self-inverse)")
                                               : QStringLiteral("Not Hermitian"));
      break;
    }
    case quantum::OperationKind::kMeasurement: {
      const auto& measurement = static_cast<const quantum::Measurement&>(item);
      if (measurement.observable() == nullptr) {
        html += QStringLiteral("<p>Projective measurement in the computational basis: "
                               "collapses the state and records the bits.</p>");
      } else {
        html += QStringLiteral("<p>Projective measurement of an observable: collapses "
                               "onto one eigenspace and records its eigenvalue.</p>");
        html += MatrixHtml(measurement.observable()->matrix());
      }
      break;
    }
    case quantum::OperationKind::kExpectationValue: {
      const auto& expectation = static_cast<const quantum::ExpectationValue&>(item);
      const quantum::Observable& observable = expectation.observable();
      html += QStringLiteral("<p>Records ⟨ψ|O|ψ⟩ without changing the state (an "
                             "idealized readout).</p><h4>Observable</h4>");
      html += MatrixHtml(observable.matrix());
      QStringList eigenvalues;
      for (const quantum::Eigenspace& space : observable.eigenspaces()) {
        eigenvalues << Number(space.eigenvalue, 6);
      }
      html += QStringLiteral("<p>Eigenvalues: %1</p>").arg(eigenvalues.join(", "));
      html += Check(observable.matrix().IsHermitian(), QStringLiteral("Hermitian"));
      break;
    }
  }
  if (item.pause_after()) {
    html += QStringLiteral("<p style='color:#b71c1c'>⏸ The run pauses after this operation.</p>");
  }
  return html;
}

}  // namespace neqsim::gui
