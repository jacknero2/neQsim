#include "gui/inspector.h"

#include <algorithm>
#include <cmath>

#include <QUrl>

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
  QString html = QStringLiteral(
      "<table cellspacing='0' cellpadding='3' style='font-family:monospace; "
      "border-left:2px solid #555; border-right:2px solid #555;'>");
  for (std::size_t row = 0; row < matrix.rows(); ++row) {
    html += "<tr>";
    for (std::size_t column = 0; column < matrix.columns(); ++column) {
      const auto value = matrix(row, column);
      const bool zero = std::abs(value) < 5e-13;
      html += QStringLiteral("<td align='right' style='color:%1'>%2</td>")
                  .arg(zero ? "#bbb" : "#000", FormatComplex(value));
    }
    html += "</tr>";
  }
  return html + "</table>";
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
  setHtml(operation < 0 ? SummaryHtml() : OperationHtml(operation));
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

QString Inspector::SummaryHtml() const {
  if (!built_ || !built_->simulator) {
    return QStringLiteral("<p><i>Nothing to inspect: the file has errors.</i></p>");
  }
  const quantum::QuantumSimulator& simulator = *built_->simulator;
  QString html = QStringLiteral("<h3>Experiment</h3><table cellpadding='2'>");
  auto row = [&](const QString& name, const QString& value) {
    html += QStringLiteral("<tr><td style='color:#555'>%1</td><td>%2</td></tr>")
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
    row(QStringLiteral("Final measurement"),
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
      html += QStringLiteral("<li><b>%1</b>: %2</li>")
                  .arg(QString::fromStdString(label).toHtmlEscaped(),
                       QString::fromStdString(sum.ToString()).toHtmlEscaped());
    }
    html += "</ul>";
  }
  if (built_->problem) {
    const quantum::IsingProblem& problem = *built_->problem;
    html += QStringLiteral("<h4>Problem Hamiltonian</h4><p>H<sub>P</sub> = %1</p>")
                .arg(HamiltonianText(problem).toHtmlEscaped());
    html += QStringLiteral("<p>%1 spins, %2 couplings. Spin <i>i</i> is qubit <i>i</i>; "
                           "Z<sub>i</sub>|0⟩ = +|0⟩.</p>")
                .arg(problem.number_of_spins())
                .arg(problem.couplings().size());
    if (built_->schedule) {
      const quantum::AnnealingSchedule& schedule = *built_->schedule;
      html += QStringLiteral(
                  "<h4>Anneal</h4><p>H(s) = A(s) H<sub>D</sub> + B(s) H<sub>P</sub>, "
                  "H<sub>D</sub> = −Σ X<sub>i</sub>, s = t/T</p>"
                  "<p>T = %1, %2 steps, Δt = %3, %4-order Trotter splitting</p>")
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
          values << QString::number(parameter, 'g', 17);
        }
        html += QStringLiteral("<p>Parameters: %1</p>").arg(values.join(", "));
      }
      const quantum::Matrix& matrix = gate.matrix();
      html += QStringLiteral("<h4>Matrix</h4><p style='color:#555'>Basis order |%1⟩, "
                             "first qubit most significant</p>")
                  .arg(qubit_names.join(QString()));
      html += MatrixHtml(matrix);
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
