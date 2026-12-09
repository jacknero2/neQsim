#include "gui/code_editor.h"

#include <algorithm>
#include <set>

#include <QAbstractItemView>
#include <QCompleter>
#include <QFontDatabase>
#include <QHelpEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStringListModel>
#include <QTextBlock>
#include <QToolTip>

#include "app/builder.h"
#include "app/expression.h"
#include "app/parser.h"

namespace neqsim::gui {

namespace {

class LineNumberArea : public QWidget {
 public:
  explicit LineNumberArea(CodeEditor* editor)
      : QWidget(editor), editor_(editor) {}
  QSize sizeHint() const override {
    return QSize(editor_->LineNumberAreaWidth(), 0);
  }

 protected:
  void paintEvent(QPaintEvent* event) override {
    editor_->PaintLineNumbers(event);
  }

 private:
  CodeEditor* editor_;
};

QString WordAlternatives(const std::vector<std::string>& words) {
  QStringList escaped;
  for (const std::string& word : words) {
    escaped << QRegularExpression::escape(QString::fromStdString(word));
  }
  // Longest first, so "cx" does not hide "cswap".
  std::sort(escaped.begin(), escaped.end(),
            [](const QString& a, const QString& b) { return a.size() > b.size(); });
  return escaped.join('|');
}

QTextCharFormat Format(const QColor& color, bool bold = false,
                       bool italic = false) {
  QTextCharFormat format;
  format.setForeground(color);
  if (bold) format.setFontWeight(QFont::Bold);
  format.setFontItalic(italic);
  return format;
}

}  // namespace

SyntaxHighlighter::SyntaxHighlighter(QTextDocument* document)
    : QSyntaxHighlighter(document) {
  auto add = [this](const QString& pattern, const QTextCharFormat& format,
                    bool case_insensitive = false) {
    QRegularExpression expression(pattern);
    if (case_insensitive) {
      expression.setPatternOptions(QRegularExpression::CaseInsensitiveOption);
    }
    rules_.push_back({expression, format});
  };
  add(QStringLiteral("\\b-?[0-9]+(\\.[0-9]*)?([eE][-+]?[0-9]+)?(im)?\\b"),
      Format(QColor(0x9C, 0x4F, 0x00)));
  add(QStringLiteral("\\b(") + WordAlternatives(BuiltInFunctionNames()) +
          QStringLiteral(")(?=\\s*\\()"),
      Format(QColor(0x80, 0x3C, 0xA0)));
  add(QStringLiteral("\\b(") + WordAlternatives(GateNames()) +
          QStringLiteral(")\\b"),
      Format(QColor(0x00, 0x7A, 0x7A), true), true);
  add(QStringLiteral("\\b(") + WordAlternatives(KeywordNames()) +
          QStringLiteral(")\\b"),
      Format(QColor(0x1F, 0x4E, 0xB4), true));
  add(QStringLiteral("\\b(OPENQASM|include|qreg|creg|qubit|bit|ctrl|negctrl|inv|pow)\\b"),
      Format(QColor(0x1F, 0x4E, 0xB4), true));
  add(QStringLiteral("\\b(pi|tau|e|im)\\b|π|τ"), Format(QColor(0x9C, 0x4F, 0x00), false, true));
  add(QStringLiteral("\\b[IXYZ][0-9]+\\b"), Format(QColor(0xB0, 0x30, 0x60), true));
  add(QStringLiteral("\\|[01+\\-]+>"), Format(QColor(0x00, 0x60, 0x30), true));
  comment_format_ = Format(QColor(0x6A, 0x73, 0x7D), false, true);
  string_format_ = Format(QColor(0x2E, 0x7D, 0x32));
}

void SyntaxHighlighter::highlightBlock(const QString& text) {
  for (const Rule& rule : rules_) {
    auto matches = rule.pattern.globalMatch(text);
    while (matches.hasNext()) {
      const auto match = matches.next();
      setFormat(static_cast<int>(match.capturedStart()),
                static_cast<int>(match.capturedLength()), rule.format);
    }
  }

  // Strings and comments override everything else; /* */ spans lines.
  setCurrentBlockState(0);
  int index = 0;
  if (previousBlockState() == 1) {
    const int end = static_cast<int>(text.indexOf(QStringLiteral("*/")));
    if (end < 0) {
      setFormat(0, static_cast<int>(text.size()), comment_format_);
      setCurrentBlockState(1);
      return;
    }
    setFormat(0, end + 2, comment_format_);
    index = end + 2;
  }
  while (index < text.size()) {
    const QChar character = text[index];
    if (character == '"') {
      int end = static_cast<int>(text.indexOf('"', index + 1));
      if (end < 0) end = static_cast<int>(text.size()) - 1;
      setFormat(index, end - index + 1, string_format_);
      index = end + 1;
    } else if (character == '#' ||
               (character == '/' && index + 1 < text.size() && text[index + 1] == '/')) {
      setFormat(index, static_cast<int>(text.size()) - index, comment_format_);
      return;
    } else if (character == '/' && index + 1 < text.size() && text[index + 1] == '*') {
      const int end = static_cast<int>(text.indexOf(QStringLiteral("*/"), index + 2));
      if (end < 0) {
        setFormat(index, static_cast<int>(text.size()) - index, comment_format_);
        setCurrentBlockState(1);
        return;
      }
      setFormat(index, end + 2 - index, comment_format_);
      index = end + 2;
    } else {
      ++index;
    }
  }
}

CodeEditor::CodeEditor(QWidget* parent)
    : QPlainTextEdit(parent),
      line_number_area_(new LineNumberArea(this)),
      highlighter_(new SyntaxHighlighter(document())),
      completer_(new QCompleter(this)) {
  QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  font.setPointSize(std::max(font.pointSize(), 11));
  setFont(font);
  setTabStopDistance(fontMetrics().horizontalAdvance(' ') * 2);
  // Long lines wrap at the edge, between words, so nothing is hidden past
  // it (View > Wrap long lines turns this off).
  setLineWrapMode(QPlainTextEdit::WidgetWidth);
  setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
  setMouseTracking(true);

  std::set<QString> words;
  for (const std::string& word : KeywordNames()) words.insert(QString::fromStdString(word));
  for (const std::string& word : GateNames()) words.insert(QString::fromStdString(word));
  for (const std::string& word : BuiltInFunctionNames()) {
    words.insert(QString::fromStdString(word));
  }
  QStringList list(words.begin(), words.end());
  completer_->setModel(new QStringListModel(list, completer_));
  completer_->setCaseSensitivity(Qt::CaseInsensitive);
  completer_->setModelSorting(QCompleter::CaseInsensitivelySortedModel);
  completer_->setWidget(this);
  completer_->setCompletionMode(QCompleter::PopupCompletion);
  connect(completer_, qOverload<const QString&>(&QCompleter::activated), this,
          &CodeEditor::InsertCompletion);

  connect(this, &QPlainTextEdit::blockCountChanged, this,
          &CodeEditor::UpdateLineNumberAreaWidth);
  connect(this, &QPlainTextEdit::updateRequest, this,
          &CodeEditor::UpdateLineNumberArea);
  connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] {
    RefreshSelections();
    Q_EMIT CursorMoved(CursorLocation());
  });
  UpdateLineNumberAreaWidth();
  RefreshSelections();
}

