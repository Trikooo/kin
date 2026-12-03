#include "kin/when_expr.h"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <vector>
#if defined(_WIN32)
#include <regex>
#else
#include <regex.h>
#endif

namespace kin {

namespace {

enum class TokKind {
  kEof,
  kIdent,
  kString,
  kInt,
  kLParen,
  kRParen,
  kBang,
  kAnd,
  kOr,
  kEq,
  kNeq,
  kRegexMatch,
  kIn,
};

struct Token {
  TokKind kind = TokKind::kEof;
  std::string text;
  size_t col = 0;
};

struct LexResult {
  std::vector<Token> tokens;
  std::string error;
  size_t error_col = 0;
};

LexResult Lex(std::string_view src) {
  LexResult res;
  size_t i = 0;
  while (i < src.size()) {
    if (std::isspace(static_cast<unsigned char>(src[i]))) {
      ++i;
      continue;
    }
    size_t start = i;
    char c = src[i];
    if (c == '(') {
      res.tokens.push_back({TokKind::kLParen, "(", start});
      ++i;
    } else if (c == ')') {
      res.tokens.push_back({TokKind::kRParen, ")", start});
      ++i;
    } else if (c == '&' && i + 1 < src.size() && src[i + 1] == '&') {
      res.tokens.push_back({TokKind::kAnd, "&&", start});
      i += 2;
    } else if (c == '|' && i + 1 < src.size() && src[i + 1] == '|') {
      res.tokens.push_back({TokKind::kOr, "||", start});
      i += 2;
    } else if (c == '=' && i + 1 < src.size() && src[i + 1] == '=') {
      res.tokens.push_back({TokKind::kEq, "==", start});
      i += 2;
    } else if (c == '=' && i + 1 < src.size() && src[i + 1] == '~') {
      res.tokens.push_back({TokKind::kRegexMatch, "=~", start});
      i += 2;
    } else if (c == '!' && i + 1 < src.size() && src[i + 1] == '=') {
      res.tokens.push_back({TokKind::kNeq, "!=", start});
      i += 2;
    } else if (c == '!') {
      res.tokens.push_back({TokKind::kBang, "!", start});
      ++i;
    } else if (c == '"' || c == '\'') {
      char quote = c;
      ++i;
      std::string s;
      bool closed = false;
      while (i < src.size()) {
        if (src[i] == '\\' && i + 1 < src.size()) {
          s.push_back(src[i + 1]);
          i += 2;
        } else if (src[i] == quote) {
          closed = true;
          ++i;
          break;
        } else {
          s.push_back(src[i++]);
        }
      }
      if (!closed) {
        res.error = "Unterminated string literal";
        res.error_col = start;
        return res;
      }
      res.tokens.push_back({TokKind::kString, std::move(s), start});
    } else if (std::isdigit(static_cast<unsigned char>(c)) ||
               (c == '-' && i + 1 < src.size() && std::isdigit(static_cast<unsigned char>(src[i + 1])))) {
      if (c == '-') ++i;
      while (i < src.size() && std::isdigit(static_cast<unsigned char>(src[i]))) ++i;
      res.tokens.push_back({TokKind::kInt, std::string(src.substr(start, i - start)), start});
    } else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
      while (i < src.size() &&
             (std::isalnum(static_cast<unsigned char>(src[i])) || src[i] == '_' || src[i] == '.' || src[i] == '-')) {
        ++i;
      }
      std::string word(src.substr(start, i - start));
      if (word == "in") {
        res.tokens.push_back({TokKind::kIn, std::move(word), start});
      } else {
        res.tokens.push_back({TokKind::kIdent, std::move(word), start});
      }
    } else {
      res.error = std::string("Unexpected character '") + c + "'";
      res.error_col = start;
      return res;
    }
  }
  res.tokens.push_back({TokKind::kEof, "", src.size()});
  return res;
}

bool IsTruthy(const ContextValue& v) {
  if (auto* b = std::get_if<bool>(&v)) return *b;
  if (auto* n = std::get_if<int64_t>(&v)) return *n != 0;
  if (auto* s = std::get_if<std::string>(&v)) return !s->empty() && *s != "false";
  return false;
}

std::string AsString(const ContextValue& v) {
  if (auto* s = std::get_if<std::string>(&v)) return *s;
  if (auto* b = std::get_if<bool>(&v)) return *b ? "true" : "false";
  if (auto* n = std::get_if<int64_t>(&v)) return std::to_string(*n);
  return {};
}

bool ValuesEqual(const ContextValue& a, const ContextValue& b) {
  if (a.index() == b.index()) return a == b;
  return AsString(a) == AsString(b);
}

}  // namespace

#if !defined(_WIN32)
struct PosixRegex {
  regex_t re{};
  bool compiled = false;

  PosixRegex() = default;
  ~PosixRegex() {
    if (compiled) regfree(&re);
  }
  PosixRegex(const PosixRegex&) = delete;
  PosixRegex& operator=(const PosixRegex&) = delete;

