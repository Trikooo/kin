#include "kin/browser_importer.h"

#include <sqlite3.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "kin/jsonc.h"

namespace kin {

namespace fs = std::filesystem;

namespace {

std::string ReadSmallFile(const fs::path& p) {
  std::ifstream in(p);
  if (!in) return {};
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// Copies a potentially locked SQLite DB to /tmp so we can read it even while the source browser runs.
fs::path CopyDbToTemp(const fs::path& src) {
  std::error_code ec;
  auto now = std::chrono::steady_clock::now().time_since_epoch().count();
  fs::path dst = fs::temp_directory_path(ec) / ("kin_import_" + std::to_string(now) + ".sqlite");
  fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
  if (ec) return {};
  return dst;
}

void ExtractChromiumBookmarks(const JsonValue& node, const std::string& folder,
                              BrowserDataStore& store, int& count) {
  if (!node.IsObject()) return;
  const auto* type = node.Get("type");
  if (type && type->IsString() && type->AsString() == "url") {
    const auto* u = node.Get("url");
    const auto* n = node.Get("name");
    if (u && u->IsString() && !u->AsString().empty()) {
      store.AddBookmark(u->AsString(), n && n->IsString() ? n->AsString() : "", folder);
      ++count;
    }
    return;
  }
  std::string next_folder = folder;
  if (const auto* n = node.Get("name"); n && n->IsString() && !n->AsString().empty()) {
    next_folder = folder.empty() ? n->AsString() : (folder + "/" + n->AsString());
  }
  if (const auto* ch = node.Get("children"); ch && ch->IsArray()) {
    for (const auto& child : ch->AsArray()) {
      ExtractChromiumBookmarks(child, next_folder, store, count);
    }
  }
}

void ProbeChromiumRoot(const std::string& browser_name, const fs::path& base_dir,
                       std::vector<DetectedBrowserProfile>& out) {
  std::error_code ec;
  if (!fs::is_directory(base_dir, ec)) return;
  for (const auto& entry : fs::directory_iterator(base_dir, ec)) {
    if (!entry.is_directory(ec)) continue;
    std::string name = entry.path().filename().string();
    if (name != "Default" && name.rfind("Profile ", 0) != 0) continue;

    DetectedBrowserProfile p;
    p.browser_name = browser_name;
    p.profile_name = name;
    p.profile_dir = entry.path().string();
    p.family = BrowserFamily::kChromium;
    p.has_history = fs::is_regular_file(entry.path() / "History", ec);
    p.has_bookmarks = fs::is_regular_file(entry.path() / "Bookmarks", ec);
    p.has_cookies = fs::is_regular_file(entry.path() / "Cookies", ec) ||
                    fs::is_regular_file(entry.path() / "Network" / "Cookies", ec);
    p.has_extensions = fs::is_directory(entry.path() / "Extensions", ec);
    if (p.has_history || p.has_bookmarks || p.has_cookies || p.has_extensions) {
      out.push_back(std::move(p));
    }
  }
}

void ProbeFirefoxRoot(const std::string& browser_name, const fs::path& base_dir,
                      std::vector<DetectedBrowserProfile>& out) {
  std::error_code ec;
  if (!fs::is_directory(base_dir, ec)) return;
  for (const auto& entry : fs::directory_iterator(base_dir, ec)) {
    if (!entry.is_directory(ec)) continue;
    fs::path places = entry.path() / "places.sqlite";
    fs::path cookies = entry.path() / "cookies.sqlite";
    fs::path exts = entry.path() / "extensions.json";
    if (!fs::is_regular_file(places, ec) && !fs::is_regular_file(cookies, ec)) continue;

    DetectedBrowserProfile p;
    p.browser_name = browser_name;
    p.profile_name = entry.path().filename().string();
    p.profile_dir = entry.path().string();
    p.family = BrowserFamily::kFirefox;
    p.has_history = fs::is_regular_file(places, ec);
    p.has_bookmarks = p.has_history;
    p.has_cookies = fs::is_regular_file(cookies, ec);
    p.has_extensions = fs::is_regular_file(exts, ec);
    out.push_back(std::move(p));
  }
}

}  // namespace

std::vector<DetectedBrowserProfile> BrowserImporter::DetectProfiles(const std::string& home_dir) {
  std::vector<DetectedBrowserProfile> out;
  fs::path home(home_dir);

#if defined(__APPLE__)
  fs::path app_sup = home / "Library" / "Application Support";
  ProbeChromiumRoot("Google Chrome", app_sup / "Google" / "Chrome", out);
  ProbeChromiumRoot("Chromium", app_sup / "Chromium", out);
  ProbeChromiumRoot("Brave", app_sup / "BraveSoftware" / "Brave-Browser", out);
  ProbeChromiumRoot("Arc", app_sup / "Arc" / "User Data", out);
  ProbeFirefoxRoot("Zen", app_sup / "zen" / "Profiles", out);
  ProbeFirefoxRoot("Firefox", app_sup / "Firefox" / "Profiles", out);
#else
  fs::path cfg = home / ".config";
  ProbeChromiumRoot("Google Chrome", cfg / "google-chrome", out);
  ProbeChromiumRoot("Chromium", cfg / "chromium", out);
  ProbeChromiumRoot("Brave", cfg / "BraveSoftware" / "Brave-Browser", out);
  ProbeChromiumRoot("Vivaldi", cfg / "vivaldi", out);
  ProbeFirefoxRoot("Zen", home / ".zen", out);
  ProbeFirefoxRoot("Firefox", home / ".mozilla" / "firefox", out);
#endif
  return out;
}

ImportReport BrowserImporter::ImportFromProfile(const DetectedBrowserProfile& profile,
                                                const ImportOptions& opts,
                                                BrowserDataStore& store) {
  ImportReport rep;
  fs::path dir(profile.profile_dir);
  std::error_code ec;

  if (profile.family == BrowserFamily::kChromium) {
    // 1. History (Chrome epoch: microseconds since 1601-01-01)
    if (opts.import_history && fs::is_regular_file(dir / "History", ec)) {
      fs::path tmp = CopyDbToTemp(dir / "History");
      if (!tmp.empty()) {
        sqlite3* db = nullptr;
        if (sqlite3_open_v2(tmp.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
          std::string sql = "SELECT url, title, last_visit_time FROM urls ORDER BY last_visit_time DESC LIMIT " +
                            std::to_string(opts.max_history);
          sqlite3_stmt* stmt = nullptr;
          if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
              const auto* u = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
              const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
              int64_t chrome_us = sqlite3_column_int64(stmt, 2);
              int64_t unix_sec = (chrome_us > 11644473600000000LL)
                                     ? ((chrome_us - 11644473600000000LL) / 1000000LL)
                                     : 0;
              if (u && *u) {
                store.RecordVisit(u, t ? t : "", unix_sec);
                ++rep.history_imported;
              }
            }
            sqlite3_finalize(stmt);
          }
          sqlite3_close(db);
        }
        fs::remove(tmp, ec);
      }
    }

    // 2. Bookmarks JSON
    if (opts.import_bookmarks && fs::is_regular_file(dir / "Bookmarks", ec)) {
      auto parsed = ParseJsonc(ReadSmallFile(dir / "Bookmarks"));
      if (parsed.ok() && parsed.value->IsObject()) {
        if (const auto* roots = parsed.value->Get("roots"); roots && roots->IsObject()) {
          for (const auto& [k, v] : roots->AsObject()) {
            ExtractChromiumBookmarks(v, "", store, rep.bookmarks_imported);
          }
        }
      }
    }

    // 3. Cookies count (Chromium cookies are OS-keyring-encrypted on Linux/macOS)
    if (opts.import_cookies) {
      fs::path cpath = fs::is_regular_file(dir / "Network" / "Cookies", ec)
                           ? (dir / "Network" / "Cookies")
                           : (dir / "Cookies");
      if (fs::is_regular_file(cpath, ec)) {
        fs::path tmp = CopyDbToTemp(cpath);
        if (!tmp.empty()) {
          sqlite3* db = nullptr;
          if (sqlite3_open_v2(tmp.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
            sqlite3_stmt* stmt = nullptr;
            if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM cookies", -1, &stmt, nullptr) == SQLITE_OK) {
              if (sqlite3_step(stmt) == SQLITE_ROW) {
                rep.cookies_discovered = sqlite3_column_int(stmt, 0);
              }
              sqlite3_finalize(stmt);
            }
            sqlite3_close(db);
          }
          fs::remove(tmp, ec);
        }
      }
    }

    // 4. Extensions (scan Extensions/<id>/<version>/manifest.json)
    if (opts.import_extensions && fs::is_directory(dir / "Extensions", ec)) {
      for (const auto& ext_dir : fs::directory_iterator(dir / "Extensions", ec)) {
        if (!ext_dir.is_directory(ec)) continue;
        std::string ext_id = ext_dir.path().filename().string();
        if (ext_id == "Temp") continue;
        for (const auto& ver_dir : fs::directory_iterator(ext_dir.path(), ec)) {
          fs::path mf = ver_dir.path() / "manifest.json";
          if (!fs::is_regular_file(mf, ec)) continue;
          auto parsed = ParseJsonc(ReadSmallFile(mf));
          if (!parsed.ok() || !parsed.value->IsObject()) continue;
          std::string name = ext_id;
          if (const auto* n = parsed.value->Get("name"); n && n->IsString() && n->AsString().rfind("__MSG_", 0) != 0) {
            name = n->AsString();
          }
          std::string ver = ver_dir.path().filename().string();
          if (const auto* v = parsed.value->Get("version"); v && v->IsString()) ver = v->AsString();
          store.AddImportedExtension({ext_id, name, ver, profile.browser_name});
          ++rep.extensions_imported;
          break;
        }
      }
    }
  } else {
    // Firefox / Zen profile
    if ((opts.import_history || opts.import_bookmarks) && fs::is_regular_file(dir / "places.sqlite", ec)) {
      fs::path tmp = CopyDbToTemp(dir / "places.sqlite");
      if (!tmp.empty()) {
        sqlite3* db = nullptr;
        if (sqlite3_open_v2(tmp.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
          if (opts.import_history) {
            std::string sql =
                "SELECT url, COALESCE(title,''), COALESCE(last_visit_date,0) FROM moz_places "
                "WHERE hidden = 0 ORDER BY last_visit_date DESC LIMIT " +
                std::to_string(opts.max_history);
            sqlite3_stmt* stmt = nullptr;
            if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
              while (sqlite3_step(stmt) == SQLITE_ROW) {
                const auto* u = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
                const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
                int64_t sec = sqlite3_column_int64(stmt, 2) / 1000000LL;
                if (u && *u) {
                  store.RecordVisit(u, t ? t : "", sec);
                  ++rep.history_imported;
                }
              }
              sqlite3_finalize(stmt);
            }
          }
          if (opts.import_bookmarks) {
            const char* sql =
                "SELECT p.url, COALESCE(b.title, p.title, '') FROM moz_bookmarks b "
                "JOIN moz_places p ON b.fk = p.id WHERE b.type = 1";
            sqlite3_stmt* stmt = nullptr;
            if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
              while (sqlite3_step(stmt) == SQLITE_ROW) {
                const auto* u = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
                const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
                if (u && *u) {
                  store.AddBookmark(u, t ? t : "", profile.browser_name);
                  ++rep.bookmarks_imported;
                }
              }
              sqlite3_finalize(stmt);
            }
          }
          sqlite3_close(db);
        }
        fs::remove(tmp, ec);
      }
    }

