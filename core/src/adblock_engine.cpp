#include "kin/adblock_engine.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>

namespace kin {

namespace {

std::string ToLowerAscii(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (unsigned char c : sv) out.push_back(static_cast<char>(std::tolower(c)));
  return out;
}

std::string_view TrimSv(std::string_view sv) {
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
  return sv;
}

bool IsSeparator(char c) {
  return !(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '%');
}

bool HostMatchesDomain(std::string_view host, std::string_view domain) {
  if (host == domain) return true;
  if (host.size() > domain.size() &&
      host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
      host[host.size() - domain.size() - 1] == '.') {
    return true;
  }
  return false;
}

// Matches ABP wildcard pattern (`*` and `^` separator) starting at `start_pos` in `text`.
bool MatchAbpPatternAt(std::string_view pattern, std::string_view text, size_t start_pos, bool anchor_end) {
  size_t pi = 0;
  size_t ti = start_pos;
  size_t star_pi = std::string_view::npos;
  size_t star_ti = 0;

  while (pi < pattern.size()) {
    char pc = pattern[pi];
    if (pc == '*') {
      star_pi = ++pi;
      star_ti = ti;
    } else if (pc == '^') {
      if (ti == text.size()) {
        ++pi;
      } else if (IsSeparator(text[ti])) {
        ++pi;
        ++ti;
      } else if (star_pi != std::string_view::npos && star_ti < text.size()) {
        ti = ++star_ti;
        pi = star_pi;
      } else {
        return false;
      }
    } else {
      if (ti < text.size() && text[ti] == pc) {
        ++pi;
        ++ti;
      } else if (star_pi != std::string_view::npos && star_ti < text.size()) {
        ti = ++star_ti;
        pi = star_pi;
      } else {
        return false;
      }
    }
  }
  return anchor_end ? (ti == text.size()) : true;
}

bool MatchAbpPattern(std::string_view pattern, std::string_view text, bool anchor_start, bool anchor_end) {
  if (pattern.empty()) return true;
  if (anchor_start) return MatchAbpPatternAt(pattern, text, 0, anchor_end);
  for (size_t i = 0; i <= text.size(); ++i) {
    if (MatchAbpPatternAt(pattern, text, i, anchor_end)) return true;
  }
  return false;
}

uint16_t ParseTypeOption(std::string_view opt) {
  if (opt == "document") return static_cast<uint16_t>(ResourceType::kDocument);
  if (opt == "script") return static_cast<uint16_t>(ResourceType::kScript);
  if (opt == "image") return static_cast<uint16_t>(ResourceType::kImage);
  if (opt == "stylesheet") return static_cast<uint16_t>(ResourceType::kStylesheet);
  if (opt == "xmlhttprequest" || opt == "xhr") return static_cast<uint16_t>(ResourceType::kXmlHttpRequest);
  if (opt == "subdocument") return static_cast<uint16_t>(ResourceType::kSubdocument);
  if (opt == "font") return static_cast<uint16_t>(ResourceType::kFont);
  if (opt == "media") return static_cast<uint16_t>(ResourceType::kMedia);
  if (opt == "ping") return static_cast<uint16_t>(ResourceType::kPing);
  if (opt == "other") return static_cast<uint16_t>(ResourceType::kOther);
  return 0;
}

std::vector<std::string> Split(std::string_view sv, char delim) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos <= sv.size()) {
    size_t next = sv.find(delim, pos);
    if (next == std::string_view::npos) {
      out.emplace_back(sv.substr(pos));
      break;
    }
    out.emplace_back(sv.substr(pos, next - pos));
    pos = next + 1;
  }
  return out;
}

// Extracts leading hostname token from `||host.com^...` for hash-map indexing.
std::string ExtractAnchorHost(std::string_view pat) {
  size_t end = 0;
  while (end < pat.size()) {
    char c = pat[end];
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-') {
      ++end;
    } else {
      break;
    }
  }
  if (end == 0) return {};
  std::string host(pat.substr(0, end));
  if (host.find('.') == std::string::npos) return {};
  return host;
}

