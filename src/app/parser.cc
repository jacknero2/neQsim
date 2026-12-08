#include "app/parser.h"

#include <cctype>
#include <regex>
#include <string>
#include <utility>
#include <vector>

#include "app/lexer.h"

namespace neqsim {

namespace {

// The current file format version; files must start with `neqsim 1`.
constexpr int kFormatVersion = 1;

bool IsPauliFactorName(const std::string& text) {
  static const std::regex pattern("^[IXYZ][0-9]+$");
  return std::regex_match(text, pattern);
}

class Parser {
 public:
  explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

  Experiment Run() {
    SkipEndOfStatements();
    if (PeekIdentifier("OPENQASM")) {
      experiment_.is_qasm = true;
      ParseQasmProgram();
    } else {
      ParseNeqsimProgram();
    }
    return std::move(experiment_);
  }

  std::vector<Diagnostic> warnings() const { return warnings_; }

 private:
  // ------------------------------------------------------------ Tokens

  const Token& Peek(std::size_t ahead = 0) const {
    const std::size_t index = std::min(position_ + ahead, tokens_.size() - 1);
    return tokens_[index];
  }

  const Token& Next() {
    const Token& token = Peek();
    if (position_ < tokens_.size() - 1) ++position_;
    return token;
  }

  bool PeekSymbol(const char* symbol, std::size_t ahead = 0) const {
    return Peek(ahead).kind == TokenKind::kSymbol && Peek(ahead).text == symbol;
  }

  bool PeekIdentifier(const char* word, std::size_t ahead = 0) const {
    return Peek(ahead).kind == TokenKind::kIdentifier &&
           Peek(ahead).text == word;
  }

  bool AtEndOfStatement() const {
    return Peek().kind == TokenKind::kEndOfStatement ||
           Peek().kind == TokenKind::kEndOfFile || PeekSymbol("}");
  }

  [[noreturn]] void Fail(const std::string& message, const Token& token) {
    throw ParseError(message, token.location);
  }

  std::string Describe(const Token& token) const {
    switch (token.kind) {
      case TokenKind::kEndOfStatement:
        return "the end of the line";
      case TokenKind::kEndOfFile:
        return "the end of the file";
      case TokenKind::kString:
        return "\"" + token.text + "\"";
      case TokenKind::kKet:
        return "|" + token.text + ">";
      default:
        return "'" + token.text + "'";
    }
  }

  void ExpectSymbol(const char* symbol) {
    if (!PeekSymbol(symbol)) {
      Fail(std::string("Expected '") + symbol + "' but found " +
               Describe(Peek()),
           Peek());
    }
    Next();
  }

  std::string ExpectIdentifier(const std::string& what) {
    if (Peek().kind != TokenKind::kIdentifier) {
      Fail("Expected " + what + " but found " + Describe(Peek()), Peek());
    }
    return Next().text;
  }

  void ExpectEndOfStatement() {
    if (!AtEndOfStatement()) {
      Fail("Unexpected " + Describe(Peek()) + " at the end of this statement",
           Peek());
    }
    if (Peek().kind == TokenKind::kEndOfStatement) Next();
  }

  void SkipEndOfStatements() {
    while (Peek().kind == TokenKind::kEndOfStatement) Next();
  }

  void Warn(const std::string& message, const Token& token) {
    Diagnostic diagnostic;
    diagnostic.severity = Diagnostic::Severity::kWarning;
    diagnostic.location = token.location;
    diagnostic.length = std::max(1, token.length);
    diagnostic.message = message;
    warnings_.push_back(std::move(diagnostic));
  }

  // ------------------------------------------------------- Expressions

  Expression ParseExpression() { return ParseSum(); }

  Expression ParseSum() {
    Expression left = ParseProduct();
    while (PeekSymbol("+") || PeekSymbol("-")) {
      const Token& operation = Next();
      Expression right = ParseProduct();
      left = Expression::Binary(operation.text[0], std::move(left),
                                std::move(right), operation.location);
    }
    return left;
  }

  Expression ParseProduct() {
    Expression left = ParseUnary();
    while (PeekSymbol("*") || PeekSymbol("/")) {
      const Token& operation = Next();
      Expression right = ParseUnary();
      left = Expression::Binary(operation.text[0], std::move(left),
                                std::move(right), operation.location);
    }
    return left;
  }

