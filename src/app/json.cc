#include "app/json.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace neqsim {

namespace {

void WriteString(const std::string& text, std::string* output) {
  *output += '"';
  for (char character : text) {
    switch (character) {
      case '"':
        *output += "\\\"";
        break;
      case '\\':
        *output += "\\\\";
        break;
      case '\n':
        *output += "\\n";
        break;
      case '\r':
        *output += "\\r";
        break;
      case '\t':
        *output += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(character) < 0x20) {
          char escaped[8];
          std::snprintf(escaped, sizeof(escaped), "\\u%04x",
                        static_cast<unsigned>(character));
          *output += escaped;
        } else {
          *output += character;
        }
    }
  }
  *output += '"';
}

class JsonParser {
 public:
  explicit JsonParser(const std::string& text) : text_(text) {}

  JsonValue ParseDocument() {
    JsonValue value = ParseValue();
    SkipSpace();
    if (position_ != text_.size()) Fail("unexpected text after the value");
    return value;
  }

 private:
  [[noreturn]] void Fail(const std::string& message) {
    throw std::runtime_error("JSON: " + message + " at offset " +
                             std::to_string(position_));
  }

  void SkipSpace() {
    while (position_ < text_.size() &&
           std::isspace(static_cast<unsigned char>(text_[position_]))) {
      ++position_;
    }
  }

  bool Consume(const char* word) {
    const std::size_t length = std::char_traits<char>::length(word);
    if (text_.compare(position_, length, word) == 0) {
      position_ += length;
      return true;
    }
    return false;
  }

  JsonValue ParseValue() {
    SkipSpace();
    if (position_ >= text_.size()) Fail("unexpected end");
    const char character = text_[position_];
    if (character == '{') return ParseObject();
    if (character == '[') return ParseArray();
    if (character == '"') return JsonValue(ParseString());
    if (Consume("true")) return JsonValue(true);
    if (Consume("false")) return JsonValue(false);
    if (Consume("null")) return JsonValue();
    return ParseNumber();
  }

  JsonValue ParseObject() {
    ++position_;
    JsonValue object = JsonValue::Object();
    SkipSpace();
    if (position_ < text_.size() && text_[position_] == '}') {
      ++position_;
      return object;
    }
    while (true) {
      SkipSpace();
      if (position_ >= text_.size() || text_[position_] != '"') {
        Fail("expected a key");
      }
      const std::string key = ParseString();
      SkipSpace();
      if (position_ >= text_.size() || text_[position_] != ':') {
        Fail("expected ':'");
      }
      ++position_;
      object.Set(key, ParseValue());
      SkipSpace();
      if (position_ < text_.size() && text_[position_] == ',') {
        ++position_;
        continue;
      }
      if (position_ < text_.size() && text_[position_] == '}') {
        ++position_;
        return object;
      }
      Fail("expected ',' or '}'");
    }
  }

  JsonValue ParseArray() {
    ++position_;
    JsonValue array = JsonValue::Array();
    SkipSpace();
    if (position_ < text_.size() && text_[position_] == ']') {
      ++position_;
      return array;
    }
    while (true) {
      array.Append(ParseValue());
      SkipSpace();
      if (position_ < text_.size() && text_[position_] == ',') {
        ++position_;
        continue;
      }
      if (position_ < text_.size() && text_[position_] == ']') {
        ++position_;
        return array;
      }
      Fail("expected ',' or ']'");
    }
  }

