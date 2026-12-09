#include "gui/dialogs.h"

#include <cmath>

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include "gui/table_sorting.h"

namespace neqsim::gui {

namespace {

QTableWidgetItem* Cell(const QString& text, bool right = false) {
  auto* item = new SortableItem(text);
  if (right) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
  return item;
}

QString Value(double value) {
  if (std::isinf(value)) return value > 0 ? QStringLiteral("∞") : QStringLiteral("−∞");
  return QString::number(value, 'g', 10);
}

}  // namespace

ConvergenceDialog::ConvergenceDialog(const ConvergenceReport& report, QWidget* parent)
    : QDialog(parent) {
  setWindowTitle(QStringLiteral("Convergence check"));
  resize(680, 460);
  auto* layout = new QVBoxLayout(this);
  QString verdict;
  if (report.cancelled) {
    verdict = QStringLiteral("<h3 style='color:#777'>Stopped before it finished</h3>");
  } else if (report.converged) {
    verdict = QStringLiteral("<h3 style='color:#1a7f37'>✔ Converged</h3>");
  } else {
    verdict = QStringLiteral("<h3 style='color:#c62828'>✘ Not converged</h3>");
  }
  verdict += QStringLiteral("<p>Compared: <b>%1</b>. Every metric must agree within %2; "
                            "the final states differ by min<sub>φ</sub> ‖ψ − e<sup>iφ</sup>ψ<sub>ref</sub>‖ = %3.</p>")
                 .arg(QString::fromStdString(report.comparison).toHtmlEscaped())
                 .arg(report.tolerance, 0, 'g', 3)
                 .arg(report.state_distance, 0, 'e', 3);
  if (!report.converged && !report.cancelled) {
    verdict += QStringLiteral(
        "<p>The result still depends on the discretization. For an anneal, raise "
        "<code>steps</code> in the anneal block until this check passes.</p>");
  }
  auto* label = new QLabel(verdict, this);
  label->setWordWrap(true);
  layout->addWidget(label);

  auto* table = new QTableWidget(static_cast<int>(report.rows.size()), 5, this);
  table->setHorizontalHeaderLabels({QStringLiteral("Metric"), QStringLiteral("Value"),
                                    QStringLiteral("Reference"), QStringLiteral("Difference"),
                                    QStringLiteral("Verdict")});
  table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  table->verticalHeader()->setVisible(false);
  MakeSortable(table);
  for (std::size_t i = 0; i < report.rows.size(); ++i) {
    const ConvergenceRow& row = report.rows[i];
    const int r = static_cast<int>(i);
    // Like the command line: time-to-solution and the most likely state are
    // shown but not judged (they jump discontinuously).
    const bool judged = row.metric != "tts99" && row.metric.rfind("most_likely", 0) != 0 &&
                        row.metric != "seconds";
    const double difference = row.Difference();
    const bool passed = std::isfinite(difference) ? std::abs(difference) <= report.tolerance
                                                  : row.value == row.reference;
    table->setItem(r, 0, Cell(QString::fromStdString(row.metric)));
    table->setItem(r, 1, Cell(Value(row.value), true));
    table->setItem(r, 2, Cell(Value(row.reference), true));
    table->setItem(r, 3, Cell(QString::number(difference, 'e', 2), true));
    QTableWidgetItem* status = Cell(!judged ? QStringLiteral("shown only")
                                     : passed ? QStringLiteral("✔ agrees")
                                              : QStringLiteral("✘ differs"));
    status->setForeground(!judged ? QColor(120, 120, 120)
                          : passed ? QColor(26, 127, 55)
                                   : QColor(198, 40, 40));
    table->setItem(r, 4, status);
  }
  layout->addWidget(table, 1);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);
}

SelfTestDialog::SelfTestDialog(QWidget* parent)
    : QDialog(parent), watcher_(new QFutureWatcher<std::vector<SelfTestResult>>(this)) {
  setWindowTitle(QStringLiteral("Self-test"));
  resize(760, 380);
  auto* layout = new QVBoxLayout(this);
  verdict_ = new QLabel(QStringLiteral("Running %1 checks of the simulator against known "
                                       "answers…").arg(SelfTestCount()),
                        this);
  verdict_->setWordWrap(true);
  layout->addWidget(verdict_);
  table_ = new QTableWidget(0, 4, this);
  table_->setHorizontalHeaderLabels({QStringLiteral("Check"), QStringLiteral("Result"),
                                     QStringLiteral("Detail"), QStringLiteral("Time")});
  table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
  table_->verticalHeader()->setVisible(false);
  MakeSortable(table_);
  layout->addWidget(table_, 1);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);

  connect(watcher_, &QFutureWatcher<std::vector<SelfTestResult>>::finished, this, [this] {
    const std::vector<SelfTestResult> results = watcher_->result();
    int passed = 0;
    table_->setRowCount(static_cast<int>(results.size()));
    for (std::size_t i = 0; i < results.size(); ++i) {
      const SelfTestResult& result = results[i];
      const int row = static_cast<int>(i);
      passed += result.passed ? 1 : 0;
      table_->setItem(row, 0, Cell(QString::fromStdString(result.name)));
      QTableWidgetItem* status = Cell(result.passed ? QStringLiteral("✔ passed")
                                                    : QStringLiteral("✘ FAILED"));
      status->setForeground(result.passed ? QColor(26, 127, 55) : QColor(198, 40, 40));
      table_->setItem(row, 1, status);
      table_->setItem(row, 2, Cell(QString::fromStdString(result.detail)));
      table_->setItem(row, 3, Cell(QStringLiteral("%1 ms").arg(result.seconds * 1000, 0, 'f', 1), true));
    }
    table_->resizeColumnToContents(0);
    const bool all = passed == static_cast<int>(results.size());
    verdict_->setText(
        all ? QStringLiteral("<b style='color:#1a7f37'>All %1 checks passed.</b> This build "
                             "computes correctly on this machine.").arg(passed)
            : QStringLiteral("<b style='color:#c62828'>%1 of %2 checks failed.</b> Do not trust "
                             "results from this build; report the details below.")
                  .arg(static_cast<int>(results.size()) - passed)
                  .arg(results.size()));
  });
  watcher_->setFuture(QtConcurrent::run([] { return RunSelfTest(); }));
}

TextDialog::TextDialog(const QString& title, const QString& introduction, const QString& text,
                       QWidget* parent)
    : QDialog(parent) {
  setWindowTitle(title);
  resize(640, 420);
  auto* layout = new QVBoxLayout(this);
  if (!introduction.isEmpty()) {
    auto* label = new QLabel(introduction, this);
    label->setWordWrap(true);
    layout->addWidget(label);
  }
  auto* view = new QPlainTextEdit(text, this);
  view->setReadOnly(true);
  view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  layout->addWidget(view, 1);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  QPushButton* copy = buttons->addButton(QStringLiteral("Copy"), QDialogButtonBox::ActionRole);
  connect(copy, &QPushButton::clicked, this, [text] { QApplication::clipboard()->setText(text); });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);
}

}  // namespace neqsim::gui
