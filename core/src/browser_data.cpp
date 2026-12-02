#include "kin/browser_data.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace kin {

namespace {

int MatchScore(std::string_view query, std::string_view target) {
  if (query.empty()) return 1;
  // Substring bonus + subsequence fuzzy match
  std::string lq, lt;
  lq.reserve(query.size());
  lt.reserve(target.size());
  for (unsigned char c : query) lq.push_back(static_cast<char>(std::tolower(c)));
  for (unsigned char c : target) lt.push_back(static_cast<char>(std::tolower(c)));

  if (lt.find(lq) != std::string::npos) return 100 + static_cast<int>(lq.size()) * 4;

  size_t qi = 0;
  int score = 0;
  int streak = 0;
  for (size_t ti = 0; ti < lt.size() && qi < lq.size(); ++ti) {
    if (lt[ti] == lq[qi]) {
      ++qi;
      ++streak;
      score += 8 + streak * 4;
    } else {
      streak = 0;
    }
  }
  return qi == lq.size() ? score : 0;
}

}  // namespace

void BrowserDataStore::RecordVisit(std::string url, std::string title, int64_t epoch_sec) {
  if (url.empty() || url.rfind("data:", 0) == 0 || url.rfind("about:", 0) == 0 ||
      url.rfind("kin://", 0) == 0 || url.rfind("https://kin.local", 0) == 0) {
    return;
  }
  for (auto& h : history_) {
    if (h.url == url) {
      if (!title.empty()) h.title = std::move(title);
      h.last_visit_sec = std::max(h.last_visit_sec, epoch_sec);
      ++h.visit_count;
      return;
    }
  }
  history_.push_back({std::move(url), std::move(title), epoch_sec, 1});
  if (history_.size() > kMaxHistoryEntries) {
    std::sort(history_.begin(), history_.end(), [](const HistoryEntry& a, const HistoryEntry& b) {
      return a.last_visit_sec > b.last_visit_sec;
    });
    history_.resize(kMaxHistoryEntries);
  }
}

std::vector<HistoryEntry> BrowserDataStore::SearchHistory(std::string_view query, size_t limit) const {
  struct Scored {
    const HistoryEntry* entry;
    int64_t rank;
  };
  std::vector<Scored> scored;
  scored.reserve(history_.size());
  for (const auto& h : history_) {
    int m = std::max(MatchScore(query, h.title), MatchScore(query, h.url));
    if (m > 0) {
      int64_t rank = static_cast<int64_t>(m) * 1000000LL + h.last_visit_sec + h.visit_count * 60;
      scored.push_back({&h, query.empty() ? h.last_visit_sec : rank});
    }
  }
  std::sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) {
    return a.rank > b.rank;
  });
  std::vector<HistoryEntry> out;
  out.reserve(std::min(limit, scored.size()));
  for (size_t i = 0; i < scored.size() && i < limit; ++i) {
    out.push_back(*scored[i].entry);
  }
  return out;
}

bool BrowserDataStore::DeleteHistoryUrl(std::string_view url) {
  auto prev = history_.size();
  history_.erase(std::remove_if(history_.begin(), history_.end(),
                                [&](const HistoryEntry& h) { return h.url == url; }),
                 history_.end());
  return history_.size() != prev;
}

void BrowserDataStore::ClearHistory() {
  history_.clear();
}

void BrowserDataStore::AddBookmark(std::string url, std::string title, std::string folder) {
  if (url.empty()) return;
  for (auto& b : bookmarks_) {
    if (b.url == url) {
      if (!title.empty()) b.title = std::move(title);
      if (!folder.empty()) b.folder = std::move(folder);
      return;
    }
  }
  bookmarks_.push_back({std::move(url), std::move(title), std::move(folder)});
}