  std::string ParseString() {
    ++position_;
    std::string result;
    while (position_ < text_.size() && text_[position_] != '"') {
      char character = text_[position_++];
      if (character == '\\') {
        if (position_ >= text_.size()) Fail("bad escape");
        const char escape = text_[position_++];
        switch (escape) {
          case 'n':
            character = '\n';
            break;
          case 't':
            character = '\t';
            break;
          case 'r':
            character = '\r';
            break;
          case 'u': {
            if (position_ + 4 > text_.size()) Fail("bad \\u escape");
            const unsigned code = static_cast<unsigned>(
                std::strtoul(text_.substr(position_, 4).c_str(), nullptr, 16));
            position_ += 4;
            if (code < 0x80) {
              character = static_cast<char>(code);
            } else if (code < 0x800) {
              result += static_cast<char>(0xC0 | (code >> 6));
              character = static_cast<char>(0x80 | (code & 0x3F));
            } else {
              result += static_cast<char>(0xE0 | (code >> 12));
              result += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
              character = static_cast<char>(0x80 | (code & 0x3F));
            }
            break;
          }
          default:
            character = escape;  // \" \\ \/
        }
      }
      result += character;
    }
    if (position_ >= text_.size()) Fail("unterminated string");
    ++position_;
    return result;
  }

  JsonValue ParseNumber() {
    const char* begin = text_.c_str() + position_;
    char* end = nullptr;
    const double value = std::strtod(begin, &end);
    if (end == begin) Fail("expected a value");
    position_ += static_cast<std::size_t>(end - begin);
    return JsonValue(value);
  }

  const std::string& text_;
  std::size_t position_ = 0;
};

}  // namespace

const std::string& JsonValue::AsString() const {
  static const std::string kEmpty;
  return kind_ == Kind::kString ? string_ : kEmpty;
}

void JsonValue::Append(JsonValue value) {
  kind_ = Kind::kArray;
  items_.push_back(std::move(value));
}

void JsonValue::Set(const std::string& key, JsonValue value) {
  kind_ = Kind::kObject;
  for (auto& [existing, stored] : members_) {
    if (existing == key) {
      stored = std::move(value);
      return;
    }
  }
  members_.emplace_back(key, std::move(value));
}

const JsonValue& JsonValue::Get(const std::string& key) const {
  static const JsonValue kNull;
  for (const auto& [existing, stored] : members_) {
    if (existing == key) return stored;
  }
  return kNull;
}

bool JsonValue::Has(const std::string& key) const {
  for (const auto& member : members_) {
    if (member.first == key) return true;
  }
  return false;
}

std::string JsonValue::Write() const {
  std::string output;
  WriteTo(&output, 0);
  output += '\n';
  return output;
}

void JsonValue::WriteTo(std::string* output, int indent) const {
  const std::string pad(static_cast<std::size_t>(indent + 2), ' ');
  const std::string closing(static_cast<std::size_t>(indent), ' ');
  switch (kind_) {
    case Kind::kNull:
      *output += "null";
      return;
    case Kind::kBoolean:
      *output += boolean_ ? "true" : "false";
      return;
    case Kind::kNumber: {
      if (!std::isfinite(number_)) {
        *output += "null";
        return;
      }
      char buffer[32];
      std::snprintf(buffer, sizeof(buffer), "%.17g", number_);
      *output += buffer;
      return;
    }
    case Kind::kString:
      WriteString(string_, output);
      return;
    case Kind::kArray: {
      if (items_.empty()) {
        *output += "[]";
        return;
      }
      // Arrays of plain numbers stay on one line.
      bool flat = true;
      for (const JsonValue& item : items_) {
        if (item.kind_ == Kind::kArray || item.kind_ == Kind::kObject) {
          flat = false;
        }
      }
      *output += '[';
      for (std::size_t i = 0; i < items_.size(); ++i) {
        if (i > 0) *output += flat ? ", " : ",";
        if (!flat) *output += "\n" + pad;
        items_[i].WriteTo(output, indent + 2);
      }
      if (!flat) *output += "\n" + closing;
      *output += ']';
      return;
    }
    case Kind::kObject: {
      if (members_.empty()) {
        *output += "{}";
        return;
      }
      *output += '{';
      for (std::size_t i = 0; i < members_.size(); ++i) {
        *output += (i > 0 ? ",\n" : "\n") + pad;
        WriteString(members_[i].first, output);
        *output += ": ";
        members_[i].second.WriteTo(output, indent + 2);
      }
      *output += "\n" + closing + '}';
      return;
    }
  }
}

JsonValue JsonValue::Parse(const std::string& text) {
  return JsonParser(text).ParseDocument();
}

}  // namespace neqsim