// --- Binary filter cache -----------------------------------------------------

constexpr char kCacheMagic[8] = {'K', 'I', 'N', 'F', 'I', 'L', 'T', '1'};
constexpr uint32_t kCacheVersion = 1;
constexpr uint64_t kMaxCacheBytes = 512ull * 1024 * 1024;
constexpr uint32_t kMaxCacheString = 128u * 1024 * 1024;
constexpr uint32_t kMaxCacheItems = 20'000'000;

void AppendU8(std::string& out, uint8_t v) {
  out.push_back(static_cast<char>(v));
}

void AppendU16(std::string& out, uint16_t v) {
  out.push_back(static_cast<char>(v & 0xff));
  out.push_back(static_cast<char>((v >> 8) & 0xff));
}

void AppendU32(std::string& out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (i * 8)) & 0xff));
}

void AppendU64(std::string& out, uint64_t v) {
  for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((v >> (i * 8)) & 0xff));
}

void AppendString(std::string& out, std::string_view s) {
  AppendU32(out, static_cast<uint32_t>(s.size()));
  out.append(s.data(), s.size());
}

class CacheReader {
 public:
  explicit CacheReader(std::string_view data) : data_(data) {}

  bool ReadU8(uint8_t* out) {
    if (pos_ >= data_.size()) return false;
    *out = static_cast<uint8_t>(data_[pos_++]);
    return true;
  }

  bool ReadU16(uint16_t* out) {
    if (data_.size() - pos_ < 2) return false;
    *out = 0;
    for (int i = 0; i < 2; ++i) {
      *out |= static_cast<uint16_t>(static_cast<unsigned char>(data_[pos_++])) << (i * 8);
    }
    return true;
  }

  bool ReadU32(uint32_t* out) {
    if (data_.size() - pos_ < 4) return false;
    *out = 0;
    for (int i = 0; i < 4; ++i) {
      *out |= static_cast<uint32_t>(static_cast<unsigned char>(data_[pos_++])) << (i * 8);
    }
    return true;
  }

  bool ReadU64(uint64_t* out) {
    if (data_.size() - pos_ < 8) return false;
    *out = 0;
    for (int i = 0; i < 8; ++i) {
      *out |= static_cast<uint64_t>(static_cast<unsigned char>(data_[pos_++])) << (i * 8);
    }
    return true;
  }

  bool ReadBytes(char* out, size_t n) {
    if (n > data_.size() - pos_) return false;
    std::memcpy(out, data_.data() + pos_, n);
    pos_ += n;
    return true;
  }

  bool ReadString(std::string* out) {
    uint32_t len = 0;
    if (!ReadU32(&len)) return false;
    if (len > kMaxCacheString || len > data_.size() - pos_) return false;
    out->assign(data_.data() + pos_, len);
    pos_ += len;
    return true;
  }

  size_t remaining() const { return data_.size() - pos_; }
  bool AtEnd() const { return pos_ == data_.size(); }

 private:
  std::string_view data_;
  size_t pos_ = 0;
};

}  // namespace

std::string AdblockEngine::ExtractHost(std::string_view url) {
  size_t scheme = url.find("://");
  size_t start = (scheme == std::string_view::npos) ? 0 : (scheme + 3);
  size_t end = start;
  while (end < url.size() && url[end] != '/' && url[end] != '?' && url[end] != '#' && url[end] != ':') {
    ++end;
  }
  return ToLowerAscii(url.substr(start, end - start));
}

std::string AdblockEngine::ExtractRegistrableDomain(std::string_view host) {
  std::string h = ToLowerAscii(host);
  if (h.empty()) return h;
  size_t last_dot = h.rfind('.');
  if (last_dot == std::string::npos || last_dot == 0) return h;
  size_t prev_dot = h.rfind('.', last_dot - 1);
  if (prev_dot == std::string::npos) return h;
  return h.substr(prev_dot + 1);
}

