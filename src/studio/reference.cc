#include "gui/reference.h"

#include <algorithm>
#include <map>

#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QRegularExpression>
#include <QShortcut>
#include <QSplitter>
#include <QTextBrowser>
#include <QTextDocument>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "app/builder.h"

namespace neqsim::gui {

namespace {

constexpr int kPageRole = Qt::UserRole;  // List item -> index into the pages.

QString SectionTitle(int section) {
  switch (section) {
    case 1: return QStringLiteral("neQsim Studio Manual");
    case 5: return QStringLiteral("neQsim File Formats");
    case 7: return QStringLiteral("neQsim Concepts");
  }
  return QStringLiteral("neQsim Reference");
}

int Indentation(const QString& line) {
  int count = 0;
  while (count < line.size() && line[count] == ' ') ++count;
  return count;
}

// A line shown exactly as written: "| text" (a ket such as "|0>" at the
// start of a line is ordinary text).
bool IsLiteral(const QString& line) {
  const QString content = line.trimmed();
  return content.startsWith(QStringLiteral("| ")) || content == QStringLiteral("|");
}

bool IsHeading(const QString& line) {
  if (line.isEmpty() || line[0] == ' ') return false;
  for (const QChar character : line) {
    if (character.isLower()) return false;
  }
  return true;
}

const ReferencePage* FindPage(const QString& name, int section = 0) {
  for (const ReferencePage& page : ReferencePages()) {
    if (page.name == name && (section == 0 || page.section == section)) return &page;
  }
  return nullptr;
}

// Inline markup of running text: `code` in bold, *argument* underlined
// (as a terminal shows manual pages), and page references as links.
QString Inline(const QString& text) {
  QString html;
  // Code spans first, so their contents are not read as other markup.
  const QStringList pieces = text.split('`');
  for (int i = 0; i < pieces.size(); ++i) {
    QString piece = pieces[i].toHtmlEscaped();
    if (i % 2 == 1) {
      html += QStringLiteral("<b>%1</b>").arg(piece);
      continue;
    }
    static const QRegularExpression emphasis(QStringLiteral("\\*([^*\\s][^*]*?)\\*"));
    piece.replace(emphasis, QStringLiteral("<u>\\1</u>"));
    static const QRegularExpression reference(QStringLiteral("\\b([a-z][a-z0-9-]*)\\(([157])\\)"));
    QString linked;
    qsizetype last = 0;
    auto matches = reference.globalMatch(piece);
    while (matches.hasNext()) {
      const QRegularExpressionMatch match = matches.next();
      linked += piece.mid(last, match.capturedStart() - last);
      const QString name = match.captured(1);
      const int section = match.captured(2).toInt();
      if (FindPage(name, section)) {
        linked += QStringLiteral("<a href='page:%1.%2'><b>%1</b>(%2)</a>").arg(name).arg(section);
      } else {
        linked += match.captured(0);
      }
      last = match.capturedEnd();
    }
    html += linked + piece.mid(last);
  }
  return html;
}

// A literal line of SYNOPSIS or EXAMPLES: comments in grey.
QString LiteralLine(const QString& line, bool synopsis) {
  int comment = -1;
  bool in_string = false;
  for (int i = 0; i < line.size(); ++i) {
    if (line[i] == '"') in_string = !in_string;
    if (!in_string && line[i] == '#') {
      comment = i;
      break;
    }
  }
  const QString code = comment < 0 ? line : line.left(comment);
  QString html = code.toHtmlEscaped();
  if (synopsis) html = QStringLiteral("<b>%1</b>").arg(html);
  if (comment >= 0) {
    html += QStringLiteral("<span style='color:#777'>%1</span>").arg(line.mid(comment).toHtmlEscaped());
  }
  return html;
}

QString Block(const QString& html, int indent_em) {
  return QStringLiteral("<p style='margin-left:%1em; margin-top:0; margin-bottom:8px'>%2</p>")
      .arg(indent_em)
      .arg(html);
}

QString Preformatted(const QStringList& lines, int indent_em) {
  return QStringLiteral("<pre style='margin-left:%1em; margin-top:0; margin-bottom:8px'>%2</pre>")
      .arg(indent_em)
      .arg(lines.join('\n'));
}

// The body of one section, its lines with the four-space margin removed
// where present.
QString SectionHtml(const QString& heading, const QStringList& body) {
  QString html;
  const bool synopsis = heading == QStringLiteral("SYNOPSIS");
  if (synopsis || heading == QStringLiteral("EXAMPLES")) {
    QStringList lines;
    for (const QString& line : body) lines << LiteralLine(line.mid(std::min(4, Indentation(line))), synopsis);
    while (!lines.isEmpty() && lines.back().trimmed().isEmpty()) lines.removeLast();
    return Preformatted(lines, 4);
  }
  const int count = static_cast<int>(body.size());
  int i = 0;
  while (i < count) {
    const QString& line = body[i];
    if (line.trimmed().isEmpty()) {
      ++i;
      continue;
    }
    const int indent = Indentation(line);
    const QString content = line.trimmed();
    if (IsLiteral(line)) {
      QStringList lines;
      while (i < count && IsLiteral(body[i])) {
        lines << body[i].trimmed().mid(2).toHtmlEscaped();
        ++i;
      }
      html += Preformatted(lines, indent >= 8 ? 8 : 4);
      continue;
    }
    const bool term = indent < 8 && i + 1 < count && !body[i + 1].trimmed().isEmpty() &&
                      Indentation(body[i + 1]) >= 8;
    if (term) {
      html += QStringLiteral("<p style='margin-left:4em; margin-top:0; margin-bottom:1px'><b>%1</b></p>")
                  .arg(Inline(content));
      ++i;
      continue;  // The deeper lines that follow are its description.
    }
    // A paragraph: lines of the same depth up to a blank line or a term.
    QStringList words;
    const bool deep = indent >= 8;
    while (i < count && !body[i].trimmed().isEmpty() && (Indentation(body[i]) >= 8) == deep &&
           !IsLiteral(body[i])) {
      if (!deep && i + 1 < count && !words.isEmpty() && !body[i + 1].trimmed().isEmpty() &&
          Indentation(body[i + 1]) >= 8) {
        break;  // The next line is a term.
      }
      words << body[i].trimmed();
      ++i;
    }
    if (words.isEmpty()) {
      // Never stall on a line no rule above took: show it as text.
      words << body[i].trimmed();
      ++i;
    }
    html += Block(Inline(words.join(' ')), deep ? 8 : 4);
  }
  return html;
}

std::vector<ReferencePage> LoadPages() {
  std::vector<ReferencePage> pages;
  const QDir directory(QStringLiteral(":/reference"));
  for (const QString& file_name : directory.entryList(QDir::Files, QDir::Name)) {
    static const QRegularExpression pattern(QStringLiteral("^(.+)\\.([157])$"));
    const QRegularExpressionMatch match = pattern.match(file_name);
    if (!match.hasMatch()) continue;
    QFile file(directory.filePath(file_name));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
    ReferencePage page;
    page.name = match.captured(1);
    page.section = match.captured(2).toInt();
    page.text = QString::fromUtf8(file.readAll());
    // NAME is followed by "    name - summary".
    const QStringList lines = page.text.split('\n');
    for (int i = 0; i + 1 < lines.size(); ++i) {
      if (lines[i].trimmed() == QStringLiteral("NAME")) {
        const QString line = lines[i + 1].trimmed();
        const int dash = static_cast<int>(line.indexOf(QStringLiteral(" - ")));
        page.summary = dash >= 0 ? line.mid(dash + 3) : line;
        break;
      }
    }
    pages.push_back(std::move(page));
  }
  std::sort(pages.begin(), pages.end(), [](const ReferencePage& a, const ReferencePage& b) {
    return a.section != b.section ? a.section < b.section : a.name < b.name;
  });
  return pages;
}

}  // namespace

const std::vector<ReferencePage>& ReferencePages() {
  static const std::vector<ReferencePage> pages = LoadPages();
  return pages;
}

QString ReferencePageHtml(const ReferencePage& page) {
  const QString title = QStringLiteral("%1(%2)").arg(page.name.toUpper()).arg(page.section);
  QString html = QStringLiteral(
      "<html><body style='font-family:monospace; color:#1b1b1b'>"
      "<table width='100%' cellspacing='0' cellpadding='0' style='margin-bottom:10px'><tr>"
      "<td align='left'>%1</td><td align='center'>%2</td><td align='right'>%1</td>"
      "</tr></table>")
                     .arg(title, SectionTitle(page.section));
  const QStringList lines = page.text.split('\n');
  QString heading;
  QStringList body;
  auto flush = [&] {
    if (heading.isEmpty()) return;
    html += QStringLiteral("<p style='margin-top:6px; margin-bottom:4px'><b>%1</b></p>")
                .arg(heading.toHtmlEscaped());
    html += SectionHtml(heading, body);
  };
  for (const QString& line : lines) {
    if (IsHeading(line)) {
      flush();
      heading = line.trimmed();
      body.clear();
    } else {
      body << line;
    }
  }
  flush();
  html += QStringLiteral(
              "<table width='100%' cellspacing='0' cellpadding='0' style='margin-top:14px; "
              "color:#777'><tr><td align='left'>neQsim Studio</td><td align='right'>%1</td>"
              "</tr></table></body></html>")
              .arg(title);
  return html;
}

std::vector<const ReferencePage*> SearchReference(const QString& query) {
  const QStringList words = query.simplified().toLower().split(' ', Qt::SkipEmptyParts);
  std::vector<std::pair<int, const ReferencePage*>> scored;
  for (const ReferencePage& page : ReferencePages()) {
    const QString name = page.name.toLower();
    const QString summary = page.summary.toLower();
    const QString text = page.text.toLower();
    int score = 0;
    bool all = true;
    for (const QString& word : words) {
      const int occurrences = static_cast<int>(text.count(word));
      if (occurrences == 0 && !name.contains(word)) {
        all = false;
        break;
      }
      if (name == word) score += 10000;
      else if (name.contains(word)) score += 3000;
      if (summary.contains(word)) score += 1000;
      score += std::min(occurrences, 50) * 10;
    }
    if (all && !words.isEmpty()) scored.emplace_back(score, &page);
  }
  std::stable_sort(scored.begin(), scored.end(),
                   [](const auto& a, const auto& b) { return a.first > b.first; });
  std::vector<const ReferencePage*> result;
  for (const auto& [score, page] : scored) result.push_back(page);
  return result;
}

const ReferencePage* ReferencePageForWord(const QString& raw_word) {
  const QString word = raw_word.trimmed().toLower();
  if (word.isEmpty()) return nullptr;
  static const std::map<QString, QString> kWords = {
      {"neqsim", "nqs"},       {"qubits", "qubits"},     {"init", "qubits"},
      {"zero", "qubits"},      {"one", "qubits"},        {"plus", "qubits"},
      {"minus", "qubits"},     {"random", "qubits"},     {"const", "const"},
      {"gate", "gate"},        {"unitary", "unitary"},   {"circuit", "circuit"},
      {"barrier", "circuit"},  {"for", "for"},           {"in", "for"},
      {"int", "for"},          {"pause", "pause"},       {"expect", "expect"},
      {"measure", "measure"},  {"shots", "measure"},     {"observe", "observe"},
      {"problem", "problem"},  {"ising", "problem"},     {"maxcut", "problem"},
      {"qubo", "problem"},     {"partition", "problem"}, {"spinglass", "problem"},
      {"field", "problem"},    {"fields", "problem"},    {"coupling", "problem"},
      {"offset", "problem"},   {"edge", "problem"},      {"edges", "problem"},
      {"entry", "problem"},    {"matrix", "problem"},    {"numbers", "problem"},
      {"spins", "problem"},    {"anneal", "anneal"},     {"time", "anneal"},
      {"steps", "anneal"},     {"trotter", "anneal"},    {"pause_every", "anneal"},
      {"steps_per_unit_time", "anneal"}, {"a", "anneal"}, {"b", "anneal"},
      {"sweep", "sweep"},      {"statistics", "statistics"}, {"over", "statistics"},
      {"run", "run"},          {"seed", "run"},          {"threads", "run"},
      {"backend", "run"},      {"fusion", "run"},        {"report", "report"},
      {"ctrl", "gates"},       {"inv", "gates"},         {"openqasm", "openqasm"},
      {"qreg", "openqasm"},    {"creg", "openqasm"},     {"include", "openqasm"},
      {"qubit", "openqasm"},   {"pi", "expressions"},    {"tau", "expressions"},
      {"e", "expressions"},    {"im", "expressions"},    {"piecewise", "expressions"},
  };
  static const QStringList kFunctions = {
      "sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh", "exp", "log", "ln",
      "sqrt", "abs", "real", "imag", "conj", "min", "max", "floor", "ceil", "round", "pow"};
  const auto found = kWords.find(word);
  if (found != kWords.end()) return FindPage(found->second, 5);
  if (kFunctions.contains(word)) return FindPage(QStringLiteral("expressions"), 5);
  for (const std::string& gate : GateNames()) {
    if (word == QString::fromStdString(gate)) return FindPage(QStringLiteral("gates"), 5);
  }
  for (const char* metric : {"success_probability", "expected_energy", "ground_energy",
                             "approximation_ratio", "tts99", "most_likely_energy",
                             "most_likely_probability", "norm_drift", "seconds"}) {
    if (word == QLatin1String(metric)) return FindPage(QStringLiteral("metrics"), 7);
  }
  return FindPage(word);
}

// ----------------------------------------------------------- ReferenceWindow

ReferenceWindow::ReferenceWindow(QWidget* parent) : QWidget(parent, Qt::Window) {
  setWindowTitle(QStringLiteral("neQsim Reference Manual"));
  resize(1050, 760);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(6, 6, 6, 6);

  auto* bar = new QHBoxLayout;
  back_ = new QToolButton(this);
  back_->setText(QStringLiteral("◀"));
  back_->setToolTip(QStringLiteral("Back (Alt+Left)"));
  back_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
  forward_ = new QToolButton(this);
  forward_->setText(QStringLiteral("▶"));
  forward_->setToolTip(QStringLiteral("Forward (Alt+Right)"));
  forward_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Right));
  search_ = new QLineEdit(this);
  search_->setPlaceholderText(QStringLiteral("Search the manual: a keyword, a gate, a metric, a "
                                             "word such as \"seed\" or \"entanglement\"…"));
  search_->setClearButtonEnabled(true);
  bar->addWidget(back_);
  bar->addWidget(forward_);
  bar->addWidget(search_, 1);
  // A button too, not only the window manager's (tiling ones such as i3
  // draw none) or Esc.
  auto* close_button = new QToolButton(this);
  close_button->setText(QStringLiteral("Close"));
  close_button->setToolTip(QStringLiteral("Close the reference manual (Esc)"));
  connect(close_button, &QToolButton::clicked, this, &QWidget::close);
  bar->addWidget(close_button);
  layout->addLayout(bar);

  auto* splitter = new QSplitter(Qt::Horizontal, this);

  splitter->setChildrenCollapsible(false);  // Panes shrink to a minimum, never vanish.
  list_ = new QListWidget(splitter);
  list_->setMinimumWidth(240);
  list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  list_->setTextElideMode(Qt::ElideRight);
  browser_ = new QTextBrowser(splitter);
  browser_->setOpenLinks(false);
  browser_->document()->setDocumentMargin(18);
  splitter->addWidget(list_);
  splitter->addWidget(browser_);
  splitter->setStretchFactor(0, 0);
  splitter->setStretchFactor(1, 1);
  splitter->setSizes({300, 750});
  layout->addWidget(splitter, 1);
  status_ = new QLabel(this);
  status_->setStyleSheet(QStringLiteral("color: #666;"));
  layout->addWidget(status_);

  connect(search_, &QLineEdit::textChanged, this, &ReferenceWindow::Search);
  connect(search_, &QLineEdit::returnPressed, this, [this] {
    if (list_->count() > 0) {
      for (int i = 0; i < list_->count(); ++i) {
        if (list_->item(i)->data(kPageRole).isValid()) {
          list_->setCurrentRow(i);
          break;
        }
      }
    }
  });
  connect(list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
    if (!item || !item->data(kPageRole).isValid()) return;
    const int index = item->data(kPageRole).toInt();
    Display(&ReferencePages()[static_cast<std::size_t>(index)], true);
  });
  connect(browser_, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
    const QString target = url.toString();
    if (target.startsWith(QStringLiteral("page:"))) ShowPage(target.mid(5));
  });
  connect(back_, &QToolButton::clicked, this, [this] {
    if (history_index_ > 0) Display(history_[static_cast<std::size_t>(--history_index_)], false);
  });
  connect(forward_, &QToolButton::clicked, this, [this] {
    if (history_index_ + 1 < static_cast<int>(history_.size())) {
      Display(history_[static_cast<std::size_t>(++history_index_)], false);
    }
  });
  auto* find = new QShortcut(QKeySequence::Find, this);
  connect(find, &QShortcut::activated, this, [this] {
    search_->setFocus();
    search_->selectAll();
  });
  auto* close = new QShortcut(QKeySequence(Qt::Key_Escape), this);
  connect(close, &QShortcut::activated, this, &QWidget::close);

  FillList();
  ShowPage(QStringLiteral("neqsim-studio"));
}

