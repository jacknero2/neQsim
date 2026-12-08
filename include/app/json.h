// A small JSON value type with a writer and a parser, for run records.
// Numbers are doubles; objects keep their keys in insertion order so the
// files read top-down the way they were written.

#ifndef NEQSIM_APP_JSON_H_
#define NEQSIM_APP_JSON_H_

#include <string>
#include <utility>
#include <vector>

namespace neqsim {

class JsonValue {
 public:
  enum class Kind { kNull, kBoolean, kNumber, kString, kArray, kObject };

  JsonValue() = default;
  JsonValue(bool value) : kind_(Kind::kBoolean), boolean_(value) {}
  JsonValue(double value) : kind_(Kind::kNumber), number_(value) {}
  JsonValue(int value) : JsonValue(static_cast<double>(value)) {}
  JsonValue(long long value) : JsonValue(static_cast<double>(value)) {}
  JsonValue(unsigned long long value)
      : JsonValue(static_cast<double>(value)) {}
  JsonValue(unsigned long value) : JsonValue(static_cast<double>(value)) {}
  JsonValue(std::string value)
      : kind_(Kind::kString), string_(std::move(value)) {}
  JsonValue(const char* value) : JsonValue(std::string(value)) {}

  static JsonValue Array() {
    JsonValue value;
    value.kind_ = Kind::kArray;
    return value;
  }
  static JsonValue Object() {
    JsonValue value;
    value.kind_ = Kind::kObject;
    return value;
  }

  Kind kind() const { return kind_; }
  bool IsNull() const { return kind_ == Kind::kNull; }

  // Accessors return a default (false, 0, "") for the wrong kind.
  bool AsBoolean() const { return kind_ == Kind::kBoolean && boolean_; }
  double AsNumber() const { return kind_ == Kind::kNumber ? number_ : 0.0; }
  const std::string& AsString() const;

  // Arrays.
  void Append(JsonValue value);
  const std::vector<JsonValue>& items() const { return items_; }

  // Objects: Set() replaces an existing key; Get() returns a null value
  // for a missing key.
  void Set(const std::string& key, JsonValue value);
  const JsonValue& Get(const std::string& key) const;
  bool Has(const std::string& key) const;
  const std::vector<std::pair<std::string, JsonValue>>& members() const {
    return members_;
  }

  // Indented text (2 spaces per level). Non-finite numbers are written as
  // null, since JSON has no infinity.
  std::string Write() const;

  // Parses `text`. Throws std::runtime_error on malformed input.
  static JsonValue Parse(const std::string& text);

 private:
  void WriteTo(std::string* output, int indent) const;

  Kind kind_ = Kind::kNull;
  bool boolean_ = false;
  double number_ = 0.0;
  std::string string_;
  std::vector<JsonValue> items_;
  std::vector<std::pair<std::string, JsonValue>> members_;
};

}  // namespace neqsim

#endif  // NEQSIM_APP_JSON_H_
