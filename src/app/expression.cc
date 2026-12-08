#include "app/expression.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace neqsim {

namespace {

struct Constant {
  const char* name;
  Value value;
};

const Constant kConstants[] = {
    {"pi", std::numbers::pi},
    {"π", std::numbers::pi},
    {"tau", 2.0 * std::numbers::pi},
    {"τ", 2.0 * std::numbers::pi},
    {"e", std::numbers::e},
    {"euler", std::numbers::e},
    {"im", Value(0.0, 1.0)},
};

const char* const kFunctions[] = {
    "sin",  "cos",   "tan",  "asin", "acos",  "atan",  "sinh",
    "cosh", "tanh",  "exp",  "log",  "ln",    "sqrt",  "abs",
    "real", "imag",  "conj", "min",  "max",   "floor", "ceil",
    "round", "pow",  "piecewise",
};

std::string FormatNumber(Value value) {
  std::ostringstream text;
  if (value.imag() == 0.0) {
    text << value.real();
  } else if (value.real() == 0.0) {
    text << value.imag() << "im";
  } else {
    text << "(" << value.real() << (value.imag() < 0 ? " - " : " + ")
         << std::abs(value.imag()) << "im)";
  }
  return text.str();
}

int Precedence(char operation) {
  switch (operation) {
    case '+':
    case '-':
      return 1;
    case '*':
    case '/':
      return 2;
    case '^':
      return 3;
    default:
      return 4;
  }
}

}  // namespace

const Value* Environment::Find(const std::string& name) const {
  const auto found = values_.find(name);
  if (found != values_.end()) return &found->second;
  return parent_ != nullptr ? parent_->Find(name) : nullptr;
}

Environment Environment::Flatten() const {
  Environment flat = parent_ != nullptr ? parent_->Flatten() : Environment();
  for (const auto& [name, value] : values_) flat.values_[name] = value;
  return flat;
}

Expression Expression::Number(Value value, SourceLocation location) {
  Expression expression;
  expression.kind_ = Kind::kNumber;
  expression.number_ = value;
  expression.location_ = location;
  return expression;
}

Expression Expression::Variable(std::string name, SourceLocation location) {
  Expression expression;
  expression.kind_ = Kind::kVariable;
  expression.name_ = std::move(name);
  expression.location_ = location;
  return expression;
}

Expression Expression::Unary(char operation, Expression operand,
                             SourceLocation location) {
  Expression expression;
  expression.kind_ = Kind::kUnary;
  expression.operation_ = operation;
  expression.operands_.push_back(std::move(operand));
  expression.location_ = location;
  return expression;
}

Expression Expression::Binary(char operation, Expression left,
                              Expression right, SourceLocation location) {
  Expression expression;
  expression.kind_ = Kind::kBinary;
  expression.operation_ = operation;
  expression.operands_.push_back(std::move(left));
  expression.operands_.push_back(std::move(right));
  expression.location_ = location;
  return expression;
}

Expression Expression::Call(std::string name,
                            std::vector<Expression> arguments,
                            SourceLocation location) {
  Expression expression;
  expression.kind_ = Kind::kCall;
  expression.name_ = std::move(name);
  expression.operands_ = std::move(arguments);
  expression.location_ = location;
  return expression;
}