void AdblockEngine::Clear() {
  stats_ = {};
  block_rules_.clear();
  exception_rules_.clear();
  block_domain_index_.clear();
  block_generic_indices_.clear();
  exc_domain_index_.clear();
  exc_generic_indices_.clear();
  generic_cosmetic_.clear();
  domain_cosmetic_.clear();
}

void AdblockEngine::RebuildIndexes() {
  block_domain_index_.clear();
  block_generic_indices_.clear();
  exc_domain_index_.clear();
  exc_generic_indices_.clear();

  for (size_t i = 0; i < block_rules_.size(); ++i) {
    const auto& rule = block_rules_[i];
    if (!rule.domain_anchor.empty()) {
      block_domain_index_[rule.domain_anchor].push_back(i);
    } else {
      block_generic_indices_.push_back(i);
    }
  }
  for (size_t i = 0; i < exception_rules_.size(); ++i) {
    const auto& rule = exception_rules_[i];
    if (!rule.domain_anchor.empty()) {
      exc_domain_index_[rule.domain_anchor].push_back(i);
    } else {
      exc_generic_indices_.push_back(i);
    }
  }
}

bool AdblockEngine::SaveBinary(const std::string& path, std::string* error) const {
  std::string out;
  out.append(kCacheMagic, sizeof(kCacheMagic));
  AppendU32(out, kCacheVersion);
  AppendU32(out, 0);  // reserved

  AppendU64(out, stats_.network_block_rules);
  AppendU64(out, stats_.network_exception_rules);
  AppendU64(out, stats_.cosmetic_rules);
  AppendU64(out, stats_.cosmetic_exception_rules);

  auto write_strings = [&out](const std::vector<std::string>& values) {
    AppendU32(out, static_cast<uint32_t>(values.size()));
    for (const auto& value : values) AppendString(out, value);
  };

  auto write_network = [&out, &write_strings](const NetworkRule& rule) {
    AppendString(out, rule.raw);
    AppendString(out, rule.pattern);
    AppendString(out, rule.domain_anchor);
    uint8_t flags = 0;
    if (rule.anchor_domain) flags |= 0x01;
    if (rule.anchor_start) flags |= 0x02;
    if (rule.anchor_end) flags |= 0x04;
    AppendU8(out, flags);
    AppendU8(out, static_cast<uint8_t>(rule.third_party));
    AppendU16(out, rule.type_mask);
    AppendU16(out, rule.neg_type_mask);
    write_strings(rule.include_domains);
    write_strings(rule.exclude_domains);
  };

  auto write_cosmetic = [&out, &write_strings](const CosmeticRule& rule) {
    AppendString(out, rule.selector);
    AppendU8(out, rule.is_exception ? 1 : 0);
    write_strings(rule.include_domains);
    write_strings(rule.exclude_domains);
  };

  AppendU32(out, static_cast<uint32_t>(block_rules_.size()));
  for (const auto& rule : block_rules_) write_network(rule);

  AppendU32(out, static_cast<uint32_t>(exception_rules_.size()));
  for (const auto& rule : exception_rules_) write_network(rule);

  AppendU32(out, static_cast<uint32_t>(generic_cosmetic_.size()));
  for (const auto& rule : generic_cosmetic_) write_cosmetic(rule);

  // Sort domain keys so the cache is deterministic across runs.
  std::vector<const std::string*> domains;
  domains.reserve(domain_cosmetic_.size());
  for (const auto& [domain, unused] : domain_cosmetic_) {
    (void)unused;
    domains.push_back(&domain);
  }
  std::sort(domains.begin(), domains.end(),
            [](const std::string* a, const std::string* b) { return *a < *b; });

  AppendU32(out, static_cast<uint32_t>(domains.size()));
  for (const std::string* domain : domains) {
    AppendString(out, *domain);
    const auto& rules = domain_cosmetic_.at(*domain);
    AppendU32(out, static_cast<uint32_t>(rules.size()));
    for (const auto& rule : rules) write_cosmetic(rule);
  }

  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file) {
    if (error) *error = "cannot open filter cache for writing: " + path;
    return false;
  }
  file.write(out.data(), static_cast<std::streamsize>(out.size()));
  if (!file) {
    if (error) *error = "failed while writing filter cache: " + path;
    return false;
  }
  return true;
}

