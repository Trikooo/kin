#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "kin/jsonc.h"

namespace kin {

struct HistoryEntry {
  std::string url;
  std::string title;
  int64_t last_visit_sec = 0;
  int visit_count = 1;
};

struct BookmarkEntry {
  std::string url;
  std::string title;
  std::string folder;
};

struct ImportedExtension {
  std::string id;
  std::string name;
  std::string version;
  std::string source_browser;
};

struct DownloadEntry {
  uint64_t id = 0;
  std::string filename;
  std::string url;
  std::string save_path;
  int64_t bytes_received = 0;
  int64_t bytes_total = 0;
  std::string state = "in_progress";  // in_progress | completed | cancelled | failed
  int64_t started_sec = 0;
};

class BrowserDataStore {
 public:
  // History
  void RecordVisit(std::string url, std::string title, int64_t epoch_sec);
  std::vector<HistoryEntry> SearchHistory(std::string_view query, size_t limit = 80) const;
  bool DeleteHistoryUrl(std::string_view url);
  void ClearHistory();
  const std::vector<HistoryEntry>& history() const { return history_; }

  // Bookmarks
  void AddBookmark(std::string url, std::string title, std::string folder = "");
  std::vector<BookmarkEntry> SearchBookmarks(std::string_view query, size_t limit = 40) const;
  const std::vector<BookmarkEntry>& bookmarks() const { return bookmarks_; }

  // Imported Extensions (cataloged for P2 Chromium auto-reinstall)
  void AddImportedExtension(ImportedExtension ext);
  const std::vector<ImportedExtension>& imported_extensions() const { return extensions_; }

  // Downloads
  uint64_t NextDownloadId() { return next_download_id_++; }
  void UpsertDownload(DownloadEntry entry);
  bool RemoveDownload(uint64_t id);
  void ClearFinishedDownloads();
  const std::vector<DownloadEntry>& downloads() const { return downloads_; }

  // Onboarding state
  bool onboarding_completed() const { return onboarding_completed_; }
  void SetOnboardingCompleted(bool done) { onboarding_completed_ = done; }

  // Persistence
  JsonValue ToJson() const;
  bool FromJson(const JsonValue& json);
  bool SaveToFile(const std::string& path) const;
  bool LoadFromFile(const std::string& path);

 private:
  static constexpr size_t kMaxHistoryEntries = 10000;

  bool onboarding_completed_ = false;
  uint64_t next_download_id_ = 1;
  std::vector<HistoryEntry> history_;
  std::vector<BookmarkEntry> bookmarks_;
  std::vector<ImportedExtension> extensions_;
  std::vector<DownloadEntry> downloads_;
};

}  // namespace kin