Value Expression::Evaluate(const Environment& environment) const {
  switch (kind_) {
    case Kind::kNumber:
      return number_;
    case Kind::kVariable: {
      if (const Value* value = environment.Find(name_)) return *value;
      for (const Constant& constant : kConstants) {
        if (name_ == constant.name) return constant.value;
      }
      throw ParseError("Unknown name '" + name_ + "'", location_);
    }
    case Kind::kUnary:
      return -operands_[0].Evaluate(environment);
    case Kind::kBinary: {
      const Value left = operands_[0].Evaluate(environment);
      const Value right = operands_[1].Evaluate(environment);
      switch (operation_) {
        case '+':
          return left + right;
        case '-':
          return left - right;
        case '*':
          return left * right;
        case '/':
          if (std::abs(right) == 0.0) {
            throw ParseError("Division by zero", location_);
          }
          return left / right;
        case '^':
          if (left.imag() == 0.0 && right.imag() == 0.0 &&
              (left.real() >= 0.0 || right.real() == std::round(right.real()))) {
            return std::pow(left.real(), right.real());
          }
          return std::pow(left, right);
        default:
          break;
      }
      throw ParseError("Unknown operator", location_);
    }
    case Kind::kCall:
      break;
  }

  // Function calls.
  std::vector<Value> arguments;
  for (const Expression& operand : operands_) {
    arguments.push_back(operand.Evaluate(environment));
  }
  auto require = [&](std::size_t count) {
    if (arguments.size() != count) {
      throw ParseError(name_ + "() takes " + std::to_string(count) +
                           " argument" + (count == 1 ? "" : "s") + ", got " +
                           std::to_string(arguments.size()),
                       location_);
    }
  };
  auto real_argument = [&](std::size_t index) {
    if (std::abs(arguments[index].imag()) > 1e-12) {
      throw ParseError(name_ + "() needs a real argument", location_);
    }
    return arguments[index].real();
  };
  if (name_ == "sin") { require(1); return std::sin(arguments[0]); }
  if (name_ == "cos") { require(1); return std::cos(arguments[0]); }
  if (name_ == "tan") { require(1); return std::tan(arguments[0]); }
  if (name_ == "asin") { require(1); return std::asin(arguments[0]); }
  if (name_ == "acos") { require(1); return std::acos(arguments[0]); }
  if (name_ == "atan") { require(1); return std::atan(arguments[0]); }
  if (name_ == "sinh") { require(1); return std::sinh(arguments[0]); }
  if (name_ == "cosh") { require(1); return std::cosh(arguments[0]); }
  if (name_ == "tanh") { require(1); return std::tanh(arguments[0]); }
  if (name_ == "exp") { require(1); return std::exp(arguments[0]); }
  if (name_ == "log" || name_ == "ln") {
    require(1);
    if (std::abs(arguments[0]) == 0.0) {
      throw ParseError("log(0) is undefined", location_);
    }
    return std::log(arguments[0]);
  }
  if (name_ == "sqrt") {
    require(1);
    if (arguments[0].imag() == 0.0 && arguments[0].real() >= 0.0) {
      return std::sqrt(arguments[0].real());
    }
    return std::sqrt(arguments[0]);
  }
  if (name_ == "abs") { require(1); return std::abs(arguments[0]); }
  if (name_ == "real") { require(1); return arguments[0].real(); }
  if (name_ == "imag") { require(1); return arguments[0].imag(); }
  if (name_ == "conj") { require(1); return std::conj(arguments[0]); }
  if (name_ == "floor") { require(1); return std::floor(real_argument(0)); }
  if (name_ == "ceil") { require(1); return std::ceil(real_argument(0)); }
  if (name_ == "round") { require(1); return std::round(real_argument(0)); }
  if (name_ == "pow") { require(2); return std::pow(arguments[0], arguments[1]); }
  if (name_ == "min" || name_ == "max") {
    if (arguments.empty()) {
      throw ParseError(name_ + "() needs at least one argument", location_);
    }
    double best = real_argument(0);
    for (std::size_t i = 1; i < arguments.size(); ++i) {
      best = name_ == "min" ? std::min(best, real_argument(i))
                            : std::max(best, real_argument(i));
    }
    return best;
  }
  if (name_ == "piecewise") {
    // piecewise(x, x0, y0, x1, y1, ...): linear interpolation through the
    // points, constant beyond the first and last.
    if (arguments.size() < 3 || arguments.size() % 2 == 0) {
      throw ParseError(
          "piecewise(x, x0, y0, x1, y1, ...) needs x and at least one "
          "point",
          location_);
    }
    const double x = real_argument(0);
    const std::size_t points = (arguments.size() - 1) / 2;
    std::vector<std::pair<double, double>> curve;
    for (std::size_t p = 0; p < points; ++p) {
      curve.emplace_back(real_argument(1 + 2 * p), real_argument(2 + 2 * p));
    }
    std::sort(curve.begin(), curve.end());
    if (x <= curve.front().first) return curve.front().second;
    if (x >= curve.back().first) return curve.back().second;
    for (std::size_t p = 1; p < curve.size(); ++p) {
      if (x <= curve[p].first) {
        const double span = curve[p].first - curve[p - 1].first;
        const double weight = span > 0 ? (x - curve[p - 1].first) / span : 1.0;
        return curve[p - 1].second +
               weight * (curve[p].second - curve[p - 1].second);
      }
    }
    return curve.back().second;
  }
  throw ParseError("Unknown function '" + name_ + "'", location_);
}