  Expression ParseUnary() {
    if (PeekSymbol("-")) {
      const Token& operation = Next();
      return Expression::Unary('-', ParseUnary(), operation.location);
    }
    if (PeekSymbol("+")) {
      Next();
      return ParseUnary();
    }
    return ParsePower();
  }

  Expression ParsePower() {
    Expression base = ParsePrimary();
    if (PeekSymbol("^") || PeekSymbol("**")) {
      const Token& operation = Next();
      return Expression::Binary('^', std::move(base), ParseUnary(),
                                operation.location);
    }
    return base;
  }

  Expression ParsePrimary() {
    const Token& token = Peek();
    if (token.kind == TokenKind::kNumber) {
      Next();
      return Expression::Number(
          token.imaginary ? Value(0.0, token.number) : Value(token.number),
          token.location);
    }
    if (token.kind == TokenKind::kIdentifier) {
      Next();
      if (PeekSymbol("(")) {
        Next();
        std::vector<Expression> arguments;
        if (!PeekSymbol(")")) {
          arguments.push_back(ParseExpression());
          while (PeekSymbol(",")) {
            Next();
            arguments.push_back(ParseExpression());
          }
        }
        ExpectSymbol(")");
        return Expression::Call(token.text, std::move(arguments),
                                token.location);
      }
      return Expression::Variable(token.text, token.location);
    }
    if (PeekSymbol("(")) {
      Next();
      Expression inner = ParseExpression();
      ExpectSymbol(")");
      return inner;
    }
    Fail("Expected a number or expression but found " + Describe(token),
         token);
  }

  std::vector<Expression> ParseExpressionList() {
    std::vector<Expression> list;
    list.push_back(ParseExpression());
    while (PeekSymbol(",")) {
      Next();
      list.push_back(ParseExpression());
    }
    return list;
  }

  // [start:end] or [start:step:end], inclusive (OpenQASM 3 ranges).
  void ParseRange(Expression* start, Expression* step, Expression* end) {
    const SourceLocation location = Peek().location;
    ExpectSymbol("[");
    Expression first = ParseExpression();
    ExpectSymbol(":");
    Expression second = ParseExpression();
    if (PeekSymbol(":")) {
      Next();
      *start = std::move(first);
      *step = std::move(second);
      *end = ParseExpression();
    } else {
      *start = std::move(first);
      *step = Expression::Number(1.0, location);
      *end = std::move(second);
    }
    ExpectSymbol("]");
  }

  // ------------------------------------------------------------ Qubits

  QubitReference ParseQubitReference() {
    QubitReference reference;
    reference.location = Peek().location;
    reference.register_name = ExpectIdentifier("a qubit such as q[0]");
    if (PeekSymbol("[")) {
      Next();
      reference.index = ParseExpression();
      ExpectSymbol("]");
    }
    return reference;
  }

  std::vector<QubitReference> ParseQubitList() {
    std::vector<QubitReference> list;
    list.push_back(ParseQubitReference());
    while (PeekSymbol(",")) {
      Next();
      list.push_back(ParseQubitReference());
    }
    return list;
  }

  // ------------------------------------------------------- Pauli sums

  // [ "label" ] term (+|- term)* where term = [coefficient [*]] factors,
  // factors like Z0 X3 or Z[i].
  PauliSumSpec ParsePauliSum() {
    PauliSumSpec sum;
    sum.location = Peek().location;
    if (Peek().kind == TokenKind::kString) sum.label = Next().text;
    bool negative = false;
    if (PeekSymbol("-")) {
      Next();
      negative = true;
    } else if (PeekSymbol("+")) {
      Next();
    }
    while (true) {
      sum.terms.push_back(ParsePauliTerm(negative));
      if (PeekSymbol("+") || PeekSymbol("-")) {
        negative = Next().text == "-";
        continue;
      }
      break;
    }
    return sum;
  }

  bool PeekPauliFactor() const {
    const Token& token = Peek();
    if (token.kind != TokenKind::kIdentifier) return false;
    if (IsPauliFactorName(token.text)) return true;
    return (token.text == "X" || token.text == "Y" || token.text == "Z" ||
            token.text == "I") &&
           PeekSymbol("[", 1);
  }

