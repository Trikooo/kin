#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kin {

enum class ResourceType : uint16_t {
  kUnknown        = 0,
  kDocument       = 1 << 0,
  kScript         = 1 << 1,
  kImage          = 1 << 2,
  kStylesheet     = 1 << 3,
  kXmlHttpRequest = 1 << 4,
  kSubdocument    = 1 << 5,
  kFont           = 1 << 6,
  kMedia          = 1 << 7,
  kPing           = 1 << 8,
  kOther          = 1 << 9,
};

struct RequestInfo {
  std::string url;
  std::string source_url;  // Top-level page URL (for third-party & $domain checks)
  ResourceType type = ResourceType::kOther;
};

struct AdblockMatchResult {
  bool blocked = false;
  bool excepted = false;
  std::string matched_rule;
};

struct FilterListStats {
  size_t network_block_rules = 0;
  size_t network_exception_rules = 0;
  size_t cosmetic_rules = 0;
  size_t cosmetic_exception_rules = 0;
};

// Native C++20 ABP / EasyList / uBO-compatible ad & tracker blocker.
// Designed for sub-microsecond matching inside Chromium's URLLoaderThrottle.
class AdblockEngine {
 public:
  // Parses an EasyList / uBO filter list text (newline-delimited rules).
  FilterListStats LoadFilterList(std::string_view list_text);
  void Clear();

  // Versioned binary cache of the parsed rule set. Loading rebuilds the
  // lookup indexes without re-parsing the text lists. On failure the engine
  // is left untouched.
  bool SaveBinary(const std::string& path, std::string* error = nullptr) const;
  bool LoadBinary(const std::string& path, std::string* error = nullptr);

  // Evaluates whether a network request should be blocked.
  AdblockMatchResult ShouldBlock(const RequestInfo& req);

  // Returns CSS selectors to hide on `page_domain` (generic + domain-specific minus exceptions).
  std::vector<std::string> GetCosmeticSelectors(std::string_view page_domain) const;

  // Builds a single stylesheet ready for Chromium's DOCUMENT_START injection.
  std::string BuildCosmeticStylesheet(std::string_view page_domain) const;

  // Global and per-site toggle
  void SetGlobalEnabled(bool enabled) { global_enabled_ = enabled; }
  bool global_enabled() const { return global_enabled_; }
  void SetSiteDisabled(std::string_view domain, bool disabled);
  bool ToggleSite(std::string_view domain);
  bool IsSiteEnabled(std::string_view domain) const;

  uint64_t total_blocked() const { return total_blocked_; }
  uint64_t BlockedCountForSite(std::string_view domain) const;
  const FilterListStats& stats() const { return stats_; }

  static std::string ExtractHost(std::string_view url);
  static std::string ExtractRegistrableDomain(std::string_view host);

 private:
  struct NetworkRule {
    std::string raw;
    std::string pattern;          // Lowercased pattern
    std::string domain_anchor;    // Non-empty for ||domain.com^ rules
    std::string literal;          // Longest literal run, used as a fast prefilter
    bool is_exception = false;
    bool anchor_domain = false;
    bool anchor_start = false;
    bool anchor_end = false;
    int8_t third_party = 0;       // 0 = any, 1 = third-party only, -1 = first-party only
    uint16_t type_mask = 0;       // 0 = all types
    uint16_t neg_type_mask = 0;
    std::vector<std::string> include_domains;
    std::vector<std::string> exclude_domains;
  };

  struct CosmeticRule {
    std::string selector;
    bool is_exception = false;
    std::vector<std::string> include_domains;
    std::vector<std::string> exclude_domains;
  };

  void AddRuleLine(std::string_view raw_line);
  void RebuildIndexes();
  bool MatchesNetworkRule(const NetworkRule& rule,
                          std::string_view lower_url,
                          std::string_view req_host,
                          std::string_view src_host,
                          bool is_third_party,
                          ResourceType type) const;

  bool global_enabled_ = true;
  uint64_t total_blocked_ = 0;
  FilterListStats stats_;

  std::vector<NetworkRule> block_rules_;
  std::vector<NetworkRule> exception_rules_;
  // Fast domain-suffix index -> indices into block_rules_ / exception_rules_
  std::unordered_map<std::string, std::vector<size_t>> block_domain_index_;
  std::vector<size_t> block_generic_indices_;
  std::unordered_map<std::string, std::vector<size_t>> exc_domain_index_;
  std::vector<size_t> exc_generic_indices_;

  std::vector<CosmeticRule> generic_cosmetic_;
  std::unordered_map<std::string, std::vector<CosmeticRule>> domain_cosmetic_;
  std::unordered_set<std::string> disabled_sites_;
  std::unordered_map<std::string, uint64_t> blocked_by_site_;
};

}  // namespace kin