int CodeEditor::LineNumberAreaWidth() const {
  int digits = 1;
  for (int count = std::max(1, blockCount()); count >= 10; count /= 10) ++digits;
  return 14 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * std::max(3, digits);
}

void CodeEditor::UpdateLineNumberAreaWidth() {
  setViewportMargins(LineNumberAreaWidth(), 0, 0, 0);
}

void CodeEditor::UpdateLineNumberArea(const QRect& rect, int dy) {
  if (dy != 0) {
    line_number_area_->scroll(0, dy);
  } else {
    line_number_area_->update(0, rect.y(), line_number_area_->width(), rect.height());
  }
  if (rect.contains(viewport()->rect())) UpdateLineNumberAreaWidth();
}

void CodeEditor::resizeEvent(QResizeEvent* event) {
  QPlainTextEdit::resizeEvent(event);
  const QRect contents = contentsRect();
  line_number_area_->setGeometry(
      QRect(contents.left(), contents.top(), LineNumberAreaWidth(), contents.height()));
}

void CodeEditor::PaintLineNumbers(QPaintEvent* event) {
  QPainter painter(line_number_area_);
  painter.fillRect(event->rect(), QColor(246, 246, 246));
  std::set<int> error_lines;
  std::set<int> warning_lines;
  for (const Diagnostic& diagnostic : diagnostics_) {
    (diagnostic.severity == Diagnostic::Severity::kError ? error_lines : warning_lines)
        .insert(diagnostic.location.line);
  }
  QTextBlock block = firstVisibleBlock();
  int number = block.blockNumber() + 1;
  int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
  int bottom = top + qRound(blockBoundingRect(block).height());
  const int current = textCursor().blockNumber() + 1;
  while (block.isValid() && top <= event->rect().bottom()) {
    if (block.isVisible() && bottom >= event->rect().top()) {
      if (error_lines.count(number) || warning_lines.count(number)) {
        painter.fillRect(0, top, 4, bottom - top,
                         error_lines.count(number) ? QColor(200, 30, 30)
                                                   : QColor(220, 150, 0));
      }
      painter.setPen(number == current ? QColor(40, 40, 40) : QColor(150, 150, 150));
      painter.drawText(0, top, line_number_area_->width() - 6, fontMetrics().height(),
                       Qt::AlignRight, QString::number(number));
    }
    block = block.next();
    top = bottom;
    bottom = top + qRound(blockBoundingRect(block).height());
    ++number;
  }
}