    if (opts.import_cookies && fs::is_regular_file(dir / "cookies.sqlite", ec)) {
      fs::path tmp = CopyDbToTemp(dir / "cookies.sqlite");
      if (!tmp.empty()) {
        sqlite3* db = nullptr;
        if (sqlite3_open_v2(tmp.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
          sqlite3_stmt* stmt = nullptr;
          if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM moz_cookies", -1, &stmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(stmt) == SQLITE_ROW) rep.cookies_discovered = sqlite3_column_int(stmt, 0);
            sqlite3_finalize(stmt);
          }
          sqlite3_close(db);
        }
        fs::remove(tmp, ec);
      }
    }

    if (opts.import_extensions && fs::is_regular_file(dir / "extensions.json", ec)) {
      auto parsed = ParseJsonc(ReadSmallFile(dir / "extensions.json"));
      if (parsed.ok() && parsed.value->IsObject()) {
        if (const auto* addons = parsed.value->Get("addons"); addons && addons->IsArray()) {
          for (const auto& a : addons->AsArray()) {
            if (!a.IsObject()) continue;
            const auto* type = a.Get("type");
            if (!type || !type->IsString() || type->AsString() != "extension") continue;
            const auto* id = a.Get("id");
            if (!id || !id->IsString()) continue;
            std::string name = id->AsString();
            if (const auto* dl = a.Get("defaultLocale"); dl && dl->IsObject()) {
              if (const auto* n = dl->Get("name"); n && n->IsString()) name = n->AsString();
            }
            std::string ver;
            if (const auto* v = a.Get("version"); v && v->IsString()) ver = v->AsString();
            store.AddImportedExtension({id->AsString(), name, ver, profile.browser_name});
            ++rep.extensions_imported;
          }
        }
      }
    }
  }

  rep.ok = true;
  std::ostringstream os;
  os << "Imported from " << profile.browser_name << ": "
     << rep.history_imported << " history, "
     << rep.bookmarks_imported << " bookmarks, "
     << rep.extensions_imported << " extensions";
  if (rep.cookies_discovered > 0) {
    os << " (" << rep.cookies_discovered << " cookies indexed)";
  }
  rep.summary = os.str();
  return rep;
}

}  // namespace kin
