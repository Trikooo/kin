#include "kin/adblock/kin_adblock_service.h"

#include <cstdlib>
#include <vector>

#include "base/base_paths.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/logging.h"
#include "base/path_service.h"

namespace kin_adblock {

namespace {

constexpr const char* kFilterListNames[] = {
    "kin_default_filters.txt",
    "easylist.txt",
    "easyprivacy.txt",
    "peter_lowe.txt",
};

base::FilePath GetCacheFilePath() {
  base::FilePath home;
  if (base::PathService::Get(base::DIR_HOME, &home)) {
    return home.Append(".cache").Append("kin").Append("filters.bin");
  }
  return base::FilePath("/tmp/kin_filters.bin");
}

}  // namespace

// static
KinAdblockService* KinAdblockService::GetInstance() {
  static base::NoDestructor<KinAdblockService> instance;
  return instance.get();
}

KinAdblockService::KinAdblockService() = default;
KinAdblockService::~KinAdblockService() = default;

void KinAdblockService::EnsureInitialized() {
  base::AutoLock auto_lock(lock_);
  if (!initialized_) {
    InitializeLocked();
  }
}

base::FilePath KinAdblockService::FindFilterListDirLocked() const {
  std::vector<base::FilePath> candidates;

  auto env = base::Environment::Create();
  if (auto custom = env->GetVar("KIN_FILTER_LISTS_DIR");
      custom.has_value() && !custom->empty()) {
    candidates.emplace_back(*custom);
  }

  base::FilePath exe_dir;
  if (base::PathService::Get(base::DIR_EXE, &exe_dir)) {
    candidates.push_back(exe_dir.Append("kin_filter_lists"));
    candidates.push_back(
        exe_dir.DirName().DirName().Append("kin").Append("filter_lists"));
  }

  base::FilePath home;
  if (base::PathService::Get(base::DIR_HOME, &home)) {
    candidates.push_back(home.Append(".config").Append("kin").Append("filter_lists"));
    candidates.push_back(
        home.Append("Projects").Append("kin").Append("chromium").Append("filter_lists"));
  }

  for (const auto& dir : candidates) {
    if (base::DirectoryExists(dir) &&
        base::PathExists(dir.Append("kin_default_filters.txt"))) {
      return dir;
    }
  }
  return {};
}

void KinAdblockService::InitializeLocked() {
  initialized_ = true;

  const base::FilePath filter_dir = FindFilterListDirLocked();
  std::vector<base::FilePath> list_paths;
  if (!filter_dir.empty()) {
    for (const char* name : kFilterListNames) {
      base::FilePath p = filter_dir.Append(name);
      if (base::PathExists(p)) {
        list_paths.push_back(std::move(p));
      }
    }
  }

  const base::FilePath cache_path = GetCacheFilePath();
  bool cache_fresh = false;
  base::File::Info cache_info;
  if (base::GetFileInfo(cache_path, &cache_info) && cache_info.size > 0) {
    cache_fresh = true;
    for (const auto& p : list_paths) {
      base::File::Info info;
      if (base::GetFileInfo(p, &info) &&
          info.last_modified > cache_info.last_modified) {
        cache_fresh = false;
        break;
      }
    }
  }

  auto env = base::Environment::Create();
  if (env->HasVar("KIN_REBUILD_FILTERS")) {
    cache_fresh = false;
  }

  bool loaded = false;
  if (cache_fresh) {
    std::string err;
    loaded = engine_.LoadBinary(cache_path.value(), &err);
    if (!loaded) {
      LOG(WARNING) << "Kin adblock: failed to load binary cache: " << err;
    }
  }

  if (!loaded && !list_paths.empty()) {
    engine_.Clear();
    for (const auto& p : list_paths) {
      std::string text;
      if (base::ReadFileToString(p, &text) && !text.empty()) {
        engine_.LoadFilterList(text);
      }
    }
    base::CreateDirectory(cache_path.DirName());
    std::string err;
    if (!engine_.SaveBinary(cache_path.value(), &err)) {
      LOG(WARNING) << "Kin adblock: failed to write binary cache: " << err;
    }
  }

  const auto& st = engine_.stats();
  VLOG(1) << "Kin adblock ready: " << st.network_block_rules
          << " network block rules, " << st.cosmetic_rules
          << " cosmetic rules (" << (loaded ? "binary cache" : "parsed") << ")";
}

kin::AdblockMatchResult KinAdblockService::ShouldBlock(
    const kin::RequestInfo& req) {
  base::AutoLock auto_lock(lock_);
  if (!initialized_) {
    InitializeLocked();
  }
  return engine_.ShouldBlock(req);
}

std::string KinAdblockService::BuildCosmeticStylesheet(
    std::string_view page_domain) {
  base::AutoLock auto_lock(lock_);
  if (!initialized_) {
    InitializeLocked();
  }
  return engine_.BuildCosmeticStylesheet(page_domain);
}

bool KinAdblockService::GlobalEnabled() {
  base::AutoLock auto_lock(lock_);
  if (!initialized_) {
    InitializeLocked();
  }
  return engine_.global_enabled();
}

void KinAdblockService::SetGlobalEnabled(bool enabled) {
  base::AutoLock auto_lock(lock_);
  if (!initialized_) {
    InitializeLocked();
  }
  engine_.SetGlobalEnabled(enabled);
}

bool KinAdblockService::ToggleSite(std::string_view domain) {
  base::AutoLock auto_lock(lock_);
  if (!initialized_) {
    InitializeLocked();
  }
  return engine_.ToggleSite(domain);
}

bool KinAdblockService::IsSiteEnabled(std::string_view domain) {
  base::AutoLock auto_lock(lock_);
  if (!initialized_) {
    InitializeLocked();
  }
  return engine_.IsSiteEnabled(domain);
}

kin::FilterListStats KinAdblockService::Stats() {
  base::AutoLock auto_lock(lock_);
  if (!initialized_) {
    InitializeLocked();
  }
  return engine_.stats();
}

uint64_t KinAdblockService::TotalBlocked() {
  base::AutoLock auto_lock(lock_);
  return engine_.total_blocked();
}

void KinAdblockService::LoadFilterListForTesting(std::string_view rules_text) {
  base::AutoLock auto_lock(lock_);
  initialized_ = true;
  engine_.Clear();
  engine_.LoadFilterList(rules_text);
}

}  // namespace kin_adblock