int CodeEditor::PositionOf(SourceLocation location) const {
  const QTextBlock block = document()->findBlockByNumber(std::max(0, location.line - 1));
  if (!block.isValid()) return document()->characterCount() - 1;
  const int column = std::clamp(location.column - 1, 0,
                                std::max(0, static_cast<int>(block.length()) - 1));
  return block.position() + column;
}

SourceLocation CodeEditor::CursorLocation() const {
  const QTextCursor cursor = textCursor();
  return SourceLocation{cursor.blockNumber() + 1, cursor.positionInBlock() + 1};
}

void CodeEditor::GoTo(SourceLocation location) {
  QTextCursor cursor = textCursor();
  cursor.setPosition(PositionOf(location));
  setTextCursor(cursor);
  centerCursor();
  setFocus();
}

void CodeEditor::SetDiagnostics(std::vector<Diagnostic> diagnostics) {
  diagnostics_ = std::move(diagnostics);
  RefreshSelections();
  line_number_area_->update();
}

void CodeEditor::SetLinkedSpans(std::vector<Span> spans) {
  linked_spans_ = std::move(spans);
  RefreshSelections();
}

void CodeEditor::RefreshSelections() {
  QList<QTextEdit::ExtraSelection> selections;
  QTextEdit::ExtraSelection current_line;
  current_line.format.setBackground(QColor(246, 248, 252));
  current_line.format.setProperty(QTextFormat::FullWidthSelection, true);
  current_line.cursor = textCursor();
  current_line.cursor.clearSelection();
  selections.append(current_line);

  for (const Span& span : linked_spans_) {
    QTextEdit::ExtraSelection selection;
    selection.format.setBackground(QColor(255, 236, 170));
    selection.cursor = QTextCursor(document());
    // Positions past the end of the text (an empty file, a stale span)
    // are clamped to it.
    const int last = document()->characterCount() - 1;
    selection.cursor.setPosition(std::min(PositionOf(span.location), last));
    selection.cursor.setPosition(std::min(PositionOf(span.location) + std::max(1, span.length), last),
                                 QTextCursor::KeepAnchor);
    selections.append(selection);
  }
  for (const Diagnostic& diagnostic : diagnostics_) {
    QTextEdit::ExtraSelection selection;
    selection.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
    selection.format.setUnderlineColor(diagnostic.severity == Diagnostic::Severity::kError
                                           ? QColor(220, 20, 20)
                                           : QColor(230, 160, 0));
    selection.cursor = QTextCursor(document());
    const int start = PositionOf(diagnostic.location);
    selection.cursor.setPosition(start);
    QTextCursor end = selection.cursor;
    end.movePosition(QTextCursor::EndOfBlock);
    const int length = std::max(1, diagnostic.length);
    const int stop = std::min({start + length, std::max(start + 1, end.position()),
                               document()->characterCount() - 1});
    selection.cursor.setPosition(stop, QTextCursor::KeepAnchor);
    selections.append(selection);
  }
  setExtraSelections(selections);
}