  bool Compile(const std::string& pattern) {
    if (compiled) {
      regfree(&re);
      compiled = false;
    }
    if (regcomp(&re, pattern.c_str(), REG_EXTENDED | REG_NOSUB) == 0) {
      compiled = true;
      return true;
    }
    return false;
  }

  bool Search(const std::string& target) const {
    return compiled && regexec(&re, target.c_str(), 0, nullptr, 0) == 0;
  }
};
#endif

struct WhenExpr::Node {
  enum class Kind { kLitBool, kLitInt, kLitString, kIdent, kNot, kAnd, kOr, kEq, kNeq, kRegex, kIn };
  Kind kind = Kind::kLitBool;
  ContextValue lit = false;
  std::string ident;
  std::unique_ptr<Node> lhs;
  std::unique_ptr<Node> rhs;
#if defined(_WIN32)
  std::optional<std::regex> compiled_regex;
#else
  std::unique_ptr<PosixRegex> compiled_regex;
#endif

  ContextValue EvalValue(const EvalContext& ctx, bool as_rhs_bareword = false) const {
    switch (kind) {
      case Kind::kLitBool:
      case Kind::kLitInt:
      case Kind::kLitString:
        return lit;
      case Kind::kIdent: {
        if (const auto* val = ctx.Get(ident)) return *val;
        // Barewords like `normal`, `none`, `tab_list` on RHS of == / != evaluate as strings.
        if (as_rhs_bareword) return ident;
        return false;
      }
      default:
        return EvalBool(ctx);
    }
  }

  bool EvalBool(const EvalContext& ctx) const {
    switch (kind) {
      case Kind::kLitBool:
      case Kind::kLitInt:
      case Kind::kLitString:
        return IsTruthy(lit);
      case Kind::kIdent: {
        const auto* val = ctx.Get(ident);
        return val ? IsTruthy(*val) : false;
      }
      case Kind::kNot:
        return !lhs->EvalBool(ctx);
      case Kind::kAnd:
        return lhs->EvalBool(ctx) && rhs->EvalBool(ctx);
      case Kind::kOr:
        return lhs->EvalBool(ctx) || rhs->EvalBool(ctx);
      case Kind::kEq:
        return ValuesEqual(lhs->EvalValue(ctx, false), rhs->EvalValue(ctx, true));
      case Kind::kNeq:
        return !ValuesEqual(lhs->EvalValue(ctx, false), rhs->EvalValue(ctx, true));
      case Kind::kRegex: {
        if (!compiled_regex) return false;
        std::string target = AsString(lhs->EvalValue(ctx, false));
#if defined(_WIN32)
        return std::regex_search(target, *compiled_regex);
#else
        return compiled_regex->Search(target);
#endif
      }
      case Kind::kIn: {
        std::string needle = AsString(lhs->EvalValue(ctx, false));
        std::string hay = AsString(rhs->EvalValue(ctx, true));
        return !needle.empty() && hay.find(needle) != std::string::npos;
      }
    }
    return false;
  }
};

namespace {

class Parser {
 public:
  explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

  std::unique_ptr<WhenExpr::Node> ParseRoot() {
    auto node = ParseOr();
    if (!error_.empty()) return nullptr;
    if (Peek().kind != TokKind::kEof) {
      Fail("Unexpected token '" + Peek().text + "'", Peek().col);
      return nullptr;
    }
    return node;
  }

  const std::string& error() const { return error_; }
  size_t error_col() const { return error_col_; }

 private:
  const Token& Peek() const { return tokens_[pos_]; }
  const Token& Advance() { return tokens_[pos_++]; }

  void Fail(std::string msg, size_t col) {
    if (error_.empty()) {
      error_ = std::move(msg);
      error_col_ = col;
    }
  }

  std::unique_ptr<WhenExpr::Node> ParseOr() {
    auto left = ParseAnd();
    while (error_.empty() && Peek().kind == TokKind::kOr) {
      Advance();
      auto right = ParseAnd();
      auto node = std::make_unique<WhenExpr::Node>();
      node->kind = WhenExpr::Node::Kind::kOr;
      node->lhs = std::move(left);
      node->rhs = std::move(right);
      left = std::move(node);
    }
    return left;
  }

  std::unique_ptr<WhenExpr::Node> ParseAnd() {
    auto left = ParseComparison();
    while (error_.empty() && Peek().kind == TokKind::kAnd) {
      Advance();
      auto right = ParseComparison();
      auto node = std::make_unique<WhenExpr::Node>();
      node->kind = WhenExpr::Node::Kind::kAnd;
      node->lhs = std::move(left);
      node->rhs = std::move(right);
      left = std::move(node);
    }
    return left;
  }