  PauliTermSpec ParsePauliTerm(bool negative) {
    PauliTermSpec term;
    term.location = Peek().location;
    Expression coefficient = Expression::Number(1.0, term.location);
    if (!PeekPauliFactor()) {
      if (Peek().kind == TokenKind::kNumber) {
        const Token& number = Next();
        coefficient = Expression::Number(
            number.imaginary ? Value(0.0, number.number) : Value(number.number),
            number.location);
      } else if (PeekSymbol("(")) {
        Next();
        coefficient = ParseExpression();
        ExpectSymbol(")");
      } else if (Peek().kind == TokenKind::kIdentifier) {
        const Token& name = Next();
        coefficient = Expression::Variable(name.text, name.location);
      } else {
        Fail("Expected a Pauli term such as 0.5 Z0 Z1 but found " +
                 Describe(Peek()),
             Peek());
      }
      if (PeekSymbol("*")) Next();
    }
    if (negative) {
      coefficient =
          Expression::Unary('-', std::move(coefficient), term.location);
    }
    term.coefficient = std::move(coefficient);
    while (PeekPauliFactor()) {
      const Token& token = Next();
      PauliFactor factor;
      factor.pauli = token.text[0];
      if (token.text.size() > 1) {
        factor.qubit = Expression::Number(std::stod(token.text.substr(1)),
                                          token.location);
      } else {
        ExpectSymbol("[");
        factor.qubit = ParseExpression();
        ExpectSymbol("]");
      }
      if (factor.pauli != 'I') term.factors.push_back(std::move(factor));
    }
    if (term.factors.empty() && !PeekSymbol("+") && !PeekSymbol("-") &&
        !AtEndOfStatement()) {
      Fail("Expected Pauli factors such as Z0 or X[i] but found " +
               Describe(Peek()),
           Peek());
    }
    return term;
  }

  // ------------------------------------------------- Circuit statements

  std::vector<Statement> ParseBlock() {
    ExpectSymbol("{");
    std::vector<Statement> statements;
    SkipEndOfStatements();
    while (!PeekSymbol("}")) {
      if (Peek().kind == TokenKind::kEndOfFile) {
        Fail("This block is never closed with '}'", Peek());
      }
      statements.push_back(ParseCircuitStatement());
      SkipEndOfStatements();
    }
    Next();
    return statements;
  }

  Statement ParseCircuitStatement() {
    const Token& first = Peek();
    Statement statement;
    statement.location = first.location;
    statement.length = std::max(1, first.length);
    if (first.kind != TokenKind::kIdentifier) {
      Fail("Expected a gate or statement but found " + Describe(first), first);
    }
    if (first.text == "pause") {
      Next();
      statement.kind = Statement::Kind::kPause;
      if (Peek().kind == TokenKind::kString) statement.label = Next().text;
      ExpectEndOfStatement();
      return statement;
    }
    if (first.text == "barrier") {
      Next();
      statement.kind = Statement::Kind::kBarrier;
      if (!AtEndOfStatement()) ParseQubitList();
      ExpectEndOfStatement();
      return statement;
    }
    if (first.text == "measure") {
      Next();
      statement.kind = Statement::Kind::kMeasure;
      statement.qubits = ParseQubitList();
      if (PeekSymbol("->")) {  // OpenQASM 2: measure q -> c;
        Next();
        ParseQubitReference();
      }
      ExpectEndOfStatement();
      return statement;
    }
    if (first.text == "expect") {
      Next();
      statement.kind = Statement::Kind::kExpect;
      statement.observable = ParsePauliSum();
      ExpectEndOfStatement();
      return statement;
    }
    if (first.text == "for") {
      Next();
      statement.kind = Statement::Kind::kFor;
      // OpenQASM 3 allows a type before the variable: for int i in ...
      if (Peek(1).kind == TokenKind::kIdentifier && Peek(1).text != "in") {
        Next();
      }
      statement.variable = ExpectIdentifier("a loop variable");
      if (!PeekIdentifier("in")) Fail("Expected 'in' after the loop variable", Peek());
      Next();
      ParseRange(&statement.start, &statement.step, &statement.end);
      statement.body = ParseBlock();
      return statement;
    }
    if (first.text == "reset" || first.text == "if" || first.text == "while" ||
        first.text == "delay") {
      Fail("'" + first.text + "' is not supported by neQsim", first);
    }
    // OpenQASM 3: c[0] = measure q[0];  c = measure q;
    if (Peek(1).kind == TokenKind::kSymbol &&
        (Peek(1).text == "=" || Peek(1).text == "[")) {
      std::size_t ahead = 1;
      if (PeekSymbol("[", 1)) {
        while (!PeekSymbol("]", ahead) &&
               Peek(ahead).kind != TokenKind::kEndOfStatement &&
               Peek(ahead).kind != TokenKind::kEndOfFile) {
          ++ahead;
        }
        ++ahead;
      }
      if (PeekSymbol("=", ahead) && PeekIdentifier("measure", ahead + 1)) {
        for (std::size_t i = 0; i <= ahead; ++i) Next();
        Next();  // measure
        statement.kind = Statement::Kind::kMeasure;
        statement.qubits = ParseQubitList();
        ExpectEndOfStatement();
        return statement;
      }
    }
    ParseGateCall(&statement);
    ExpectEndOfStatement();
    return statement;
  }

