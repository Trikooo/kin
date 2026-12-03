#include "kin/jsonc.h"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <sstream>

namespace kin {

namespace {

class JsoncParser {
 public:
  explicit JsoncParser(std::string_view src) : src_(src) {}

  JsonParseResult Parse() {
    SkipWsAndComments();
    if (!error_.empty()) return MakeError();
    auto val = ParseValue();
    if (!error_.empty()) return MakeError();
    SkipWsAndComments();
    if (!error_.empty()) return MakeError();
    if (pos_ < src_.size()) {
      Fail("Unexpected trailing content");
      return MakeError();
    }
    return JsonParseResult{std::move(val), {}, 1, 1};
  }

 private:
  JsonParseResult MakeError() const {
    return JsonParseResult{std::nullopt, error_, err_line_, err_col_};
  }

  void Fail(std::string msg) {
    if (error_.empty()) {
      error_ = std::move(msg);
      err_line_ = line_;
      err_col_ = col_;
    }
  }

  char Peek() const { return pos_ < src_.size() ? src_[pos_] : '\0'; }

  char Advance() {
    char c = src_[pos_++];
    if (c == '\n') {
      ++line_;
      col_ = 1;
    } else {
      ++col_;
    }
    return c;
  }

  void SkipWsAndComments() {
    while (pos_ < src_.size()) {
      char c = Peek();
      if (std::isspace(static_cast<unsigned char>(c))) {
        Advance();
      } else if (c == '/' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '/') {
        Advance();
        Advance();
        while (pos_ < src_.size() && Peek() != '\n') Advance();
      } else if (c == '/' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '*') {
        Advance();
        Advance();
        bool closed = false;
        while (pos_ + 1 < src_.size()) {
          if (src_[pos_] == '*' && src_[pos_ + 1] == '/') {
            Advance();
            Advance();
            closed = true;
            break;
          }
          Advance();
        }
        if (!closed) {
          Fail("Unterminated block comment");
          return;
        }
      } else {
        break;
      }
    }
  }

  JsonValue ParseValue() {
    SkipWsAndComments();
    if (!error_.empty()) return nullptr;
    if (pos_ >= src_.size()) {
      Fail("Unexpected end of input");
      return nullptr;
    }
    char c = Peek();
    if (c == '{') return ParseObject();
    if (c == '[') return ParseArray();
    if (c == '"') return ParseString();
    if (c == 't') return ParseLiteral("true", JsonValue(true));
    if (c == 'f') return ParseLiteral("false", JsonValue(false));
    if (c == 'n') return ParseLiteral("null", JsonValue(nullptr));
    if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return ParseNumber();

    Fail(std::string("Unexpected character '") + c + "'");
    return nullptr;
  }

  JsonValue ParseLiteral(std::string_view lit, JsonValue val) {
    if (src_.substr(pos_, lit.size()) != lit) {
      Fail("Invalid literal, expected " + std::string(lit));
      return nullptr;
    }
    for (size_t i = 0; i < lit.size(); ++i) Advance();
    return val;
  }

  JsonValue ParseString() {
    Advance();  // '"'
    std::string out;
    while (pos_ < src_.size()) {
      char c = Advance();
      if (c == '"') return JsonValue(std::move(out));
      if (c == '\\') {
        if (pos_ >= src_.size()) {
          Fail("Unterminated escape sequence");
          return nullptr;
        }
        char esc = Advance();
        switch (esc) {
          case '"':  out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/':  out.push_back('/'); break;
          case 'b':  out.push_back('\b'); break;
          case 'f':  out.push_back('\f'); break;
          case 'n':  out.push_back('\n'); break;
          case 'r':  out.push_back('\r'); break;
          case 't':  out.push_back('\t'); break;
          default:
            out.push_back(esc);
            break;
        }
      } else {
        out.push_back(c);
      }
    }
    Fail("Unterminated string");
    return nullptr;
  }