  std::unique_ptr<WhenExpr::Node> ParseComparison() {
    auto left = ParseUnary();
    if (!error_.empty()) return nullptr;

    TokKind op = Peek().kind;
    if (op == TokKind::kEq || op == TokKind::kNeq || op == TokKind::kRegexMatch || op == TokKind::kIn) {
      size_t op_col = Peek().col;
      Advance();
      auto right = ParseUnary();
      if (!error_.empty()) return nullptr;

      auto node = std::make_unique<WhenExpr::Node>();
      if (op == TokKind::kEq) node->kind = WhenExpr::Node::Kind::kEq;
      else if (op == TokKind::kNeq) node->kind = WhenExpr::Node::Kind::kNeq;
      else if (op == TokKind::kIn) node->kind = WhenExpr::Node::Kind::kIn;
      else {
        node->kind = WhenExpr::Node::Kind::kRegex;
        std::string pattern;
        if (right->kind == WhenExpr::Node::Kind::kLitString) {
          pattern = std::get<std::string>(right->lit);
        } else if (right->kind == WhenExpr::Node::Kind::kIdent) {
          pattern = right->ident;
        } else {
          Fail("Regex operator '=~' expects a string pattern", op_col);
          return nullptr;
        }
#if defined(_WIN32)
        try {
          node->compiled_regex = std::regex(pattern, std::regex::ECMAScript);
        } catch (const std::regex_error&) {
          Fail("Invalid regex pattern: " + pattern, op_col);
          return nullptr;
        }
#else
        auto pre = std::make_unique<PosixRegex>();
        if (!pre->Compile(pattern)) {
          Fail("Invalid regex pattern: " + pattern, op_col);
          return nullptr;
        }
        node->compiled_regex = std::move(pre);
#endif
      }
      node->lhs = std::move(left);
      node->rhs = std::move(right);
      return node;
    }
    return left;
  }

  std::unique_ptr<WhenExpr::Node> ParseUnary() {
    if (Peek().kind == TokKind::kBang) {
      Advance();
      auto sub = ParseUnary();
      auto node = std::make_unique<WhenExpr::Node>();
      node->kind = WhenExpr::Node::Kind::kNot;
      node->lhs = std::move(sub);
      return node;
    }
    return ParsePrimary();
  }

  std::unique_ptr<WhenExpr::Node> ParsePrimary() {
    const Token& tok = Peek();
    if (tok.kind == TokKind::kLParen) {
      Advance();
      auto inner = ParseOr();
      if (Peek().kind != TokKind::kRParen) {
        Fail("Expected ')'", Peek().col);
        return nullptr;
      }
      Advance();
      return inner;
    }
    if (tok.kind == TokKind::kString) {
      auto node = std::make_unique<WhenExpr::Node>();
      node->kind = WhenExpr::Node::Kind::kLitString;
      node->lit = tok.text;
      Advance();
      return node;
    }
    if (tok.kind == TokKind::kInt) {
      auto node = std::make_unique<WhenExpr::Node>();
      node->kind = WhenExpr::Node::Kind::kLitInt;
      char* end = nullptr;
      errno = 0;
      long long val = std::strtoll(tok.text.c_str(), &end, 10);
      if (errno == ERANGE || end != tok.text.c_str() + tok.text.size()) {
        Fail("Invalid integer literal '" + tok.text + "'", tok.col);
        return nullptr;
      }
      node->lit = static_cast<int64_t>(val);
      Advance();
      return node;
    }
    if (tok.kind == TokKind::kIdent) {
      auto node = std::make_unique<WhenExpr::Node>();
      if (tok.text == "true") {
        node->kind = WhenExpr::Node::Kind::kLitBool;
        node->lit = true;
      } else if (tok.text == "false") {
        node->kind = WhenExpr::Node::Kind::kLitBool;
        node->lit = false;
      } else {
        node->kind = WhenExpr::Node::Kind::kIdent;
        node->ident = tok.text;
      }
      Advance();
      return node;
    }
    Fail("Expected expression, found '" + tok.text + "'", tok.col);
    return nullptr;
  }

  std::vector<Token> tokens_;
  size_t pos_ = 0;
  std::string error_;
  size_t error_col_ = 0;
};

}  // namespace

WhenExpr::WhenExpr() = default;
WhenExpr::~WhenExpr() = default;
WhenExpr::WhenExpr(WhenExpr&&) noexcept = default;
WhenExpr& WhenExpr::operator=(WhenExpr&&) noexcept = default;
WhenExpr::WhenExpr(std::unique_ptr<Node> root) : root_(std::move(root)) {}

WhenParseResult WhenExpr::Parse(std::string_view expr) {
  WhenParseResult out;
  if (expr.empty()) {
    auto node = std::make_unique<Node>();
    node->kind = Node::Kind::kLitBool;
    node->lit = true;
    out.expr = WhenExpr(std::move(node));
    return out;
  }

  auto lexed = Lex(expr);
  if (!lexed.error.empty()) {
    out.error = std::move(lexed.error);
    out.error_column = lexed.error_col;
    return out;
  }

  Parser parser(std::move(lexed.tokens));
  auto root = parser.ParseRoot();
  if (!parser.error().empty()) {
    out.error = parser.error();
    out.error_column = parser.error_col();
    return out;
  }

  out.expr = WhenExpr(std::move(root));
  return out;
}

bool WhenExpr::Evaluate(const EvalContext& ctx) const {
  return root_ ? root_->EvalBool(ctx) : true;
}

}  // namespace kin
