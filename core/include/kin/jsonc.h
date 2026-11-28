#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kin {

struct JsonValue {
  using Array = std::vector<JsonValue>;
  using Object = std::map<std::string, JsonValue>;
  using Storage = std::variant<std::nullptr_t, bool, int64_t, double, std::string, Array, Object>;

  Storage value = nullptr;

  JsonValue();
  ~JsonValue();
  JsonValue(const JsonValue&);
  JsonValue& operator=(const JsonValue&);
  JsonValue(JsonValue&&) noexcept;
  JsonValue& operator=(JsonValue&&) noexcept;
  JsonValue(std::nullptr_t) : value(nullptr) {}
  JsonValue(bool b) : value(b) {}
  JsonValue(int64_t n) : value(n) {}
  JsonValue(int n) : value(static_cast<int64_t>(n)) {}
  JsonValue(double d) : value(d) {}
  JsonValue(std::string s) : value(std::move(s)) {}
  JsonValue(const char* s) : value(std::string(s)) {}
  JsonValue(Array a) : value(std::move(a)) {}
  JsonValue(Object o) : value(std::move(o)) {}

  bool IsNull() const { return std::holds_alternative<std::nullptr_t>(value); }
  bool IsBool() const { return std::holds_alternative<bool>(value); }
  bool IsInt() const { return std::holds_alternative<int64_t>(value); }
  bool IsNumber() const { return IsInt() || std::holds_alternative<double>(value); }
  bool IsString() const { return std::holds_alternative<std::string>(value); }
  bool IsArray() const { return std::holds_alternative<Array>(value); }
  bool IsObject() const { return std::holds_alternative<Object>(value); }

  bool AsBool(bool fallback = false) const {
    return IsBool() ? std::get<bool>(value) : fallback;
  }
  int64_t AsInt(int64_t fallback = 0) const {
    if (IsInt()) return std::get<int64_t>(value);
    if (std::holds_alternative<double>(value)) return static_cast<int64_t>(std::get<double>(value));
    return fallback;
  }
  const std::string& AsString() const {
    static const std::string kEmpty;
    return IsString() ? std::get<std::string>(value) : kEmpty;
  }
  const Array& AsArray() const {
    static const Array kEmpty;
    return IsArray() ? std::get<Array>(value) : kEmpty;
  }
  const Object& AsObject() const {
    static const Object kEmpty;
    return IsObject() ? std::get<Object>(value) : kEmpty;
  }

  const JsonValue* Get(const std::string& key) const {
    if (!IsObject()) return nullptr;
    const auto& obj = std::get<Object>(value);
    auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
  }

  std::string Dump(int indent = 2) const;
};

struct JsonParseResult {
  std::optional<JsonValue> value;
  std::string error;
  size_t line = 1;
  size_t column = 1;

  bool ok() const { return value.has_value(); }
};

// Parses JSONC (JSON with // and /* */ comments + trailing commas).
JsonParseResult ParseJsonc(std::string_view input);

}  // namespace kin
