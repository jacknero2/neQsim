// Arithmetic expressions in experiment files: gate angles, loop bounds,
// matrix entries and schedule functions such as A(s) = 1 - s.
//
// Values are complex so matrix entries like 1/sqrt(2) and 0.5im share one
// evaluator; contexts that need a real number (angles, indices) reject a
// value with an imaginary part. Expressions are kept as trees and
// evaluated against an Environment of named values, so a schedule can be
// evaluated at many values of s and a loop body at every index.

#ifndef NEQSIM_APP_EXPRESSION_H_
#define NEQSIM_APP_EXPRESSION_H_

#include <complex>
#include <map>
#include <string>
#include <vector>

#include "app/lexer.h"

namespace neqsim {

using Value = std::complex<double>;

// Named values visible to an expression, with an optional enclosing scope
// (a loop body sees the loop variable and everything outside the loop).
class Environment {
 public:
  Environment() = default;
  explicit Environment(const Environment* parent) : parent_(parent) {}

  void Set(const std::string& name, Value value) { values_[name] = value; }

  // The value bound to `name` here or in an enclosing scope, or nullptr.
  const Value* Find(const std::string& name) const;

  // A standalone copy holding every name visible here (enclosing scopes
  // included, inner bindings winning), safe to keep after the enclosing
  // scopes are gone.
  Environment Flatten() const;

 private:
  const Environment* parent_ = nullptr;  // Not owned.
  std::map<std::string, Value> values_;
};

class Expression {
 public:
  enum class Kind {
    kNumber,    // A literal: `number`.
    kVariable,  // A named value or constant: `name`.
    kUnary,     // `operation` ('-') applied to operands[0].
    kBinary,    // operands[0] `operation` operands[1]; + - * / ^.
    kCall,      // Function `name` applied to `operands`.
  };

  static Expression Number(Value value, SourceLocation location);
  static Expression Variable(std::string name, SourceLocation location);
  static Expression Unary(char operation, Expression operand,
                          SourceLocation location);
  static Expression Binary(char operation, Expression left, Expression right,
                           SourceLocation location);
  static Expression Call(std::string name, std::vector<Expression> arguments,
                         SourceLocation location);

  Kind kind() const { return kind_; }
  const std::string& name() const { return name_; }
  SourceLocation location() const { return location_; }

  // Evaluates the tree. Throws ParseError, at the offending part, for an
  // unknown name or function, a wrong argument count, or division by zero.
  Value Evaluate(const Environment& environment) const;

  // Evaluate(), requiring a real result (imaginary part below 1e-12).
  double EvaluateReal(const Environment& environment) const;

  // EvaluateReal(), requiring a whole number (within 1e-9).
  long long EvaluateInteger(const Environment& environment) const;

  // True if the tree mentions the variable `variable_name`.
  bool Uses(const std::string& variable_name) const;

  // Source-like text, e.g. "1 - s", for display.
  std::string ToString() const;

 private:
  Kind kind_ = Kind::kNumber;
  Value number_;
  std::string name_;
  char operation_ = 0;
  std::vector<Expression> operands_;
  SourceLocation location_;
};

// Names of the built-in functions, for completion in the editor.
std::vector<std::string> BuiltInFunctionNames();

// Names of the built-in constants (pi, e, ...), for completion.
std::vector<std::string> BuiltInConstantNames();

}  // namespace neqsim

#endif  // NEQSIM_APP_EXPRESSION_H_