  // [ctrl[(n)] @ | inv @]* name[(arguments)] qubits
  void ParseGateCall(Statement* statement) {
    statement->kind = Statement::Kind::kGateCall;
    while (Peek().kind == TokenKind::kIdentifier &&
           (Peek().text == "ctrl" || Peek().text == "inv") &&
           (PeekSymbol("@", 1) || PeekSymbol("(", 1))) {
      const Token& modifier = Next();
      if (modifier.text == "ctrl") {
        int count = 1;
        if (PeekSymbol("(")) {
          Next();
          const Token& number = Peek();
          if (number.kind != TokenKind::kNumber) {
            Fail("Expected a control count such as ctrl(2) @", number);
          }
          count = static_cast<int>(Next().number);
          ExpectSymbol(")");
        }
        statement->control_count += count;
      } else {
        statement->inverse = !statement->inverse;
      }
      ExpectSymbol("@");
    }
    const Token& name = Peek();
    statement->name = ExpectIdentifier("a gate name");
    statement->location = name.location;
    statement->length = std::max(1, name.length);
    if (PeekSymbol("(")) {
      Next();
      if (!PeekSymbol(")")) statement->arguments = ParseExpressionList();
      ExpectSymbol(")");
    }
    if (AtEndOfStatement()) {
      Fail("'" + statement->name + "' needs the qubits it acts on, e.g. " +
               statement->name + " q[0]",
           name);
    }
    statement->qubits = ParseQubitList();
  }

  // ------------------------------------------------ Gate definitions

  void ParseGateDefinition() {
    const Token& keyword = Next();  // gate
    GateDefinition definition;
    definition.location = keyword.location;
    definition.name = ExpectIdentifier("a gate name");
    if (PeekSymbol("(")) {
      Next();
      if (!PeekSymbol(")")) {
        definition.parameters.push_back(ExpectIdentifier("a parameter name"));
        while (PeekSymbol(",")) {
          Next();
          definition.parameters.push_back(
              ExpectIdentifier("a parameter name"));
        }
      }
      ExpectSymbol(")");
    }
    definition.qubit_names.push_back(ExpectIdentifier("a qubit name"));
    while (PeekSymbol(",")) {
      Next();
      definition.qubit_names.push_back(ExpectIdentifier("a qubit name"));
    }
    definition.body = ParseBlock();
    if (experiment_.gates.count(definition.name) ||
        experiment_.unitaries.count(definition.name)) {
      Fail("A gate named '" + definition.name + "' is already defined",
           keyword);
    }
    experiment_.gates[definition.name] = std::move(definition);
  }

  void ParseUnitaryDefinition() {
    const Token& keyword = Next();  // unitary
    UnitaryDefinition definition;
    definition.location = keyword.location;
    definition.name = ExpectIdentifier("a gate name");
    ExpectSymbol("=");
    ExpectSymbol("[");
    do {
      if (PeekSymbol(",")) Next();
      ExpectSymbol("[");
      definition.rows.push_back(ParseExpressionList());
      ExpectSymbol("]");
    } while (PeekSymbol(","));
    ExpectSymbol("]");
    ExpectEndOfStatement();
    if (experiment_.gates.count(definition.name) ||
        experiment_.unitaries.count(definition.name)) {
      Fail("A gate named '" + definition.name + "' is already defined",
           keyword);
    }
    experiment_.unitaries[definition.name] = std::move(definition);
  }

  // ---------------------------------------------------------- Problems