void ReferenceWindow::FillList() {
  const QSignalBlocker blocker(list_);
  list_->clear();
  const QString query = search_->text().simplified();
  const auto& pages = ReferencePages();
  auto add_page = [&](const ReferencePage* page) {
    auto* item = new QListWidgetItem(QStringLiteral("%1  %2").arg(page->Title(), page->summary), list_);
    item->setData(kPageRole, static_cast<int>(page - pages.data()));
    item->setToolTip(page->summary);
    if (page == current_) list_->setCurrentItem(item);
  };
  auto add_heading = [&](const QString& text) {
    auto* item = new QListWidgetItem(text, list_);
    QFont font = item->font();
    font.setBold(true);
    item->setFont(font);
    item->setFlags(Qt::NoItemFlags);
    item->setForeground(QColor(60, 60, 60));
  };
  if (query.isEmpty()) {
    int section = 0;
    for (const ReferencePage& page : pages) {
      if (page.section != section) {
        section = page.section;
        add_heading(QStringLiteral("%1   %2").arg(section).arg(SectionTitle(section)));
      }
      add_page(&page);
    }
    status_->setText(QStringLiteral("%1 pages. Type in the search box to find every page that "
                                    "mentions a word; Enter opens the best match.")
                         .arg(pages.size()));
    return;
  }
  const std::vector<const ReferencePage*> found = SearchReference(query);
  add_heading(found.empty() ? QStringLiteral("No page mentions “%1”").arg(query)
                            : QStringLiteral("%1 page%2 for “%3”")
                                  .arg(found.size())
                                  .arg(found.size() == 1 ? "" : "s")
                                  .arg(query));
  for (const ReferencePage* page : found) add_page(page);
  status_->setText(found.empty() ? QStringLiteral("Try a shorter or different word.")
                                 : QStringLiteral("Matches are highlighted in the page."));
}

