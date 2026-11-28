#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>

namespace kin {

using ContextValue = std::variant<bool, int64_t, std::string>;

class EvalContext {
 public:
  void SetBool(std::string key, bool v) { values_[std::move(key)] = v; }
  void SetInt(std::string key, int64_t v) { values_[std::move(key)] = v; }
  void SetString(std::string key, std::string v) { values_[std::move(key)] = std::move(v); }

  const ContextValue* Get(const std::string& key) const {
    auto it = values_.find(key);
    return it == values_.end() ? nullptr : &it->second;
  }

 private:
  std::unordered_map<std::string, ContextValue> values_;
};

struct WhenParseResult;

class WhenExpr {
 public:
  struct Node;

  WhenExpr();
  ~WhenExpr();
  WhenExpr(const WhenExpr&) = delete;
  WhenExpr& operator=(const WhenExpr&) = delete;
  WhenExpr(WhenExpr&&) noexcept;
  WhenExpr& operator=(WhenExpr&&) noexcept;

  static WhenParseResult Parse(std::string_view expr);

  bool Evaluate(const EvalContext& ctx) const;

 private:
  explicit WhenExpr(std::unique_ptr<Node> root);
  std::unique_ptr<Node> root_;
};

struct WhenParseResult {
  std::optional<WhenExpr> expr;
  std::string error;
  size_t error_column = 0;

  bool ok() const { return expr.has_value(); }
};

}  // namespace kin
