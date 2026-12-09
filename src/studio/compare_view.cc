#include "gui/compare_view.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <set>

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "gui/table_sorting.h"

namespace neqsim::gui {

namespace {

QTableWidgetItem* Cell(const QString& text) { return new SortableItem(text); }

QString Text(const JsonValue& value) {
  switch (value.kind()) {
    case JsonValue::Kind::kNumber: return QString::number(value.AsNumber(), 'g', 17);
    case JsonValue::Kind::kString: return QString::fromStdString(value.AsString());
    case JsonValue::Kind::kBoolean: return value.AsBoolean() ? "true" : "false";
    case JsonValue::Kind::kNull: return QStringLiteral("—");
    default: return QString::fromStdString(value.Write());
  }
}

QString Escaped(const QString& text) { return text.toHtmlEscaped(); }

}  // namespace

CompareView::CompareView(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  heading_ = new QLabel(this);
  heading_->setWordWrap(true);
  layout->addWidget(heading_);

  auto* splitter = new QSplitter(Qt::Vertical, this);

  splitter->setChildrenCollapsible(false);  // Panes shrink to a minimum, never vanish.
  layout->addWidget(splitter, 1);
  auto* top = new QWidget(splitter);
  auto* top_layout = new QVBoxLayout(top);
  top_layout->setContentsMargins(0, 0, 0, 0);
  list_ = new QTableWidget(0, 5, top);
  list_->setObjectName(QStringLiteral("records"));
  MakeSortable(list_);
  list_->setHorizontalHeaderLabels({QStringLiteral("Record"), QStringLiteral("Created"),
                                    QStringLiteral("Kind"), QStringLiteral("Points"),
                                    QStringLiteral("Program fingerprint")});
  // Columns as wide as their contents and headings (with the sort arrow),
  // the last taking the rest: headings are never cut off.
  list_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  list_->horizontalHeader()->setStretchLastSection(true);
  list_->verticalHeader()->setVisible(false);
  list_->setSelectionBehavior(QAbstractItemView::SelectRows);
  list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  list_->setToolTip(QStringLiteral("Select one record to see it, two to compare them"));
  connect(list_, &QTableWidget::itemSelectionChanged, this, &CompareView::Compare);
  top_layout->addWidget(list_);
  auto* buttons = new QHBoxLayout;
  rerun_button_ = new QPushButton(QStringLiteral("Rerun exactly"), top);
  rerun_button_->setToolTip(QStringLiteral(
      "Runs the record's own copy of the program again with its seeds, threads and "
      "backend, and compares the new record with it"));
  open_button_ = new QPushButton(QStringLiteral("Open its program"), top);
  auto* refresh_button = new QPushButton(QStringLiteral("Refresh"), top);
  buttons->addWidget(rerun_button_);
  buttons->addWidget(open_button_);
  buttons->addStretch(1);
  buttons->addWidget(refresh_button);
  top_layout->addLayout(buttons);
  connect(refresh_button, &QPushButton::clicked, this, &CompareView::Refresh);
  auto selected_directory = [this]() -> QString {
    const auto rows = list_->selectionModel()->selectedRows();
    if (rows.isEmpty()) return QString();
    return QString::fromStdString(RecordAt(rows.front().row()).directory);
  };
  connect(rerun_button_, &QPushButton::clicked, this, [this, selected_directory] {
    const QString directory = selected_directory();
    if (!directory.isEmpty()) Q_EMIT RerunRequested(directory);
  });
  connect(open_button_, &QPushButton::clicked, this, [this, selected_directory] {
    const QString directory = selected_directory();
    if (!directory.isEmpty()) Q_EMIT OpenExperimentRequested(directory);
  });
  splitter->addWidget(top);

  comparison_ = new QTextBrowser(splitter);
  splitter->addWidget(comparison_);
  splitter->setStretchFactor(1, 2);
  SetRunsDirectory(QString());
}

void CompareView::SetRunsDirectory(const QString& runs_directory) {
  runs_directory_ = runs_directory;
  Refresh();
}

void CompareView::Refresh() {
  records_.clear();
  if (!runs_directory_.isEmpty() && QDir(runs_directory_).exists()) {
    try {
      records_ = ListRunRecords(runs_directory_.toStdString());
    } catch (const std::exception& error) {
      heading_->setText(QStringLiteral("Cannot read the records: %1").arg(error.what()));
    }
  }
  // Newest first.
  std::sort(records_.begin(), records_.end(),
            [](const RunRecord& a, const RunRecord& b) { return a.Created() > b.Created(); });
  if (runs_directory_.isEmpty()) {
    heading_->setText(QStringLiteral("Save the program to keep a record of each run; records "
                                     "are listed here."));
  } else {
    heading_->setText(QStringLiteral("%1 record%2 in %3")
                          .arg(records_.size())
                          .arg(records_.size() == 1 ? "" : "s")
                          .arg(QDir::toNativeSeparators(runs_directory_)));
  }
  list_->blockSignals(true);
  list_->setRowCount(static_cast<int>(records_.size()));
  for (std::size_t i = 0; i < records_.size(); ++i) {
    const RunRecord& record = records_[i];
    const int row = static_cast<int>(i);
    QTableWidgetItem* name = Cell(QFileInfo(QString::fromStdString(record.directory)).fileName());
    name->setData(kRowDataRole, row);  // Rows may be sorted; this finds the record.
    list_->setItem(row, 0, name);
    list_->setItem(row, 1, Cell(QString::fromStdString(record.Created())));
    list_->setItem(row, 2, Cell(Text(record.json.Get("kind"))));
    list_->setItem(row, 3, Cell(QString::number(record.json.Get("points").items().size())));
    list_->setItem(row, 4, Cell(Text(record.Program().Get("fingerprint_fnv1a64"))));
  }
  Resort(list_);
  list_->blockSignals(false);
  Compare();
}

const RunRecord& CompareView::RecordAt(int row) const {
  return records_[static_cast<std::size_t>(list_->item(row, 0)->data(kRowDataRole).toInt())];
}

void CompareView::SelectRecords(const QStringList& directories) {
  Refresh();
  list_->clearSelection();
  for (int row = 0; row < list_->rowCount(); ++row) {
    const QString directory = QString::fromStdString(RecordAt(row).directory);
    for (const QString& wanted : directories) {
      if (QFileInfo(directory) == QFileInfo(wanted)) {
        list_->selectionModel()->select(list_->model()->index(row, 0),
                                        QItemSelectionModel::Select | QItemSelectionModel::Rows);
      }
    }
  }
}

void CompareView::Compare() {
  std::vector<const RunRecord*> chosen;
  for (const QModelIndex& index : list_->selectionModel()->selectedRows()) {
    chosen.push_back(&RecordAt(index.row()));
  }
  rerun_button_->setEnabled(chosen.size() == 1);
  open_button_->setEnabled(chosen.size() == 1);
  if (chosen.empty()) {
    comparison_->setHtml(QStringLiteral("<p style='color:#777'>Select a record, or two to "
                                        "compare.</p>"));
    return;
  }
  if (chosen.size() > 2) {
    comparison_->setHtml(QStringLiteral("<p>Select at most two records.</p>"));
    return;
  }
  // Older record on the left.
  if (chosen.size() == 2 && chosen[0]->Created() > chosen[1]->Created()) {
    std::swap(chosen[0], chosen[1]);
  }
  const bool pair = chosen.size() == 2;
  QString html = QStringLiteral("<table cellpadding='3' cellspacing='0' border='1' "
                                "style='border-collapse:collapse'>");
  auto header = [&](const QString& title) {
    html += QStringLiteral("<tr><th colspan='%1' align='left' style='background:#eef'>%2</th></tr>")
                .arg(pair ? 4 : 2)
                .arg(title);
  };
  auto row = [&](const QString& name, const QString& left, const QString& right) {
    const bool same = !pair || left == right;
    html += QStringLiteral("<tr><td>%1</td><td>%2</td>").arg(Escaped(name), Escaped(left));
    if (pair) {
      html += QStringLiteral("<td>%1</td><td style='color:%2'>%3</td>")
                  .arg(Escaped(right), same ? "#1a7f37" : "#c62828", same ? "same" : "differs");
    }
    html += "</tr>";
  };
  auto field = [&](const std::string& group, const std::string& key) {
    auto get = [&](const RunRecord& record) -> const JsonValue& {
      return group == "program" ? record.Program().Get(key) : record.json.Get(group).Get(key);
    };
    return std::make_pair(Text(get(*chosen[0])), pair ? Text(get(*chosen[1])) : QString());
  };
  html += QStringLiteral("<tr><th></th><th>%1</th>%2</tr>")
              .arg(Escaped(QFileInfo(QString::fromStdString(chosen[0]->directory)).fileName()),
                   pair ? QStringLiteral("<th>%1</th><th></th>")
                              .arg(Escaped(QFileInfo(QString::fromStdString(chosen[1]->directory)).fileName()))
                        : QString());
  header(QStringLiteral("Program"));
  for (const char* key : {"name", "fingerprint_fnv1a64", "path"}) {
    const auto [left, right] = field("program", key);
    row(QString::fromUtf8(key), left, right);
  }
  header(QStringLiteral("Build and machine"));
  for (const char* key : {"version", "commit", "compiler", "flags", "cpu_target"}) {
    const auto [left, right] = field("build", key);
    row(QString::fromUtf8(key), left, right);
  }
  for (const char* key : {"processor", "operating_system"}) {
    const auto [left, right] = field("machine", key);
    row(QString::fromUtf8(key), left, right);
  }

  const auto& left_points = chosen[0]->json.Get("points").items();
  const std::size_t point_count =
      pair ? std::max(left_points.size(), chosen[1]->json.Get("points").items().size())
           : left_points.size();
  int differing_metrics = 0;
  int compared_metrics = 0;
  for (std::size_t p = 0; p < point_count; ++p) {
    const JsonValue empty;
    const JsonValue& left = p < left_points.size() ? left_points[p] : empty;
    const JsonValue& right =
        pair && p < chosen[1]->json.Get("points").items().size() ? chosen[1]->json.Get("points").items()[p]
                                                                  : empty;
    QStringList sweep;
    for (const auto& [name, value] : left.Get("sweep").members()) {
      sweep << QStringLiteral("%1 = %2").arg(QString::fromStdString(name), Text(value));
    }
    header(QStringLiteral("Point %1 %2").arg(p + 1).arg(sweep.join(", ")));
    row(QStringLiteral("seed"), Text(left.Get("seed")), pair ? Text(right.Get("seed")) : QString());
    std::vector<std::string> names;
    std::set<std::string> seen;
    for (const auto& [name, value] : left.Get("metrics").members()) {
      if (seen.insert(name).second) names.push_back(name);
    }
    if (pair) {
      for (const auto& [name, value] : right.Get("metrics").members()) {
        if (seen.insert(name).second) names.push_back(name);
      }
    }
    for (const std::string& name : names) {
      // Timings always differ between runs; they are shown, not judged.
      const bool timing = name == "seconds";
      const QString left_text = Text(left.Get("metrics").Get(name));
      const QString right_text = pair ? Text(right.Get("metrics").Get(name)) : QString();
      if (pair && !timing) {
        ++compared_metrics;
        if (left_text != right_text) ++differing_metrics;
      }
      if (timing && pair) {
        html += QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td style='color:#777'>timing"
                               "</td></tr>")
                    .arg(QString::fromStdString(name), left_text, right_text);
      } else {
        row(QString::fromStdString(name), left_text, right_text);
      }
    }
  }
  html += "</table>";
  QString verdict;
  if (pair) {
    verdict = differing_metrics == 0
                  ? QStringLiteral("<p style='color:#1a7f37; font-weight:bold'>All %1 metrics are "
                                   "identical, digit for digit.</p>")
                        .arg(compared_metrics)
                  : QStringLiteral("<p style='color:#c62828; font-weight:bold'>%1 of %2 metrics "
                                   "differ.</p>")
                        .arg(differing_metrics)
                        .arg(compared_metrics);
  }
  comparison_->setHtml(verdict + html);
}

}  // namespace neqsim::gui
