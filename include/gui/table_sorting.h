// Sorting tables by a column: click a heading to sort by it, lowest
// first; click it again for highest first, and so on. Numbers sort as
// numbers (2 before 10, −0.5 before 0.1), whatever their format.
#ifndef NEQSIM_GUI_TABLE_SORTING_H_
#define NEQSIM_GUI_TABLE_SORTING_H_

#include <QString>
#include <QTableWidgetItem>

class QTableWidget;

namespace neqsim::gui {

// A cell's sort key, when it should differ from its text: a basis state's
// index, an amplitude's magnitude.
inline constexpr int kSortRole = Qt::UserRole + 100;
// Where a row's data lives (a sweep point, a record), so sorting the rows
// does not lose it.
inline constexpr int kRowDataRole = Qt::UserRole + 101;

// A read-only cell that sorts by kSortRole if set, else by its text read
// as a number, else by its text (with numbers inside it in order).
class SortableItem : public QTableWidgetItem {
 public:
  explicit SortableItem(const QString& text);
  bool operator<(const QTableWidgetItem& other) const override;
};

// Clicking a heading sorts by that column: ascending on the first click,
// then descending, then ascending again.
void MakeSortable(QTableWidget* table);

// Sorts again by the column last chosen (after the rows were refilled).
void Resort(QTableWidget* table);

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_TABLE_SORTING_H_
