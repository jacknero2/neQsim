#include "app/lexer.h"

#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

namespace neqsim {

namespace {

bool IsIdentifierStart(char character) {
  return std::isalpha(static_cast<unsigned char>(character)) ||
         character == '_' || static_cast<unsigned char>(character) >= 0x80;
}

bool IsIdentifierPart(char character) {
  return IsIdentifierStart(character) ||
         std::isdigit(static_cast<unsigned char>(character));
}

bool IsDigit(char character) {
  return std::isdigit(static_cast<unsigned char>(character)) != 0;
}

class Lexer {
 public:
  explicit Lexer(const std::string& source) : source_(source) {}

  std::vector<Token> Run() {
    while (position_ < source_.size()) {
      const char character = source_[position_];
      if (character == '\n') {
        if (nesting_ == 0) EmitEndOfStatement();
        Advance();
      } else if (character == ' ' || character == '\t' || character == '\r') {
        Advance();
      } else if (character == '#' || StartsWith("//")) {
        while (position_ < source_.size() && source_[position_] != '\n') {
          Advance();
        }
      } else if (StartsWith("/*")) {
        SkipBlockComment();
      } else if (character == ';') {
        EmitEndOfStatement();
        Advance();
      } else if (IsDigit(character) ||
                 (character == '.' && position_ + 1 < source_.size() &&
                  IsDigit(source_[position_ + 1]))) {
        ReadNumber();
      } else if (IsIdentifierStart(character)) {
        ReadIdentifier();
      } else if (character == '"') {
        ReadString();
      } else if (character == '|' && TryReadKet()) {
        // Read.
      } else {
        ReadSymbol();
      }
    }
    EmitEndOfStatement();
    Token end;
    end.kind = TokenKind::kEndOfFile;
    end.location = Here();
    tokens_.push_back(end);
    return tokens_;
  }

 private:
  SourceLocation Here() const { return {line_, column_}; }

  bool StartsWith(const char* prefix) const {
    return source_.compare(position_, std::char_traits<char>::length(prefix),
                           prefix) == 0;
  }

  void Advance() {
    if (source_[position_] == '\n') {
      ++line_;
      column_ = 1;
    } else if ((static_cast<unsigned char>(source_[position_]) & 0xC0) !=
               0x80) {
      ++column_;  // Count characters, not UTF-8 continuation bytes.
    }
    ++position_;
  }

  void Emit(TokenKind kind, std::string text, SourceLocation start,
            int length) {
    Token token;
    token.kind = kind;
    token.text = std::move(text);
    token.location = start;
    token.length = length;
    tokens_.push_back(std::move(token));
  }

  void EmitEndOfStatement() {
    if (tokens_.empty() ||
        tokens_.back().kind == TokenKind::kEndOfStatement) {
      return;
    }
    Emit(TokenKind::kEndOfStatement, "", Here(), 1);
  }

  void SkipBlockComment() {
    const SourceLocation start = Here();
    Advance();
    Advance();
    while (position_ < source_.size() && !StartsWith("*/")) Advance();
    if (position_ >= source_.size()) {
      throw ParseError("This comment is never closed with */", start);
    }
    Advance();
    Advance();
  }

  void ReadNumber() {
    const SourceLocation start = Here();
    const std::size_t begin = position_;
    while (position_ < source_.size() &&
           (IsDigit(source_[position_]) || source_[position_] == '.')) {
      Advance();
    }
    if (position_ < source_.size() &&
        (source_[position_] == 'e' || source_[position_] == 'E')) {
      const std::size_t save_position = position_;
      const int save_column = column_;
      Advance();
      if (position_ < source_.size() &&
          (source_[position_] == '+' || source_[position_] == '-')) {
        Advance();
      }
      if (position_ < source_.size() && IsDigit(source_[position_])) {
        while (position_ < source_.size() && IsDigit(source_[position_])) {
          Advance();
        }
      } else {
        position_ = save_position;  // Not an exponent after all.
        column_ = save_column;
      }
    }
    const std::string text = source_.substr(begin, position_ - begin);
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == nullptr || *end != '\0') {
      throw ParseError("'" + text + "' is not a valid number", start);
    }
    Token token;
    token.kind = TokenKind::kNumber;
    token.text = text;
    token.number = value;
    token.location = start;
    if (StartsWith("im") &&
        (position_ + 2 >= source_.size() ||
         !IsIdentifierPart(source_[position_ + 2]))) {
      token.imaginary = true;
      token.text += "im";
      Advance();
      Advance();
    }
    token.length = static_cast<int>(token.text.size());
    tokens_.push_back(std::move(token));
  }

  void ReadIdentifier() {
    const SourceLocation start = Here();
    const std::size_t begin = position_;
    while (position_ < source_.size() && IsIdentifierPart(source_[position_])) {
      Advance();
    }
    std::string text = source_.substr(begin, position_ - begin);
    const int length = column_ - start.column;
    Emit(TokenKind::kIdentifier, std::move(text), start, length);
  }

  void ReadString() {
    const SourceLocation start = Here();
    Advance();
    std::string text;
    while (position_ < source_.size() && source_[position_] != '"') {
      if (source_[position_] == '\n') {
        throw ParseError("This string is not closed before the line ends",
                         start);
      }
      text += source_[position_];
      Advance();
    }
    if (position_ >= source_.size()) {
      throw ParseError("This string is never closed", start);
    }
    Advance();
    const int length = column_ - start.column;
    Emit(TokenKind::kString, std::move(text), start, length);
  }

  // A ket such as |0+1-> : '|', then only 0 1 + - characters, then '>'.
  bool TryReadKet() {
    std::size_t end = position_ + 1;
    while (end < source_.size() &&
           (source_[end] == '0' || source_[end] == '1' ||
            source_[end] == '+' || source_[end] == '-')) {
      ++end;
    }
    if (end == position_ + 1 || end >= source_.size() || source_[end] != '>') {
      return false;
    }
    const SourceLocation start = Here();
    std::string text = source_.substr(position_ + 1, end - position_ - 1);
    const int length = static_cast<int>(text.size()) + 2;  // With | and >.
    while (position_ <= end) Advance();
    Emit(TokenKind::kKet, std::move(text), start, length);
    return true;
  }

  void ReadSymbol() {
    const SourceLocation start = Here();
    static const char* const kTwoCharacter[] = {"**", "->"};
    for (const char* symbol : kTwoCharacter) {
      if (StartsWith(symbol)) {
        Advance();
        Advance();
        Emit(TokenKind::kSymbol, symbol, start, 2);
        return;
      }
    }
    const char character = source_[position_];
    static const std::string kSingle = "{}()[],:=+-*/^@<>";
    if (kSingle.find(character) == std::string::npos) {
      throw ParseError(std::string("Unexpected character '") + character + "'",
                       start);
    }
    if (character == '(' || character == '[') ++nesting_;
    if ((character == ')' || character == ']') && nesting_ > 0) --nesting_;
    Advance();
    Emit(TokenKind::kSymbol, std::string(1, character), start, 1);
  }

  const std::string& source_;
  std::size_t position_ = 0;
  int line_ = 1;
  int column_ = 1;
  int nesting_ = 0;  // Open ( and [ : newlines inside do not end statements.
  std::vector<Token> tokens_;
};

}  // namespace

std::vector<Token> Tokenize(const std::string& source) {
  return Lexer(source).Run();
}

}  // namespace neqsim