std::vector<BookmarkEntry> BrowserDataStore::SearchBookmarks(std::string_view query, size_t limit) const {
  std::vector<std::pair<int, const BookmarkEntry*>> scored;
  for (const auto& b : bookmarks_) {
    int s = std::max(MatchScore(query, b.title), MatchScore(query, b.url));
    if (s > 0) scored.push_back({s, &b});
  }
  std::sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  std::vector<BookmarkEntry> out;
  for (size_t i = 0; i < scored.size() && i < limit; ++i) out.push_back(*scored[i].second);
  return out;
}

void BrowserDataStore::AddImportedExtension(ImportedExtension ext) {
  if (ext.id.empty()) return;
  for (auto& e : extensions_) {
    if (e.id == ext.id) {
      e = std::move(ext);
      return;
    }
  }
  extensions_.push_back(std::move(ext));
}

void BrowserDataStore::UpsertDownload(DownloadEntry entry) {
  if (entry.id >= next_download_id_) next_download_id_ = entry.id + 1;
  for (auto& d : downloads_) {
    if (d.id == entry.id) {
      d = std::move(entry);
      return;
    }
  }
  downloads_.insert(downloads_.begin(), std::move(entry));
}

bool BrowserDataStore::RemoveDownload(uint64_t id) {
  auto prev = downloads_.size();
  downloads_.erase(std::remove_if(downloads_.begin(), downloads_.end(),
                                  [&](const DownloadEntry& d) { return d.id == id; }),
                   downloads_.end());
  return downloads_.size() != prev;
}

void BrowserDataStore::ClearFinishedDownloads() {
  downloads_.erase(std::remove_if(downloads_.begin(), downloads_.end(),
                                  [](const DownloadEntry& d) { return d.state != "in_progress"; }),
                   downloads_.end());
}

JsonValue BrowserDataStore::ToJson() const {
  JsonValue::Object root;
  root["version"] = 1;
  root["onboardingCompleted"] = onboarding_completed_;

  JsonValue::Array hist_arr;
  hist_arr.reserve(history_.size());
  for (const auto& h : history_) {
    JsonValue::Object o;
    o["url"] = h.url;
    o["title"] = h.title;
    o["lastVisit"] = h.last_visit_sec;
    o["visits"] = h.visit_count;
    hist_arr.push_back(std::move(o));
  }
  root["history"] = std::move(hist_arr);

  JsonValue::Array bm_arr;
  bm_arr.reserve(bookmarks_.size());
  for (const auto& b : bookmarks_) {
    JsonValue::Object o;
    o["url"] = b.url;
    o["title"] = b.title;
    o["folder"] = b.folder;
    bm_arr.push_back(std::move(o));
  }
  root["bookmarks"] = std::move(bm_arr);

  JsonValue::Array ext_arr;
  for (const auto& e : extensions_) {
    JsonValue::Object o;
    o["id"] = e.id;
    o["name"] = e.name;
    o["version"] = e.version;
    o["source"] = e.source_browser;
    ext_arr.push_back(std::move(o));
  }
  root["extensions"] = std::move(ext_arr);

  JsonValue::Array dl_arr;
  for (const auto& d : downloads_) {
    JsonValue::Object o;
    o["id"] = static_cast<int64_t>(d.id);
    o["filename"] = d.filename;
    o["url"] = d.url;
    o["savePath"] = d.save_path;
    o["bytesReceived"] = d.bytes_received;
    o["bytesTotal"] = d.bytes_total;
    o["state"] = d.state;
    o["started"] = d.started_sec;
    dl_arr.push_back(std::move(o));
  }
  root["downloads"] = std::move(dl_arr);

  return JsonValue(std::move(root));
}

