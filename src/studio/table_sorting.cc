#include "gui/table_sorting.h"

#include <cmath>
#include <limits>

#include <QCollator>
#include <QHeaderView>
#include <QTableWidget>

namespace neqsim::gui {

namespace {

const char kColumnProperty[] = "neqsim_sort_column";
const char kOrderProperty[] = "neqsim_sort_order";

// The cell as a number, if it is one.
bool Numeric(const QTableWidgetItem& item, double* value) {
  const QVariant key = item.data(kSortRole);
  if (key.isValid()) {
    bool ok = false;
    *value = key.toDouble(&ok);
    if (ok) return true;
  }
  QString text = item.text().trimmed();
  text.replace(QChar(0x2212), QLatin1Char('-'));  // The typographic minus.
  if (text == QStringLiteral("∞")) {
    *value = std::numeric_limits<double>::infinity();
    return true;
  }
  if (text == QStringLiteral("-∞")) {
    *value = -std::numeric_limits<double>::infinity();
    return true;
  }
  bool ok = false;
  *value = text.toDouble(&ok);
  return ok && !std::isnan(*value);
}

}  // namespace

SortableItem::SortableItem(const QString& text) : QTableWidgetItem(text) {
  setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
}

bool SortableItem::operator<(const QTableWidgetItem& other) const {
  double left = 0.0;
  double right = 0.0;
  const bool left_number = Numeric(*this, &left);
  const bool right_number = Numeric(other, &right);
  if (left_number && right_number) return left < right;
  if (left_number != right_number) return left_number;  // Numbers before text.
  static const QCollator collator = [] {
    QCollator natural;
    natural.setNumericMode(true);
    natural.setCaseSensitivity(Qt::CaseInsensitive);
    return natural;
  }();
  return collator.compare(text(), other.text()) < 0;
}

void MakeSortable(QTableWidget* table) {
  // Sorted by hand, so rows inserted while filling stay where they go.
  table->setSortingEnabled(false);
  QHeaderView* header = table->horizontalHeader();
  header->setSectionsClickable(true);
  header->setSortIndicatorShown(false);
  QObject::connect(header, &QHeaderView::sectionClicked, table, [table, header](int column) {
    const bool same = table->property(kColumnProperty).isValid() &&
                      table->property(kColumnProperty).toInt() == column;
    const auto order = same && table->property(kOrderProperty).toInt() == Qt::AscendingOrder
                           ? Qt::DescendingOrder
                           : Qt::AscendingOrder;
    table->setProperty(kColumnProperty, column);
    table->setProperty(kOrderProperty, static_cast<int>(order));
    header->setSortIndicatorShown(true);
    header->setSortIndicator(column, order);
    table->sortItems(column, order);
  });
}

void Resort(QTableWidget* table) {
  if (!table->property(kColumnProperty).isValid()) return;
  table->sortItems(table->property(kColumnProperty).toInt(),
                   static_cast<Qt::SortOrder>(table->property(kOrderProperty).toInt()));
}

}  // namespace neqsim::gui
