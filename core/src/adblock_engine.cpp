#include "kin/adblock_engine.h"

#include <algorithm>
#include <cctype>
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