bool AdblockEngine::LoadBinary(const std::string& path, std::string* error) {
  auto fail = [error](std::string message) {
    if (error) *error = std::move(message);
    return false;
  };

  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) return fail("cannot open filter cache: " + path);

  std::streamoff end = file.tellg();
  if (end < 0 || static_cast<uint64_t>(end) > kMaxCacheBytes) {
    return fail("filter cache has an invalid size: " + path);
  }

  std::string data(static_cast<size_t>(end), '\0');
  file.seekg(0, std::ios::beg);
  if (!data.empty() &&
      !file.read(data.data(), static_cast<std::streamsize>(data.size()))) {
    return fail("failed while reading filter cache: " + path);
  }

  CacheReader reader(data);
  char magic[sizeof(kCacheMagic)] = {};
  if (!reader.ReadBytes(magic, sizeof(magic)) ||
      std::memcmp(magic, kCacheMagic, sizeof(magic)) != 0) {
    return fail("not a Kin filter cache: " + path);
  }

  uint32_t version = 0;
  uint32_t reserved = 0;
  if (!reader.ReadU32(&version) || version != kCacheVersion) {
    return fail("unsupported filter cache version: " + path);
  }
  if (!reader.ReadU32(&reserved)) return fail("truncated filter cache header");

  AdblockEngine loaded;
  uint64_t network_blocks = 0;
  uint64_t network_exceptions = 0;
  uint64_t cosmetic_rules = 0;
  uint64_t cosmetic_exceptions = 0;
  if (!reader.ReadU64(&network_blocks) || !reader.ReadU64(&network_exceptions) ||
      !reader.ReadU64(&cosmetic_rules) || !reader.ReadU64(&cosmetic_exceptions)) {
    return fail("truncated filter cache statistics");
  }
  loaded.stats_.network_block_rules = static_cast<size_t>(network_blocks);
  loaded.stats_.network_exception_rules = static_cast<size_t>(network_exceptions);
  loaded.stats_.cosmetic_rules = static_cast<size_t>(cosmetic_rules);
  loaded.stats_.cosmetic_exception_rules = static_cast<size_t>(cosmetic_exceptions);

  auto read_strings = [&reader](std::vector<std::string>* values) {
    uint32_t count = 0;
    if (!reader.ReadU32(&count)) return false;
    if (count > kMaxCacheItems || count > reader.remaining()) return false;
    values->clear();
    values->reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
      std::string value;
      if (!reader.ReadString(&value)) return false;
      values->push_back(std::move(value));
    }
    return true;
  };

  auto read_network = [&reader, &read_strings](NetworkRule* rule) {
    uint8_t flags = 0;
    uint8_t third_party = 0;
    uint16_t type_mask = 0;
    uint16_t neg_type_mask = 0;
    if (!reader.ReadString(&rule->raw) || !reader.ReadString(&rule->pattern) ||
        !reader.ReadString(&rule->domain_anchor)) {
      return false;
    }
    if (!reader.ReadU8(&flags) || !reader.ReadU8(&third_party) ||
        !reader.ReadU16(&type_mask) || !reader.ReadU16(&neg_type_mask)) {
      return false;
    }
    rule->anchor_domain = (flags & 0x01) != 0;
    rule->anchor_start = (flags & 0x02) != 0;
    rule->anchor_end = (flags & 0x04) != 0;
    rule->third_party = static_cast<int8_t>(third_party);
    rule->type_mask = type_mask;
    rule->neg_type_mask = neg_type_mask;
    return read_strings(&rule->include_domains) &&
           read_strings(&rule->exclude_domains);
  };

  auto read_cosmetic = [&reader, &read_strings](CosmeticRule* rule) {
    uint8_t is_exception = 0;
    if (!reader.ReadString(&rule->selector) || !reader.ReadU8(&is_exception)) {
      return false;
    }
    rule->is_exception = is_exception != 0;
    return read_strings(&rule->include_domains) &&
           read_strings(&rule->exclude_domains);
  };

  uint32_t block_count = 0;
  if (!reader.ReadU32(&block_count) || block_count > kMaxCacheItems ||
      block_count > reader.remaining()) {
    return fail("truncated block rule table");
  }
  loaded.block_rules_.reserve(block_count);
  for (uint32_t i = 0; i < block_count; ++i) {
    NetworkRule rule;
    if (!read_network(&rule)) return fail("truncated block rule");
    loaded.block_rules_.push_back(std::move(rule));
  }

  uint32_t exception_count = 0;
  if (!reader.ReadU32(&exception_count) || exception_count > kMaxCacheItems ||
      exception_count > reader.remaining()) {
    return fail("truncated exception rule table");
  }
  loaded.exception_rules_.reserve(exception_count);
  for (uint32_t i = 0; i < exception_count; ++i) {
    NetworkRule rule;
    if (!read_network(&rule)) return fail("truncated exception rule");
    rule.is_exception = true;
    loaded.exception_rules_.push_back(std::move(rule));
  }

  uint32_t cosmetic_count = 0;
  if (!reader.ReadU32(&cosmetic_count) || cosmetic_count > kMaxCacheItems ||
      cosmetic_count > reader.remaining()) {
    return fail("truncated cosmetic rule table");
  }
  loaded.generic_cosmetic_.reserve(cosmetic_count);
  for (uint32_t i = 0; i < cosmetic_count; ++i) {
    CosmeticRule rule;
    if (!read_cosmetic(&rule)) return fail("truncated cosmetic rule");
    loaded.generic_cosmetic_.push_back(std::move(rule));
  }

  uint32_t domain_count = 0;
  if (!reader.ReadU32(&domain_count) || domain_count > kMaxCacheItems ||
      domain_count > reader.remaining()) {
    return fail("truncated domain cosmetic table");
  }
  for (uint32_t i = 0; i < domain_count; ++i) {
    std::string domain;
    if (!reader.ReadString(&domain) || domain.empty()) {
      return fail("invalid domain in cosmetic table");
    }
    uint32_t rule_count = 0;
    if (!reader.ReadU32(&rule_count) || rule_count > kMaxCacheItems ||
        rule_count > reader.remaining()) {
      return fail("truncated domain cosmetic rules");
    }
    auto& rules = loaded.domain_cosmetic_[domain];
    rules.reserve(rule_count);
    for (uint32_t j = 0; j < rule_count; ++j) {
      CosmeticRule rule;
      if (!read_cosmetic(&rule)) return fail("truncated domain cosmetic rule");
      rules.push_back(std::move(rule));
    }
  }

  if (!reader.AtEnd()) return fail("trailing bytes in filter cache");

  loaded.stats_.network_block_rules = loaded.block_rules_.size();
  loaded.stats_.network_exception_rules = loaded.exception_rules_.size();
  loaded.RebuildIndexes();
  *this = std::move(loaded);
  return true;
}