  JsonValue ParseNumber() {
    size_t start = pos_;
    if (Peek() == '-') Advance();
    while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(Peek()))) Advance();
    bool is_float = false;
    if (Peek() == '.') {
      is_float = true;
      Advance();
      while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(Peek()))) Advance();
    }
    if (Peek() == 'e' || Peek() == 'E') {
      is_float = true;
      Advance();
      if (Peek() == '+' || Peek() == '-') Advance();
      while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(Peek()))) Advance();
    }
    std::string num(src_.substr(start, pos_ - start));
    if (num.empty() || num == "-") {
      Fail("Invalid number: " + num);
      return nullptr;
    }
    errno = 0;
    char* end = nullptr;
    if (is_float) {
      double d = std::strtod(num.c_str(), &end);
      if (errno == ERANGE || end != num.c_str() + num.size()) {
        Fail("Invalid number: " + num);
        return nullptr;
      }
      return JsonValue(d);
    }
    long long v = std::strtoll(num.c_str(), &end, 10);
    if (errno == ERANGE || end != num.c_str() + num.size()) {
      Fail("Invalid number: " + num);
      return nullptr;
    }
    return JsonValue(static_cast<int64_t>(v));
  }

  JsonValue ParseArray() {
    Advance();  // '['
    JsonValue::Array arr;
    while (error_.empty()) {
      SkipWsAndComments();
      if (!error_.empty()) return nullptr;
      if (Peek() == ']') {
        Advance();
        return JsonValue(std::move(arr));
      }
      arr.push_back(ParseValue());
      if (!error_.empty()) return nullptr;
      SkipWsAndComments();
      if (Peek() == ',') {
        Advance();
        continue;
      }
      if (Peek() == ']') {
        Advance();
        return JsonValue(std::move(arr));
      }
      Fail("Expected ',' or ']' in array");
      return nullptr;
    }
    return nullptr;
  }

  JsonValue ParseObject() {
    Advance();  // '{'
    JsonValue::Object obj;
    while (error_.empty()) {
      SkipWsAndComments();
      if (!error_.empty()) return nullptr;
      if (Peek() == '}') {
        Advance();
        return JsonValue(std::move(obj));
      }
      if (Peek() != '"') {
        Fail("Expected string key in object");
        return nullptr;
      }
      JsonValue key_val = ParseString();
      if (!error_.empty()) return nullptr;
      SkipWsAndComments();
      if (Peek() != ':') {
        Fail("Expected ':' after object key");
        return nullptr;
      }
      Advance();
      JsonValue val = ParseValue();
      if (!error_.empty()) return nullptr;
      obj[key_val.AsString()] = std::move(val);
      SkipWsAndComments();
      if (Peek() == ',') {
        Advance();
        continue;
      }
      if (Peek() == '}') {
        Advance();
        return JsonValue(std::move(obj));
      }
      Fail("Expected ',' or '}' in object");
      return nullptr;
    }
    return nullptr;
  }

  std::string_view src_;
  size_t pos_ = 0;
  size_t line_ = 1;
  size_t col_ = 1;
  std::string error_;
  size_t err_line_ = 1;
  size_t err_col_ = 1;
};

void DumpEscaped(const std::string& s, std::ostringstream& os) {
  os << '"';
  for (char c : s) {
    switch (c) {
      case '"':  os << "\\\""; break;
      case '\\': os << "\\\\"; break;
      case '\n': os << "\\n"; break;
      case '\r': os << "\\r"; break;
      case '\t': os << "\\t"; break;
      default:   os << c; break;
    }
  }
  os << '"';
}

void DumpImpl(const JsonValue& v, std::ostringstream& os, int indent, int depth) {
  if (v.IsNull()) {
    os << "null";
  } else if (v.IsBool()) {
    os << (v.AsBool() ? "true" : "false");
  } else if (v.IsInt()) {
    os << std::get<int64_t>(v.value);
  } else if (std::holds_alternative<double>(v.value)) {
    os << std::get<double>(v.value);
  } else if (v.IsString()) {
    DumpEscaped(v.AsString(), os);
  } else if (v.IsArray()) {
    const auto& arr = v.AsArray();
    if (arr.empty()) {
      os << "[]";
      return;
    }
    os << "[\n";
    for (size_t i = 0; i < arr.size(); ++i) {
      os << std::string((depth + 1) * indent, ' ');
      DumpImpl(arr[i], os, indent, depth + 1);
      if (i + 1 < arr.size()) os << ',';
      os << '\n';
    }
    os << std::string(depth * indent, ' ') << ']';
  } else if (v.IsObject()) {
    const auto& obj = v.AsObject();
    if (obj.empty()) {
      os << "{}";
      return;
    }
    os << "{\n";
    size_t idx = 0;
    for (const auto& [k, val] : obj) {
      os << std::string((depth + 1) * indent, ' ');
      DumpEscaped(k, os);
      os << ": ";
      DumpImpl(val, os, indent, depth + 1);
      if (++idx < obj.size()) os << ',';
      os << '\n';
    }
    os << std::string(depth * indent, ' ') << '}';
  }
}

}  // namespace

JsonValue::JsonValue() = default;
JsonValue::~JsonValue() = default;
JsonValue::JsonValue(const JsonValue&) = default;
JsonValue& JsonValue::operator=(const JsonValue&) = default;
JsonValue::JsonValue(JsonValue&&) noexcept = default;
JsonValue& JsonValue::operator=(JsonValue&&) noexcept = default;

std::string JsonValue::Dump(int indent) const {
  std::ostringstream os;
  DumpImpl(*this, os, indent, 0);
  return os.str();
}

JsonParseResult ParseJsonc(std::string_view input) {
  JsoncParser parser(input);
  return parser.Parse();
}

}  // namespace kin