bool BrowserDataStore::FromJson(const JsonValue& json) {
  if (!json.IsObject()) return false;
  if (const auto* ob = json.Get("onboardingCompleted"); ob && ob->IsBool()) {
    onboarding_completed_ = ob->AsBool();
  }
  history_.clear();
  if (const auto* arr = json.Get("history"); arr && arr->IsArray()) {
    for (const auto& item : arr->AsArray()) {
      if (!item.IsObject()) continue;
      const auto* u = item.Get("url");
      if (!u || !u->IsString() || u->AsString().empty()) continue;
      HistoryEntry e;
      e.url = u->AsString();
      if (const auto* t = item.Get("title"); t && t->IsString()) e.title = t->AsString();
      if (const auto* lv = item.Get("lastVisit"); lv && lv->IsNumber()) e.last_visit_sec = lv->AsInt();
      if (const auto* vc = item.Get("visits"); vc && vc->IsNumber()) e.visit_count = static_cast<int>(vc->AsInt(1));
      history_.push_back(std::move(e));
    }
  }
  bookmarks_.clear();
  if (const auto* arr = json.Get("bookmarks"); arr && arr->IsArray()) {
    for (const auto& item : arr->AsArray()) {
      if (!item.IsObject()) continue;
      const auto* u = item.Get("url");
      if (!u || !u->IsString() || u->AsString().empty()) continue;
      BookmarkEntry b;
      b.url = u->AsString();
      if (const auto* t = item.Get("title"); t && t->IsString()) b.title = t->AsString();
      if (const auto* f = item.Get("folder"); f && f->IsString()) b.folder = f->AsString();
      bookmarks_.push_back(std::move(b));
    }
  }
  extensions_.clear();
  if (const auto* arr = json.Get("extensions"); arr && arr->IsArray()) {
    for (const auto& item : arr->AsArray()) {
      if (!item.IsObject()) continue;
      const auto* id = item.Get("id");
      if (!id || !id->IsString()) continue;
      ImportedExtension e;
      e.id = id->AsString();
      if (const auto* n = item.Get("name"); n && n->IsString()) e.name = n->AsString();
      if (const auto* v = item.Get("version"); v && v->IsString()) e.version = v->AsString();
      if (const auto* s = item.Get("source"); s && s->IsString()) e.source_browser = s->AsString();
      extensions_.push_back(std::move(e));
    }
  }
  downloads_.clear();
  next_download_id_ = 1;
  if (const auto* arr = json.Get("downloads"); arr && arr->IsArray()) {
    for (const auto& item : arr->AsArray()) {
      if (!item.IsObject()) continue;
      DownloadEntry d;
      if (const auto* id = item.Get("id"); id && id->IsNumber()) d.id = static_cast<uint64_t>(id->AsInt());
      if (const auto* fn = item.Get("filename"); fn && fn->IsString()) d.filename = fn->AsString();
      if (const auto* u = item.Get("url"); u && u->IsString()) d.url = u->AsString();
      if (const auto* sp = item.Get("savePath"); sp && sp->IsString()) d.save_path = sp->AsString();
      if (const auto* br = item.Get("bytesReceived"); br && br->IsNumber()) d.bytes_received = br->AsInt();
      if (const auto* bt = item.Get("bytesTotal"); bt && bt->IsNumber()) d.bytes_total = bt->AsInt();
      if (const auto* st = item.Get("state"); st && st->IsString()) d.state = st->AsString();
      if (const auto* ts = item.Get("started"); ts && ts->IsNumber()) d.started_sec = ts->AsInt();
      if (d.state == "in_progress") d.state = "cancelled";
      if (d.id >= next_download_id_) next_download_id_ = d.id + 1;
      downloads_.push_back(std::move(d));
    }
  }
  return true;
}

bool BrowserDataStore::SaveToFile(const std::string& path) const {
  std::string tmp = path + ".tmp";
  std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out << ToJson().Dump(2);
  out.close();
  if (!out) return false;
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}

bool BrowserDataStore::LoadFromFile(const std::string& path) {
  std::ifstream in(path);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  auto parsed = ParseJsonc(ss.str());
  if (!parsed.ok()) return false;
  return FromJson(*parsed.value);
}

}  // namespace kin