FilterListStats AdblockEngine::LoadFilterList(std::string_view list_text) {
  size_t pos = 0;
  while (pos < list_text.size()) {
    size_t nl = list_text.find('\n', pos);
    std::string_view line = (nl == std::string_view::npos)
                                ? list_text.substr(pos)
                                : list_text.substr(pos, nl - pos);
    AddRuleLine(line);
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }
  return stats_;
}

void AdblockEngine::AddRuleLine(std::string_view raw_line) {
  std::string_view line = TrimSv(raw_line);
  if (line.empty() || line[0] == '!' || line[0] == '[') return;

  // Cosmetic rules: `domain1,domain2##selector` or `#@#` exception
  size_t exc_cos = line.find("#@#");
  size_t cos = (exc_cos != std::string_view::npos) ? exc_cos : line.find("##");
  if (cos != std::string_view::npos) {
    bool is_exc = (exc_cos != std::string_view::npos);
    std::string_view dom_part = line.substr(0, cos);
    std::string_view sel_part = line.substr(cos + (is_exc ? 3 : 2));
    if (sel_part.empty()) return;

    CosmeticRule cr;
    cr.selector = std::string(sel_part);
    cr.is_exception = is_exc;
    if (!dom_part.empty()) {
      for (const auto& d : Split(dom_part, ',')) {
        std::string ld = ToLowerAscii(TrimSv(d));
        if (ld.empty()) continue;
        if (ld[0] == '~') {
          cr.exclude_domains.push_back(ld.substr(1));
        } else {
          cr.include_domains.push_back(std::move(ld));
        }
      }
    }
    if (is_exc) {
      ++stats_.cosmetic_exception_rules;
    } else {
      ++stats_.cosmetic_rules;
    }
    if (cr.include_domains.empty()) {
      generic_cosmetic_.push_back(std::move(cr));
    } else {
      for (const auto& dom : cr.include_domains) {
        domain_cosmetic_[dom].push_back(cr);
      }
    }
    return;
  }

  // Network rule
  NetworkRule rule;
  rule.raw = std::string(line);
  std::string_view body = line;

  if (body.rfind("@@", 0) == 0) {
    rule.is_exception = true;
    body.remove_prefix(2);
  }

  // Split `$options`
  size_t dollar = body.rfind('$');
  std::string_view opts_sv;
  if (dollar != std::string_view::npos) {
    opts_sv = body.substr(dollar + 1);
    body = body.substr(0, dollar);
  }

  if (!opts_sv.empty()) {
    for (const auto& raw_opt : Split(opts_sv, ',')) {
      std::string opt = ToLowerAscii(TrimSv(raw_opt));
      if (opt.empty()) continue;
      if (opt == "third-party" || opt == "3p") {
        rule.third_party = 1;
      } else if (opt == "~third-party" || opt == "first-party" || opt == "1p") {
        rule.third_party = -1;
      } else if (opt.rfind("domain=", 0) == 0) {
        for (const auto& d : Split(std::string_view(opt).substr(7), '|')) {
          if (d.empty()) continue;
          if (d[0] == '~') rule.exclude_domains.push_back(d.substr(1));
          else rule.include_domains.push_back(d);
        }
      } else if (opt[0] == '~') {
        rule.neg_type_mask |= ParseTypeOption(std::string_view(opt).substr(1));
      } else {
        rule.type_mask |= ParseTypeOption(opt);
      }
    }
  }

  if (body.rfind("||", 0) == 0) {
    rule.anchor_domain = true;
    body.remove_prefix(2);
  } else if (!body.empty() && body[0] == '|') {
    rule.anchor_start = true;
    body.remove_prefix(1);
  }

  if (!body.empty() && body.back() == '|') {
    rule.anchor_end = true;
    body.remove_suffix(1);
  }

  rule.pattern = ToLowerAscii(body);
  if (rule.pattern.empty()) return;

  if (rule.anchor_domain) {
    rule.domain_anchor = ExtractAnchorHost(rule.pattern);
  }

  if (rule.is_exception) {
    size_t idx = exception_rules_.size();
    ++stats_.network_exception_rules;
    if (!rule.domain_anchor.empty()) {
      exc_domain_index_[rule.domain_anchor].push_back(idx);
    } else {
      exc_generic_indices_.push_back(idx);
    }
    exception_rules_.push_back(std::move(rule));
  } else {
    size_t idx = block_rules_.size();
    ++stats_.network_block_rules;
    if (!rule.domain_anchor.empty()) {
      block_domain_index_[rule.domain_anchor].push_back(idx);
    } else {
      block_generic_indices_.push_back(idx);
    }
    block_rules_.push_back(std::move(rule));
  }
}

