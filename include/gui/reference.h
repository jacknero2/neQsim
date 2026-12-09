// The reference manual: the pages of docs/reference (built into the
// application), shown in the style of Unix manual pages and searchable by
// keyword. Help > Reference manual (F1) opens it; F1 in the editor opens
// the page for the word under the cursor.
#ifndef NEQSIM_GUI_REFERENCE_H_
#define NEQSIM_GUI_REFERENCE_H_

#include <set>
#include <vector>

#include <QString>
#include <QStringList>
#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QTextBrowser;
class QToolButton;

namespace neqsim::gui {

struct ReferencePage {
  QString name;     // "anneal"
  int section = 0;  // 1, 5 or 7
  QString summary;  // From the NAME line.
  QString text;     // The page source.

  // "anneal(5)".
  QString Title() const { return QStringLiteral("%1(%2)").arg(name).arg(section); }
};

// Every page of the manual, in section and name order.
const std::vector<ReferencePage>& ReferencePages();

// The page's HTML, laid out as a manual page. References to other pages,
// such as anneal(5), become links "page:anneal.5".
QString ReferencePageHtml(const ReferencePage& page);

// The pages that contain every word of `query`, best match first: name,
// then summary, then the number of occurrences in the text.
std::vector<const ReferencePage*> SearchReference(const QString& query);

// The page that documents `word` of an experiment file (a keyword, a gate,
// a function, a metric), or null.
const ReferencePage* ReferencePageForWord(const QString& word);

class ReferenceWindow : public QWidget {
  Q_OBJECT

 public:
  explicit ReferenceWindow(QWidget* parent = nullptr);

  // Shows the page called `name` ("anneal" or "anneal(5)" or "anneal.5").
  // Returns false if there is none.
  bool ShowPage(const QString& name);
  // Searches for `query`, as typing it into the search box does.
  void Search(const QString& query);

 private:
  void Display(const ReferencePage* page, bool record_history);
  void FillList();
  void HighlightMatches();

  QLineEdit* search_;
  QListWidget* list_;
  QTextBrowser* browser_;
  QLabel* status_;
  QToolButton* back_;
  QToolButton* forward_;
  const ReferencePage* current_ = nullptr;
  std::vector<const ReferencePage*> history_;
  int history_index_ = -1;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_REFERENCE_H_
