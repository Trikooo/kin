#ifndef KIN_ADBLOCK_KIN_ADBLOCK_SERVICE_H_
#define KIN_ADBLOCK_KIN_ADBLOCK_SERVICE_H_

#include <cstdint>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/no_destructor.h"
#include "base/synchronization/lock.h"
#include "kin/adblock_engine.h"

namespace kin_adblock {

class KinAdblockService {
 public:
  static KinAdblockService* GetInstance();

  KinAdblockService(const KinAdblockService&) = delete;
  KinAdblockService& operator=(const KinAdblockService&) = delete;

  // Ensures filter lists are loaded (from binary cache or source lists).
  void EnsureInitialized();

  // Thread-safe network request check (called from URLLoaderThrottle / proxy).
  kin::AdblockMatchResult ShouldBlock(const kin::RequestInfo& req);

  // Thread-safe cosmetic stylesheet builder for a page host.
  std::string BuildCosmeticStylesheet(std::string_view page_domain);

  bool GlobalEnabled();
  void SetGlobalEnabled(bool enabled);
  bool ToggleSite(std::string_view domain);
  bool IsSiteEnabled(std::string_view domain);
  kin::FilterListStats Stats();
  uint64_t TotalBlocked();

  // Allows tests to load explicit rules without touching disk caches.
  void LoadFilterListForTesting(std::string_view rules_text);

 private:
  friend class base::NoDestructor<KinAdblockService>;
  KinAdblockService();
  ~KinAdblockService();

  void InitializeLocked();
  base::FilePath FindFilterListDirLocked() const;

  mutable base::Lock lock_;
  bool initialized_ = false;
  kin::AdblockEngine engine_;
};

}  // namespace kin_adblock

#endif  // KIN_ADBLOCK_KIN_ADBLOCK_SERVICE_H_