bool AdblockEngine::MatchesNetworkRule(const NetworkRule& rule,
                                       std::string_view lower_url,
                                       std::string_view req_host,
                                       std::string_view src_host,
                                       bool is_third_party,
                                       ResourceType type) const {
  if (rule.third_party == 1 && !is_third_party) return false;
  if (rule.third_party == -1 && is_third_party) return false;

  uint16_t tbit = static_cast<uint16_t>(type);
  if (rule.type_mask != 0 && (rule.type_mask & tbit) == 0) return false;
  if (rule.neg_type_mask != 0 && (rule.neg_type_mask & tbit) != 0) return false;

  if (!rule.include_domains.empty()) {
    bool ok = false;
    for (const auto& d : rule.include_domains) {
      if (HostMatchesDomain(src_host, d)) {
        ok = true;
        break;
      }
    }
    if (!ok) return false;
  }
  for (const auto& d : rule.exclude_domains) {
    if (HostMatchesDomain(src_host, d)) return false;
  }

  if (rule.anchor_domain) {
    if (!rule.domain_anchor.empty() && !HostMatchesDomain(req_host, rule.domain_anchor)) {
      return false;
    }
    size_t scheme = lower_url.find("://");
    size_t host_start = (scheme == std::string_view::npos) ? 0 : (scheme + 3);
    // Walk subdomain labels of req_host inside lower_url
    size_t pos = host_start;
    size_t host_end = host_start + req_host.size();
    while (pos < host_end) {
      if (MatchAbpPatternAt(rule.pattern, lower_url, pos, rule.anchor_end)) return true;
      size_t dot = lower_url.find('.', pos);
      if (dot == std::string_view::npos || dot >= host_end) break;
      pos = dot + 1;
    }
    return false;
  }

  return MatchAbpPattern(rule.pattern, lower_url, rule.anchor_start, rule.anchor_end);
}

