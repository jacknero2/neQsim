// The experiment editor: a plain-text editor with line numbers, syntax
// highlighting for .nqs and OpenQASM, errors underlined where the parser
// or builder reports them, and completion of keywords, gates and
// functions.
#ifndef NEQSIM_GUI_CODE_EDITOR_H_
#define NEQSIM_GUI_CODE_EDITOR_H_

#include <vector>

#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>

#include "app/experiment.h"

class QCompleter;

namespace neqsim::gui {

class SyntaxHighlighter : public QSyntaxHighlighter {
  Q_OBJECT

 public:
  explicit SyntaxHighlighter(QTextDocument* document);

 protected:
  void highlightBlock(const QString& text) override;

 private:
  struct Rule {
    QRegularExpression pattern;
    QTextCharFormat format;
  };
  std::vector<Rule> rules_;
  QTextCharFormat comment_format_;
  QTextCharFormat string_format_;
};

class CodeEditor : public QPlainTextEdit {
  Q_OBJECT

 public:
  explicit CodeEditor(QWidget* parent = nullptr);

  // Underlines each diagnostic (errors red, warnings amber); hovering
  // shows its message.
  void SetDiagnostics(std::vector<Diagnostic> diagnostics);

  // Marks the source of the operations selected in the diagram (1-based
  // line and column; `length` characters). An empty list clears it.
  struct Span {
    SourceLocation location;
    int length = 1;
  };
  void SetLinkedSpans(std::vector<Span> spans);

  // Moves the cursor to a location and shows it.
  void GoTo(SourceLocation location);

  // Position of a 1-based line and column in the document.
  int PositionOf(SourceLocation location) const;

  // Line and column of the cursor, 1-based.
  SourceLocation CursorLocation() const;

  int LineNumberAreaWidth() const;
  void PaintLineNumbers(QPaintEvent* event);

 Q_SIGNALS:
  void CursorMoved(neqsim::SourceLocation location);

 protected:
  void resizeEvent(QResizeEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  bool event(QEvent* event) override;

 private:
  void UpdateLineNumberAreaWidth();
  void UpdateLineNumberArea(const QRect& rect, int dy);
  void RefreshSelections();
  void InsertCompletion(const QString& completion);
  QString WordBeforeCursor() const;

  QWidget* line_number_area_;
  SyntaxHighlighter* highlighter_;
  QCompleter* completer_;
  std::vector<Diagnostic> diagnostics_;
  std::vector<Span> linked_spans_;
};

}  // namespace neqsim::gui

#endif  // NEQSIM_GUI_CODE_EDITOR_H_