  void ParseProblem() {
    const Token& keyword = Next();  // problem
    if (experiment_.problem.kind != ProblemSpec::Kind::kNone) {
      Fail("Only one problem block is allowed per experiment", keyword);
    }
    const Token& kind_token = Peek();
    const std::string kind = ExpectIdentifier(
        "a problem kind (ising, maxcut, qubo, partition, spinglass)");
    ProblemSpec& problem = experiment_.problem;
    problem.location = keyword.location;
    if (kind == "ising") {
      problem.kind = ProblemSpec::Kind::kIsing;
    } else if (kind == "maxcut") {
      problem.kind = ProblemSpec::Kind::kMaxCut;
    } else if (kind == "qubo") {
      problem.kind = ProblemSpec::Kind::kQubo;
    } else if (kind == "partition") {
      problem.kind = ProblemSpec::Kind::kPartition;
    } else if (kind == "spinglass") {
      problem.kind = ProblemSpec::Kind::kSpinGlass;
    } else {
      Fail("Unknown problem kind '" + kind +
               "' (use ising, maxcut, qubo, partition or spinglass)",
           kind_token);
    }
    problem.entries = ParseProblemBlock();
    ExpectEndOfStatement();
  }

  std::vector<ProblemEntry> ParseProblemBlock() {
    ExpectSymbol("{");
    std::vector<ProblemEntry> entries;
    SkipEndOfStatements();
    while (!PeekSymbol("}")) {
      if (Peek().kind == TokenKind::kEndOfFile) {
        Fail("This problem block is never closed with '}'", Peek());
      }
      entries.push_back(ParseProblemEntry());
      SkipEndOfStatements();
    }
    Next();
    return entries;
  }

  ProblemEntry ParseProblemEntry() {
    const Token& keyword = Peek();
    ProblemEntry entry;
    entry.location = keyword.location;
    const std::string word = ExpectIdentifier("a problem entry");
    struct Shape {
      const char* word;
      ProblemEntry::Kind kind;
      bool takes_path;
    };
    static const Shape kShapes[] = {
        {"field", ProblemEntry::Kind::kField, false},
        {"coupling", ProblemEntry::Kind::kCoupling, false},
        {"offset", ProblemEntry::Kind::kOffset, false},
        {"edge", ProblemEntry::Kind::kEdge, false},
        {"edges", ProblemEntry::Kind::kEdgesFile, true},
        {"entry", ProblemEntry::Kind::kEntry, false},
        {"matrix", ProblemEntry::Kind::kMatrix, true},
        {"numbers", ProblemEntry::Kind::kNumbers, false},
        {"spins", ProblemEntry::Kind::kSpins, false},
        {"seed", ProblemEntry::Kind::kSeed, false},
        {"fields", ProblemEntry::Kind::kFields, false},
    };
    if (word == "for") {
      entry.kind = ProblemEntry::Kind::kFor;
      if (Peek(1).kind == TokenKind::kIdentifier && Peek(1).text != "in") {
        Next();
      }
      entry.variable = ExpectIdentifier("a loop variable");
      if (!PeekIdentifier("in")) Fail("Expected 'in' after the loop variable", Peek());
      Next();
      ParseRange(&entry.start, &entry.step, &entry.end);
      entry.body = ParseProblemBlock();
      return entry;
    }
    for (const Shape& shape : kShapes) {
      if (word != shape.word) continue;
      entry.kind = shape.kind;
      if (PeekSymbol("=")) Next();  // Optional: offset = 2
      if (shape.takes_path) {
        if (Peek().kind != TokenKind::kString) {
          Fail("'" + word + "' needs a file name in quotes", Peek());
        }
        entry.path = Next().text;
      } else {
        entry.arguments = ParseExpressionList();
      }
      ExpectEndOfStatement();
      return entry;
    }
    Fail("Unknown problem entry '" + word +
             "' (use field, coupling, offset, edge, edges, entry, matrix, "
             "numbers, spins, seed, fields or for)",
         keyword);
  }

  // ------------------------------------------------------------ Anneal

  void ParseAnneal() {
    const Token& keyword = Next();  // anneal / schedule
    ProgramPart part;
    part.is_anneal = true;
    part.anneal.location = keyword.location;
    if (PeekSymbol("{")) {
      Next();
      SkipEndOfStatements();
      while (!PeekSymbol("}")) {
        if (Peek().kind == TokenKind::kEndOfFile) {
          Fail("This anneal block is never closed with '}'", Peek());
        }
        ParseAnnealSetting(&part.anneal);
        SkipEndOfStatements();
      }
      Next();
    }
    ExpectEndOfStatement();
    experiment_.program.push_back(std::move(part));
  }