double Expression::EvaluateReal(const Environment& environment) const {
  const Value value = Evaluate(environment);
  if (std::abs(value.imag()) > 1e-12) {
    throw ParseError("Expected a real number, but '" + ToString() + "' is " +
                         FormatNumber(value),
                     location_);
  }
  return value.real();
}

long long Expression::EvaluateInteger(const Environment& environment) const {
  const double value = EvaluateReal(environment);
  const double rounded = std::round(value);
  // Beyond this a double no longer holds every integer exactly (and the
  // conversion to long long could overflow).
  constexpr double kLargestExact = 9007199254740992.0;  // 2^53
  if (std::abs(rounded) > kLargestExact) {
    throw ParseError("'" + ToString() + "' is too large; whole numbers must "
                     "be within ±2^53 = 9007199254740992",
                     location_);
  }
  if (std::abs(value - rounded) > 1e-9) {
    throw ParseError("Expected a whole number, but '" + ToString() + "' is " +
                         FormatNumber(value),
                     location_);
  }
  return static_cast<long long>(rounded);
}

bool Expression::Uses(const std::string& variable_name) const {
  if (kind_ == Kind::kVariable && name_ == variable_name) return true;
  return std::any_of(operands_.begin(), operands_.end(),
                     [&](const Expression& operand) {
                       return operand.Uses(variable_name);
                     });
}

std::string Expression::ToString() const {
  switch (kind_) {
    case Kind::kNumber:
      return FormatNumber(number_);
    case Kind::kVariable:
      return name_;
    case Kind::kUnary: {
      const std::string inner = operands_[0].ToString();
      return operands_[0].kind_ == Kind::kBinary ? "-(" + inner + ")"
                                                 : "-" + inner;
    }
    case Kind::kBinary: {
      auto wrap = [&](const Expression& operand, bool right_side) {
        std::string text = operand.ToString();
        if (operand.kind_ == Kind::kBinary &&
            (Precedence(operand.operation_) < Precedence(operation_) ||
             (right_side &&
              Precedence(operand.operation_) == Precedence(operation_) &&
              operation_ != '+' && operation_ != '*'))) {
          text = "(" + text + ")";
        }
        return text;
      };
      const std::string spacing = operation_ == '^' ? "" : " ";
      return wrap(operands_[0], false) + spacing + operation_ + spacing +
             wrap(operands_[1], true);
    }
    case Kind::kCall: {
      std::string text = name_ + "(";
      for (std::size_t i = 0; i < operands_.size(); ++i) {
        text += (i > 0 ? ", " : "") + operands_[i].ToString();
      }
      return text + ")";
    }
  }
  return "";
}

std::vector<std::string> BuiltInFunctionNames() {
  return std::vector<std::string>(std::begin(kFunctions),
                                  std::end(kFunctions));
}

std::vector<std::string> BuiltInConstantNames() {
  std::vector<std::string> names;
  for (const Constant& constant : kConstants) names.push_back(constant.name);
  return names;
}

}  // namespace neqsim