AdblockMatchResult AdblockEngine::ShouldBlock(const RequestInfo& req) {
  if (!global_enabled_) return {};

  std::string src_host = ExtractHost(req.source_url);
  if (!src_host.empty() && !IsSiteEnabled(src_host)) return {};

  std::string lower_url = ToLowerAscii(req.url);
  std::string req_host = ExtractHost(lower_url);
  std::string req_reg = ExtractRegistrableDomain(req_host);
  std::string src_reg = ExtractRegistrableDomain(src_host);
  bool is_third_party = !src_reg.empty() && !req_reg.empty() && (req_reg != src_reg);

  // Collect candidate host suffixes for O(labels) domain-index lookup
  std::vector<std::string> host_suffixes;
  if (!req_host.empty()) {
    std::string_view h = req_host;
    while (!h.empty()) {
      host_suffixes.emplace_back(h);
      size_t dot = h.find('.');
      if (dot == std::string_view::npos) break;
      h.remove_prefix(dot + 1);
    }
  }

  // 1. Check exception rules first (exceptions always win)
  for (const auto& suffix : host_suffixes) {
    auto it = exc_domain_index_.find(suffix);
    if (it == exc_domain_index_.end()) continue;
    for (size_t idx : it->second) {
      if (MatchesNetworkRule(exception_rules_[idx], lower_url, req_host, src_host, is_third_party, req.type)) {
        return {false, true, exception_rules_[idx].raw};
      }
    }
  }
  for (size_t idx : exc_generic_indices_) {
    if (MatchesNetworkRule(exception_rules_[idx], lower_url, req_host, src_host, is_third_party, req.type)) {
      return {false, true, exception_rules_[idx].raw};
    }
  }

  // 2. Check block rules
  for (const auto& suffix : host_suffixes) {
    auto it = block_domain_index_.find(suffix);
    if (it == block_domain_index_.end()) continue;
    for (size_t idx : it->second) {
      if (MatchesNetworkRule(block_rules_[idx], lower_url, req_host, src_host, is_third_party, req.type)) {
        ++total_blocked_;
        if (!src_host.empty()) ++blocked_by_site_[src_host];
        return {true, false, block_rules_[idx].raw};
      }
    }
  }
  for (size_t idx : block_generic_indices_) {
    if (MatchesNetworkRule(block_rules_[idx], lower_url, req_host, src_host, is_third_party, req.type)) {
      ++total_blocked_;
      if (!src_host.empty()) ++blocked_by_site_[src_host];
      return {true, false, block_rules_[idx].raw};
    }
  }

  return {};
}