void ReferenceWindow::Search(const QString& query) {
  if (search_->text() != query) {
    search_->setText(query);  // Calls back here through textChanged.
    return;
  }
  FillList();
  // Show the best match unless the page in view is one of the matches.
  const std::vector<const ReferencePage*> found = SearchReference(query);
  if (!found.empty() && std::find(found.begin(), found.end(), current_) == found.end()) {
    Display(found.front(), true);
    return;
  }
  HighlightMatches();
}

bool ReferenceWindow::ShowPage(const QString& raw_name) {
  QString name = raw_name.trimmed();
  int section = 0;
  static const QRegularExpression with_section(QStringLiteral("^(.+?)[.(]([157])\\)?$"));
  const QRegularExpressionMatch match = with_section.match(name);
  if (match.hasMatch()) {
    name = match.captured(1);
    section = match.captured(2).toInt();
  }
  const ReferencePage* page = FindPage(name, section);
  if (!page) return false;
  Display(page, true);
  return true;
}

void ReferenceWindow::Display(const ReferencePage* page, bool record_history) {
  if (!page) return;
  current_ = page;
  if (record_history && (history_index_ < 0 || history_[static_cast<std::size_t>(history_index_)] != page)) {
    history_.resize(static_cast<std::size_t>(history_index_ + 1));
    history_.push_back(page);
    history_index_ = static_cast<int>(history_.size()) - 1;
  }
  back_->setEnabled(history_index_ > 0);
  forward_->setEnabled(history_index_ + 1 < static_cast<int>(history_.size()));
  browser_->setHtml(ReferencePageHtml(*page));
  setWindowTitle(QStringLiteral("%1 — neQsim Reference Manual").arg(page->Title()));
  // Keep the list's selection on the page shown.
  const QSignalBlocker blocker(list_);
  const auto index = static_cast<int>(page - ReferencePages().data());
  for (int i = 0; i < list_->count(); ++i) {
    if (list_->item(i)->data(kPageRole).isValid() && list_->item(i)->data(kPageRole).toInt() == index) {
      list_->setCurrentRow(i);
      break;
    }
  }
  HighlightMatches();
}

void ReferenceWindow::HighlightMatches() {
  QList<QTextEdit::ExtraSelection> selections;
  const QStringList words = search_->text().simplified().split(' ', Qt::SkipEmptyParts);
  QTextCursor first;
  for (const QString& word : words) {
    QTextCursor cursor(browser_->document());
    while (true) {
      cursor = browser_->document()->find(word, cursor);
      if (cursor.isNull()) break;
      QTextEdit::ExtraSelection selection;
      selection.cursor = cursor;
      selection.format.setBackground(QColor(255, 226, 120));
      selections << selection;
      if (first.isNull() || cursor.position() < first.position()) first = cursor;
    }
  }
  browser_->setExtraSelections(selections);
  if (!first.isNull()) {
    QTextCursor visible(first);
    visible.clearSelection();
    browser_->setTextCursor(visible);
    browser_->ensureCursorVisible();
  } else {
    browser_->moveCursor(QTextCursor::Start);
  }
}

}  // namespace neqsim::gui