  void ParseAnnealSetting(AnnealSpec* anneal) {
    const Token& name = Peek();
    const std::string word = ExpectIdentifier("an anneal setting");
    if ((word == "A" || word == "B") && PeekSymbol("(")) {
      Next();
      const Token& variable = Peek();
      if (ExpectIdentifier("s") != "s") {
        Fail("Schedule functions are written in terms of s, e.g. A(s) = 1 - s",
             variable);
      }
      ExpectSymbol(")");
      ExpectSymbol("=");
      (word == "A" ? anneal->driver : anneal->problem) = ParseExpression();
      ExpectEndOfStatement();
      return;
    }
    ExpectSymbol("=");
    Expression value = ParseExpression();
    if (word == "time" || word == "T") {
      anneal->time = std::move(value);
    } else if (word == "steps") {
      anneal->steps = std::move(value);
    } else if (word == "steps_per_unit_time") {
      anneal->steps_per_unit_time = std::move(value);
    } else if (word == "trotter") {
      anneal->trotter_order = std::move(value);
    } else if (word == "pause_every") {
      anneal->pause_every = std::move(value);
    } else {
      Fail("Unknown anneal setting '" + word +
               "' (use time, steps, steps_per_unit_time, trotter, "
               "pause_every, A(s) or B(s))",
           name);
    }
    ExpectEndOfStatement();
  }

  // ---------------------------------------------------- Top level (.nqs)

  void ParseNeqsimProgram() {
    if (!PeekIdentifier("neqsim")) {
      Fail("An experiment file starts with 'neqsim 1' (the format version)",
           Peek());
    }
    Next();
    const Token& version = Peek();
    if (version.kind != TokenKind::kNumber) {
      Fail("Expected the format version after 'neqsim', e.g. neqsim 1",
           version);
    }
    Next();
    experiment_.format_version = static_cast<int>(version.number);
    if (experiment_.format_version != kFormatVersion) {
      Fail("This file uses format version " + version.text +
               "; this neQsim reads version " +
               std::to_string(kFormatVersion),
           version);
    }
    ExpectEndOfStatement();
    SkipEndOfStatements();
    while (Peek().kind != TokenKind::kEndOfFile) {
      ParseTopLevelStatement();
      SkipEndOfStatements();
    }
  }

  void ParseTopLevelStatement() {
    const Token& first = Peek();
    if (first.kind != TokenKind::kIdentifier) {
      Fail("Expected a statement but found " + Describe(first), first);
    }
    const std::string& word = first.text;
    if (word == "qubits") {
      Next();
      ParseQubitsDeclaration(first);
    } else if (word == "const") {
      Next();
      const std::string name = ExpectIdentifier("a constant name");
      ExpectSymbol("=");
      experiment_.constants.emplace_back(name, ParseExpression());
      ExpectEndOfStatement();
    } else if (word == "gate") {
      ParseGateDefinition();
    } else if (word == "unitary") {
      ParseUnitaryDefinition();
    } else if (word == "circuit") {
      Next();
      ProgramPart part;
      part.statements = ParseBlock();
      ExpectEndOfStatement();
      experiment_.program.push_back(std::move(part));
    } else if (word == "problem") {
      ParseProblem();
    } else if (word == "anneal" || word == "schedule") {
      ParseAnneal();
    } else if (word == "sweep") {
      Next();
      ParseSweep(first);
    } else if (word == "observe") {
      Next();
      experiment_.observables.push_back(ParsePauliSum());
      ExpectEndOfStatement();
    } else if (word == "measure") {
      Next();
      ParseFinalMeasure(first);
    } else if (word == "run") {
      Next();
      ParseRunSettings(first);
    } else if (word == "report") {
      Next();
      experiment_.report.push_back(ExpectIdentifier("a metric name"));
      while (PeekSymbol(",")) {
        Next();
        experiment_.report.push_back(ExpectIdentifier("a metric name"));
      }
      ExpectEndOfStatement();
    } else if (word == "statistics") {
      Next();
      if (!PeekIdentifier("over")) {
        Fail("Expected 'over', as in: statistics over instance", Peek());
      }
      Next();
      experiment_.statistics_over = ExpectIdentifier("a sweep variable");
      ExpectEndOfStatement();
    } else {
      Fail("Unknown statement '" + word +
               "'. Gates go inside a circuit { ... } block",
           first);
    }
  }