std::vector<std::string> AdblockEngine::GetCosmeticSelectors(std::string_view page_domain) const {
  if (!global_enabled_ || !IsSiteEnabled(page_domain)) return {};
  std::string host = ToLowerAscii(page_domain);

  std::unordered_set<std::string> excluded;
  std::vector<std::string> candidates;

  auto collect = [&](const CosmeticRule& cr) {
    for (const auto& ex : cr.exclude_domains) {
      if (HostMatchesDomain(host, ex)) return;
    }
    if (cr.is_exception) {
      excluded.insert(cr.selector);
    } else {
      candidates.push_back(cr.selector);
    }
  };

  for (const auto& cr : generic_cosmetic_) collect(cr);

  std::string_view h = host;
  while (!h.empty()) {
    auto it = domain_cosmetic_.find(std::string(h));
    if (it != domain_cosmetic_.end()) {
      for (const auto& cr : it->second) collect(cr);
    }
    size_t dot = h.find('.');
    if (dot == std::string_view::npos) break;
    h.remove_prefix(dot + 1);
  }

  std::vector<std::string> out;
  std::unordered_set<std::string> seen;
  for (auto& sel : candidates) {
    if (excluded.count(sel) == 0 && seen.insert(sel).second) {
      out.push_back(std::move(sel));
    }
  }
  return out;
}

std::string AdblockEngine::BuildCosmeticStylesheet(std::string_view page_domain) const {
  auto selectors = GetCosmeticSelectors(page_domain);
  if (selectors.empty()) return {};
  std::ostringstream os;
  for (size_t i = 0; i < selectors.size(); ++i) {
    if (i > 0) os << ", ";
    os << selectors[i];
  }
  os << " { display: none !important; }";
  return os.str();
}

void AdblockEngine::SetSiteDisabled(std::string_view domain, bool disabled) {
  std::string d = ToLowerAscii(domain);
  if (disabled) disabled_sites_.insert(std::move(d));
  else disabled_sites_.erase(d);
}

bool AdblockEngine::ToggleSite(std::string_view domain) {
  std::string d = ToLowerAscii(domain);
  if (disabled_sites_.count(d) > 0) {
    disabled_sites_.erase(d);
    return true;  // Now enabled
  }
  disabled_sites_.insert(std::move(d));
  return false;  // Now disabled
}

bool AdblockEngine::IsSiteEnabled(std::string_view domain) const {
  if (domain.empty()) return true;
  std::string d = ToLowerAscii(domain);
  return disabled_sites_.count(d) == 0;
}

uint64_t AdblockEngine::BlockedCountForSite(std::string_view domain) const {
  auto it = blocked_by_site_.find(ToLowerAscii(domain));
  return it == blocked_by_site_.end() ? 0 : it->second;
}

}  // namespace kin