bool CodeEditor::event(QEvent* event) {
  if (event->type() == QEvent::ToolTip) {
    auto* help = static_cast<QHelpEvent*>(event);
    const QPoint position = viewport()->mapFromGlobal(help->globalPos());
    const QTextCursor cursor = cursorForPosition(position);
    const int line = cursor.blockNumber() + 1;
    const int column = cursor.positionInBlock() + 1;
    QStringList messages;
    for (const Diagnostic& diagnostic : diagnostics_) {
      if (diagnostic.location.line != line) continue;
      const int start = diagnostic.location.column;
      if (column + 1 >= start && column <= start + std::max(1, diagnostic.length) + 1) {
        messages << (diagnostic.severity == Diagnostic::Severity::kError
                         ? QStringLiteral("Error: ")
                         : QStringLiteral("Warning: ")) +
                        QString::fromStdString(diagnostic.message);
      }
    }
    if (messages.isEmpty()) {
      QToolTip::hideText();
      event->ignore();
    } else {
      QToolTip::showText(help->globalPos(), messages.join('\n'), this);
    }
    return true;
  }
  return QPlainTextEdit::event(event);
}

QString CodeEditor::WordBeforeCursor() const {
  QTextCursor cursor = textCursor();
  const QString line = cursor.block().text().left(cursor.positionInBlock());
  int start = static_cast<int>(line.size());
  while (start > 0 && (line[start - 1].isLetterOrNumber() || line[start - 1] == '_')) {
    --start;
  }
  return line.mid(start);
}

void CodeEditor::InsertCompletion(const QString& completion) {
  QTextCursor cursor = textCursor();
  const int typed = static_cast<int>(completer_->completionPrefix().size());
  cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, typed);
  cursor.insertText(completion);
  setTextCursor(cursor);
}

void CodeEditor::keyPressEvent(QKeyEvent* event) {
  if (completer_->popup()->isVisible()) {
    switch (event->key()) {
      case Qt::Key_Enter:
      case Qt::Key_Return:
      case Qt::Key_Escape:
      case Qt::Key_Tab:
      case Qt::Key_Backtab:
        event->ignore();
        return;
      default:
        break;
    }
  }

  const bool completion_shortcut =
      event->key() == Qt::Key_Space && (event->modifiers() & Qt::ControlModifier);
  if (!completion_shortcut) {
    if (event->key() == Qt::Key_Tab && event->modifiers() == Qt::NoModifier) {
      textCursor().insertText(QStringLiteral("  "));
      return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
      // Keep the indentation, one level deeper after an opening brace.
      const QString line = textCursor().block().text().left(textCursor().positionInBlock());
      QString indent;
      for (const QChar character : line) {
        if (character != ' ' && character != '\t') break;
        indent += character;
      }
      if (line.trimmed().endsWith('{')) indent += QStringLiteral("  ");
      textCursor().insertText('\n' + indent);
      ensureCursorVisible();
      return;
    }
    if (event->text() == QStringLiteral("}")) {
      QTextCursor cursor = textCursor();
      const QString before = cursor.block().text().left(cursor.positionInBlock());
      if (!before.isEmpty() && before.trimmed().isEmpty() && before.size() >= 2) {
        cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, 2);
        cursor.removeSelectedText();
      }
    }
    QPlainTextEdit::keyPressEvent(event);
  }

  const QString prefix = WordBeforeCursor();
  const bool typing_word =
      !event->text().isEmpty() && (event->text()[0].isLetterOrNumber() || event->text() == "_");
  if (!completion_shortcut && (!typing_word || prefix.size() < 2)) {
    completer_->popup()->hide();
    return;
  }
  if (prefix != completer_->completionPrefix()) {
    completer_->setCompletionPrefix(prefix);
    completer_->popup()->setCurrentIndex(completer_->completionModel()->index(0, 0));
  }
  if (completer_->completionCount() == 0 ||
      (completer_->completionCount() == 1 &&
       completer_->currentCompletion().compare(prefix, Qt::CaseInsensitive) == 0)) {
    completer_->popup()->hide();
    return;
  }
  QRect rectangle = cursorRect();
  rectangle.setWidth(completer_->popup()->sizeHintForColumn(0) +
                     completer_->popup()->verticalScrollBar()->sizeHint().width() + 8);
  completer_->complete(rectangle);
}

}  // namespace neqsim::gui