  void ParseQubitsDeclaration(const Token& keyword) {
    if (!experiment_.registers.empty()) {
      Fail("The qubits are already declared", keyword);
    }
    RegisterSpec register_spec;
    register_spec.name = "q";
    register_spec.location = keyword.location;
    register_spec.size = ParseExpression();
    experiment_.registers.push_back(std::move(register_spec));
    if (PeekIdentifier("init")) {
      Next();
      experiment_.initial_location = Peek().location;
      if (Peek().kind == TokenKind::kKet) {
        experiment_.initial_ket = Next().text;
      } else {
        const std::string word = ExpectIdentifier(
            "an initial state: a ket such as |0+1>, or zero, one, plus, "
            "minus or random");
        if (word != "zero" && word != "one" && word != "plus" &&
            word != "minus" && word != "random") {
          Fail("Unknown initial state '" + word +
                   "' (use a ket such as |0+1>, or zero, one, plus, minus "
                   "or random)",
               tokens_[position_ - 1]);
        }
        experiment_.initial_ket = word;
      }
    }
    ExpectEndOfStatement();
  }

  void ParseSweep(const Token& keyword) {
    SweepSpec sweep;
    sweep.location = keyword.location;
    sweep.name = ExpectIdentifier("a sweep variable");
    for (const SweepSpec& other : experiment_.sweeps) {
      if (other.name == sweep.name) {
        Fail("'" + sweep.name + "' is already swept", keyword);
      }
    }
    if (!PeekIdentifier("in")) Fail("Expected 'in', as in: sweep T in [1, 2, 5]", Peek());
    Next();
    // [a:b], [a:step:b] or [v1, v2, ...]
    const std::size_t save = position_;
    ExpectSymbol("[");
    Expression first = ParseExpression();
    if (PeekSymbol(":")) {
      position_ = save;
      sweep.is_range = true;
      ParseRange(&sweep.start, &sweep.step, &sweep.end);
    } else {
      sweep.values.push_back(std::move(first));
      while (PeekSymbol(",")) {
        Next();
        sweep.values.push_back(ParseExpression());
      }
      ExpectSymbol("]");
    }
    ExpectEndOfStatement();
    experiment_.sweeps.push_back(std::move(sweep));
  }

  void ParseFinalMeasure(const Token& keyword) {
    if (experiment_.final_measure) {
      Fail("Only one final measurement is allowed; list all its qubits in "
           "one statement",
           keyword);
    }
    FinalMeasureSpec measure;
    measure.location = keyword.location;
    measure.qubits = ParseQubitList();
    if (PeekIdentifier("shots")) {
      Next();
      measure.shots = ParseExpression();
    }
    ExpectEndOfStatement();
    experiment_.final_measure = std::move(measure);
  }

  void ParseRunSettings(const Token& keyword) {
    RunSettingsSpec& settings = experiment_.settings;
    settings.location = keyword.location;
    ExpectSymbol("{");
    SkipEndOfStatements();
    while (!PeekSymbol("}")) {
      if (Peek().kind == TokenKind::kEndOfFile) {
        Fail("This run block is never closed with '}'", Peek());
      }
      const Token& name = Peek();
      const std::string word = ExpectIdentifier("a run setting");
      if (PeekSymbol("=")) Next();
      if (word == "seed") {
        settings.seed = ParseExpression();
      } else if (word == "threads") {
        if (PeekIdentifier("auto")) {
          Next();
          settings.threads.reset();
        } else {
          settings.threads = ParseExpression();
        }
      } else if (word == "backend") {
        const Token& value = Peek();
        settings.backend = ExpectIdentifier("auto, simd or scalar");
        if (settings.backend != "auto" && settings.backend != "simd" &&
            settings.backend != "scalar") {
          Fail("Unknown backend '" + settings.backend +
                   "' (use auto, simd or scalar)",
               value);
        }
      } else if (word == "fusion") {
        settings.fusion = ParseExpression();
      } else {
        Fail("Unknown run setting '" + word +
                 "' (use seed, threads, backend or fusion)",
             name);
      }
      ExpectEndOfStatement();
      SkipEndOfStatements();
    }
    Next();
    ExpectEndOfStatement();
  }

  // ------------------------------------------------------- OpenQASM

