// Tokenizer for experiment files (.nqs) and OpenQASM 2/3 files.
//
// Statements end at a newline or a semicolon, so both
//
//   h q[0]
//   h q[0];
//
// are one statement. Inside parentheses and brackets newlines are ignored,
// so long argument lists can wrap. Comments run from '#' or '//' to the end
// of the line, or between '/*' and '*/'.

#ifndef NEQSIM_APP_LEXER_H_
#define NEQSIM_APP_LEXER_H_

#include <stdexcept>
#include <string>
#include <vector>

namespace neqsim {

// 1-based line and column of a character in the source text.
struct SourceLocation {
  int line = 0;
  int column = 0;
};

// A problem found in an experiment file, reported to the user in place.
class ParseError : public std::runtime_error {
 public:
  ParseError(const std::string& message, SourceLocation location)
      : std::runtime_error(message), location_(location) {}
  SourceLocation location() const { return location_; }

 private:
  SourceLocation location_;
};

enum class TokenKind {
  kIdentifier,  // h, q, rz, pi, field
  kNumber,      // 3, 0.5, 1e-3, 2im (imaginary when `imaginary` is set)
  kString,      // "graphs/ring.txt" (text holds the contents, unquoted)
  kKet,         // |0+1-> (text holds the characters between | and >)
  kSymbol,      // { } ( ) [ ] , : = + - * / ^ ** @ -> < >
  kEndOfStatement,  // A newline or ';'
  kEndOfFile,
};

struct Token {
  TokenKind kind = TokenKind::kEndOfFile;
  std::string text;
  double number = 0.0;     // kNumber only.
  bool imaginary = false;  // kNumber with an 'im' suffix.
  SourceLocation location;
  int length = 0;  // Characters in the source, for error underlines.
};

// Splits `source` into tokens. Consecutive end-of-statement tokens are
// merged into one. Throws ParseError on an unknown character or an
// unterminated string or comment.
std::vector<Token> Tokenize(const std::string& source);

}  // namespace neqsim

#endif  // NEQSIM_APP_LEXER_H_
