#pragma once

#include <string>
#include <vector>

#include "kin/browser_data.h"

namespace kin {

enum class BrowserFamily {
  kChromium,
  kFirefox,
};

struct DetectedBrowserProfile {
  std::string browser_name;   // e.g., "Google Chrome", "Brave", "Chromium", "Zen", "Firefox"
  std::string profile_name;   // e.g., "Default", "default-release"
  std::string profile_dir;    // Absolute path on disk
  BrowserFamily family = BrowserFamily::kChromium;
  bool has_history = false;
  bool has_bookmarks = false;
  bool has_cookies = false;
  bool has_extensions = false;
};

struct ImportOptions {
  bool import_history = true;
  bool import_bookmarks = true;
  bool import_cookies = true;
  bool import_extensions = true;
  size_t max_history = 2000;
};

struct ImportReport {
  bool ok = false;
  int history_imported = 0;
  int bookmarks_imported = 0;
  int cookies_discovered = 0;
  int extensions_imported = 0;
  std::string summary;
};

class BrowserImporter {
 public:
  // Scans standard OS profile locations for Chrome, Chromium, Brave, Vivaldi, Zen, Firefox.
  static std::vector<DetectedBrowserProfile> DetectProfiles(const std::string& home_dir);

  // Safely copies locked SQLite DBs to a temp file and imports selected data into `store`.
  static ImportReport ImportFromProfile(const DetectedBrowserProfile& profile,
                                        const ImportOptions& opts,
                                        BrowserDataStore& store);
};

}  // namespace kin