  void ParseQasmProgram() {
    Next();  // OPENQASM
    const Token& version = Peek();
    if (version.kind != TokenKind::kNumber ||
        (version.number < 2.0 || version.number >= 4.0)) {
      Fail("neQsim reads OpenQASM 2 and 3", version);
    }
    Next();
    ExpectEndOfStatement();
    ProgramPart part;
    SkipEndOfStatements();
    while (Peek().kind != TokenKind::kEndOfFile) {
      const Token& first = Peek();
      if (PeekIdentifier("include")) {
        Next();
        if (Peek().kind == TokenKind::kString) Next();
        ExpectEndOfStatement();
      } else if (PeekIdentifier("qreg") || PeekIdentifier("creg")) {
        const bool quantum = Next().text == "qreg";
        RegisterSpec register_spec;
        register_spec.location = first.location;
        register_spec.name = ExpectIdentifier("a register name");
        ExpectSymbol("[");
        register_spec.size = ParseExpression();
        ExpectSymbol("]");
        ExpectEndOfStatement();
        if (quantum) experiment_.registers.push_back(std::move(register_spec));
      } else if (PeekIdentifier("qubit") || PeekIdentifier("bit")) {
        const bool quantum = Next().text == "qubit";
        RegisterSpec register_spec;
        register_spec.location = first.location;
        register_spec.size = Expression::Number(1.0, first.location);
        if (PeekSymbol("[")) {
          Next();
          register_spec.size = ParseExpression();
          ExpectSymbol("]");
        }
        register_spec.name = ExpectIdentifier("a register name");
        if (PeekSymbol("=")) {  // bit[2] c = measure q;
          while (!AtEndOfStatement()) Next();
        }
        ExpectEndOfStatement();
        if (quantum) experiment_.registers.push_back(std::move(register_spec));
      } else if (PeekIdentifier("gate")) {
        ParseGateDefinition();
      } else if (PeekIdentifier("const")) {
        Next();
        if (Peek(1).kind == TokenKind::kIdentifier) Next();  // Type name.
        const std::string name = ExpectIdentifier("a constant name");
        ExpectSymbol("=");
        experiment_.constants.emplace_back(name, ParseExpression());
        ExpectEndOfStatement();
      } else if (PeekIdentifier("opaque")) {
        Fail("Opaque gates have no definition and cannot be simulated", first);
      } else {
        part.statements.push_back(ParseCircuitStatement());
      }
      SkipEndOfStatements();
    }
    // Trailing measurements are the sampled readout of the program.
    FinalMeasureSpec measure;
    while (!part.statements.empty() &&
           part.statements.back().kind == Statement::Kind::kMeasure) {
      Statement& last = part.statements.back();
      measure.location = last.location;
      measure.qubits.insert(measure.qubits.begin(), last.qubits.begin(),
                            last.qubits.end());
      part.statements.pop_back();
    }
    if (!measure.qubits.empty()) {
      measure.shots = Expression::Number(1024.0, measure.location);
      experiment_.final_measure = std::move(measure);
    }
    experiment_.program.push_back(std::move(part));
    if (experiment_.registers.empty()) {
      Fail("This OpenQASM program declares no qubits (qreg or qubit)",
           tokens_.front());
    }
  }

  std::vector<Token> tokens_;
  std::size_t position_ = 0;
  Experiment experiment_;
  std::vector<Diagnostic> warnings_;
};

}  // namespace

bool Experiment::HasAnneal() const {
  for (const ProgramPart& part : program) {
    if (part.is_anneal) return true;
  }
  return false;
}

ParseOutcome ParseExperiment(const std::string& source) {
  ParseOutcome outcome;
  try {
    Parser parser(Tokenize(source));
    Experiment experiment = parser.Run();
    outcome.diagnostics = parser.warnings();
    outcome.experiment = std::move(experiment);
  } catch (const ParseError& error) {
    Diagnostic diagnostic;
    diagnostic.location = error.location();
    diagnostic.message = error.what();
    outcome.diagnostics.push_back(std::move(diagnostic));
  }
  return outcome;
}

std::vector<std::string> KeywordNames() {
  return {"neqsim",     "qubits",   "init",     "const",    "gate",
          "unitary",    "circuit",  "pause",    "measure",  "expect",
          "for",        "in",       "barrier",  "ctrl",     "inv",
          "problem",    "ising",    "maxcut",   "qubo",     "partition",
          "spinglass",  "field",    "coupling", "offset",   "edge",
          "edges",      "entry",    "matrix",   "numbers",  "spins",
          "seed",       "fields",   "anneal",   "time",     "steps",
          "steps_per_unit_time",    "trotter",  "pause_every", "sweep",
          "observe",    "shots",    "run",      "threads",  "backend",
          "fusion",     "report",   "statistics", "over"};
}

}  // namespace neqsim
