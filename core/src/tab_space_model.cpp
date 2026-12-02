#include "kin/tab_space_model.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <unordered_set>

namespace kin {

namespace {

std::string ToLower(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (unsigned char c : sv) out.push_back(static_cast<char>(std::tolower(c)));
  return out;
}

std::string Trim(std::string_view sv) {
  size_t start = 0;
  while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) ++start;
  size_t end = sv.size();
  while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) --end;
  return std::string(sv.substr(start, end - start));
}

int FuzzyMatchScore(std::string_view query, std::string_view text) {
  if (query.empty()) return 1;
  size_t qi = 0;
  int score = 0;
  int streak = 0;
  for (size_t ti = 0; ti < text.size() && qi < query.size(); ++ti) {
    char qc = static_cast<char>(std::tolower(static_cast<unsigned char>(query[qi])));
    char tc = static_cast<char>(std::tolower(static_cast<unsigned char>(text[ti])));
    if (qc == tc) {
      ++qi;
      ++streak;
      score += 10 + streak * 5;
      if (ti == 0 || text[ti - 1] == ' ' || text[ti - 1] == '/' || text[ti - 1] == '.' || text[ti - 1] == '-') {
        score += 12;
      }
    } else {
      streak = 0;
    }
  }
  return qi == query.size() ? score : 0;
}

std::string UrlEncode(std::string_view s) {
  std::string out;
  out.reserve(s.size() * 2);
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out.push_back('+');
    } else {
      char buf[4];
      std::snprintf(buf, sizeof(buf), "%%%02X", c);
      out += buf;
    }
  }
  return out;
}

std::string ExpandTemplate(std::string_view tmpl, std::string_view query) {
  std::string out(tmpl);
  std::string encoded = UrlEncode(query);
  size_t pos = out.find("{query}");
  if (pos != std::string::npos) {
    out.replace(pos, 7, encoded);
  }
  return out;
}

bool LooksLikeUrl(std::string_view s) {
  if (s.empty() || s.find(' ') != std::string_view::npos) return false;
  if (s.rfind("http://", 0) == 0 || s.rfind("https://", 0) == 0 || s.rfind("kin://", 0) == 0) {
    return true;
  }
  size_t dot = s.find('.');
  return dot != std::string_view::npos && dot > 0 && dot + 1 < s.size();
}

bool ParseU64(std::string_view text, uint64_t* value) {
  if (text.empty()) return false;
  auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), *value);
  return error == std::errc() && end == text.data() + text.size();
}

}  // namespace

std::string_view TabLayoutName(TabLayout layout) {
  return layout == TabLayout::kVertical ? "vertical" : "horizontal";
}

TabSpaceModel::TabSpaceModel() {
  // De-Googled built-in Arc-style quick site search shortcuts
  RegisterSiteSearch({"yt", "YouTube", "https://www.youtube.com/results?search_query={query}"});
  RegisterSiteSearch({"youtube", "YouTube", "https://www.youtube.com/results?search_query={query}"});
  RegisterSiteSearch({"gh", "GitHub", "https://github.com/search?q={query}"});
  RegisterSiteSearch({"github", "GitHub", "https://github.com/search?q={query}"});
  RegisterSiteSearch({"w", "Wikipedia", "https://en.wikipedia.org/wiki/Special:Search?search={query}"});
  RegisterSiteSearch({"mdn", "MDN Web Docs", "https://developer.mozilla.org/en-US/search?q={query}"});
  RegisterSiteSearch({"ddg", "DuckDuckGo", "https://duckduckgo.com/?q={query}"});
  RegisterSiteSearch({"arch", "Arch Wiki", "https://wiki.archlinux.org/index.php?search={query}"});
}

uint64_t TabSpaceModel::CreateSpace(std::string name, std::string accent_color) {
  uint64_t id = next_space_id_++;
  spaces_.push_back({id, std::move(name), std::move(accent_color)});
  space_mru_[id] = {};
  if (active_space_id_ == 0) active_space_id_ = id;
  return id;
}

bool TabSpaceModel::SwitchSpaceByIndex(size_t index) {
  if (index >= spaces_.size()) return false;
  return SwitchSpaceById(spaces_[index].id);
}

bool TabSpaceModel::SwitchSpaceById(uint64_t space_id) {
  auto it = std::find_if(spaces_.begin(), spaces_.end(),
                         [&](const SpaceInfo& s) { return s.id == space_id; });
  if (it == spaces_.end()) return false;
  CommitMRUCycle();
  active_space_id_ = space_id;
  auto tab_it = space_active_tab_.find(space_id);
  active_tab_id_ = (tab_it != space_active_tab_.end()) ? tab_it->second : 0;
  return true;
}

const SpaceInfo* TabSpaceModel::ActiveSpace() const {
  for (const auto& s : spaces_) {
    if (s.id == active_space_id_) return &s;
  }
  return nullptr;
}

std::vector<uint64_t>& TabSpaceModel::EnsureMruList(uint64_t space_id) {
  return space_mru_[space_id];
}

void TabSpaceModel::TouchMRU(uint64_t space_id, uint64_t tab_id) {
  auto& mru = EnsureMruList(space_id);
  mru.erase(std::remove(mru.begin(), mru.end(), tab_id), mru.end());
  mru.insert(mru.begin(), tab_id);
}

uint64_t TabSpaceModel::CreateTabGroup(std::string name, std::string color,
                                       std::optional<uint64_t> space_id) {
  if (spaces_.empty()) CreateSpace("Default");
  uint64_t sid = space_id.value_or(active_space_id_);
  uint64_t gid = next_group_id_++;
  groups_.push_back({gid, sid, std::move(name), std::move(color), false});
  return gid;
}

bool TabSpaceModel::AssignTabToGroup(uint64_t tab_id, uint64_t group_id) {
  if (group_id != 0 && !FindGroup(group_id)) return false;
  for (auto& t : tabs_) {
    if (t.id == tab_id) {
      t.group_id = group_id;
      if (group_id != 0) t.essential = false;
      return true;
    }
  }
  return false;
}

uint64_t TabSpaceModel::GroupTabsTogether(uint64_t tab_a, uint64_t tab_b) {
  if (tab_a == tab_b) return 0;
  TabInfo* a = nullptr;
  TabInfo* b = nullptr;
  for (auto& t : tabs_) {
    if (t.id == tab_a) a = &t;
    if (t.id == tab_b) b = &t;
  }
  if (!a || !b) return 0;
  uint64_t gid = b->group_id ? b->group_id : a->group_id;
  if (gid == 0) {
    static const char* kPalette[] = {"#7aa2f7", "#a78bfa", "#4ade80", "#f59e0b", "#f472b6"};
    size_t idx = groups_.size() % 5;
    gid = CreateTabGroup("Group " + std::to_string(groups_.size() + 1), kPalette[idx], b->space_id);
  }
  a->essential = false;
  b->essential = false;
  a->space_id = b->space_id;
  a->group_id = gid;
  b->group_id = gid;
  return gid;
}

bool TabSpaceModel::ToggleGroupCollapsed(uint64_t group_id) {
  for (auto& g : groups_) {
    if (g.id == group_id) {
      g.collapsed = !g.collapsed;
      return true;
    }
  }
  return false;
}

bool TabSpaceModel::RenameTabGroup(uint64_t group_id, std::string name) {
  for (auto& g : groups_) {
    if (g.id == group_id) {
      g.name = std::move(name);
      return true;
    }
  }
  return false;
}

bool TabSpaceModel::DeleteTabGroup(uint64_t group_id) {
  auto prev = groups_.size();
  groups_.erase(std::remove_if(groups_.begin(), groups_.end(),
                               [&](const TabGroupInfo& g) { return g.id == group_id; }),
                groups_.end());
  for (auto& t : tabs_) {
    if (t.group_id == group_id) t.group_id = 0;
  }
  return groups_.size() != prev;
}

const TabGroupInfo* TabSpaceModel::FindGroup(uint64_t group_id) const {
  for (const auto& g : groups_) {
    if (g.id == group_id) return &g;
  }
  return nullptr;
}

std::vector<TabGroupInfo> TabSpaceModel::GroupsInActiveSpace() const {
  std::vector<TabGroupInfo> out;
  for (const auto& g : groups_) {
    if (g.space_id == active_space_id_) out.push_back(g);
  }
  return out;
}

uint64_t TabSpaceModel::OpenTab(std::string title, std::string url, bool activate,
                                std::optional<uint64_t> space_id) {
  if (spaces_.empty()) CreateSpace("Default");
  uint64_t sid = space_id.value_or(active_space_id_);
  uint64_t tid = next_tab_id_++;
  tabs_.push_back({tid, sid, 0, std::move(title), std::move(url), false, false, false});
  if (activate) {
    TouchMRU(sid, tid);
    space_active_tab_[sid] = tid;
    if (sid == active_space_id_) active_tab_id_ = tid;
  } else {
    EnsureMruList(sid).push_back(tid);
  }
  return tid;
}

bool TabSpaceModel::CloseTab(uint64_t tab_id) {
  auto it = std::find_if(tabs_.begin(), tabs_.end(),
                         [&](const TabInfo& t) { return t.id == tab_id; });
  if (it == tabs_.end()) return false;
  uint64_t sid = it->space_id;
  tabs_.erase(it);

  auto& mru = EnsureMruList(sid);
  mru.erase(std::remove(mru.begin(), mru.end(), tab_id), mru.end());

  if (space_active_tab_[sid] == tab_id) {
    space_active_tab_[sid] = mru.empty() ? 0 : mru.front();
  }
  if (active_tab_id_ == tab_id) {
    active_tab_id_ = space_active_tab_[sid];
  }
  mru_cycling_ = false;
  mru_cursor_ = 0;
  return true;
}

bool TabSpaceModel::ActivateTab(uint64_t tab_id) {
  auto it = std::find_if(tabs_.begin(), tabs_.end(),
                         [&](const TabInfo& t) { return t.id == tab_id; });
  if (it == tabs_.end()) return false;
  CommitMRUCycle();
  active_space_id_ = it->space_id;
  active_tab_id_ = tab_id;
  space_active_tab_[it->space_id] = tab_id;
  TouchMRU(it->space_id, tab_id);
  return true;
}

bool TabSpaceModel::UpdateTab(uint64_t tab_id, std::optional<std::string> title,
                              std::optional<std::string> url) {
  for (auto& t : tabs_) {
    if (t.id == tab_id) {
      if (title.has_value()) t.title = std::move(*title);
      if (url.has_value()) t.url = std::move(*url);
      return true;
    }
  }
  return false;
}

bool TabSpaceModel::SetTabEssential(uint64_t tab_id, bool essential) {
  for (auto& t : tabs_) {
    if (t.id == tab_id) {
      t.essential = essential;
      if (!essential) t.space_id = active_space_id_;
      return true;
    }
  }
  return false;
}

bool TabSpaceModel::ToggleTabEssential(uint64_t tab_id) {
  for (auto& t : tabs_) {
    if (t.id == tab_id) {
      t.essential = !t.essential;
      if (!t.essential) t.space_id = active_space_id_;
      return true;
    }
  }
  return false;
}

bool TabSpaceModel::MoveTabInActiveSpace(uint64_t tab_id, size_t target_regular_index) {
  auto it = std::find_if(tabs_.begin(), tabs_.end(),
                         [&](const TabInfo& t) { return t.id == tab_id; });
  if (it == tabs_.end()) return false;

  TabInfo moved = std::move(*it);
  moved.essential = false;
  moved.space_id = active_space_id_;
  tabs_.erase(it);

  size_t seen = 0;
  auto insert_pos = tabs_.end();
  for (auto cur = tabs_.begin(); cur != tabs_.end(); ++cur) {
    if (!cur->essential && cur->space_id == active_space_id_) {
      if (seen == target_regular_index) {
        insert_pos = cur;
        break;
      }
      ++seen;
    }
  }
  tabs_.insert(insert_pos, std::move(moved));
  return true;
}

std::vector<uint64_t> TabSpaceModel::ClearRegularTabsInActiveSpace() {
  std::vector<uint64_t> removed;
  for (const auto& t : tabs_) {
    if (!t.essential && !t.pinned && t.space_id == active_space_id_) {
      removed.push_back(t.id);
    }
  }
  for (uint64_t id : removed) CloseTab(id);
  return removed;
}

std::vector<TabInfo> TabSpaceModel::EssentialTabs() const {
  std::vector<TabInfo> out;
  for (const auto& t : tabs_) {
    if (t.essential) out.push_back(t);
  }
  return out;
}

std::vector<TabInfo> TabSpaceModel::RegularTabsInActiveSpace() const {
  std::vector<TabInfo> out;
  for (const auto& t : tabs_) {
    if (!t.essential && t.space_id == active_space_id_) out.push_back(t);
  }
  return out;
}

const TabInfo* TabSpaceModel::ActiveTab() const {
  for (const auto& t : tabs_) {
    if (t.id == active_tab_id_) return &t;
  }
  return nullptr;
}

std::vector<TabInfo> TabSpaceModel::TabsInActiveSpace() const {
  std::vector<TabInfo> out;
  for (const auto& t : tabs_) {
    if (t.space_id == active_space_id_) out.push_back(t);
  }
  return out;
}

std::vector<TabInfo> TabSpaceModel::MruTabsInActiveSpace() const {
  std::vector<TabInfo> out;
  auto it = space_mru_.find(active_space_id_);
  if (it == space_mru_.end()) return TabsInActiveSpace();
  for (uint64_t tid : it->second) {
    for (const auto& t : tabs_) {
      if (t.id == tid && t.space_id == active_space_id_) {
        out.push_back(t);
        break;
      }
    }
  }
  return out;
}

const TabInfo* TabSpaceModel::CycleTabMRU(int delta) {
  auto& mru = EnsureMruList(active_space_id_);
  if (mru.empty()) return nullptr;
  if (!mru_cycling_) {
    mru_cycling_ = true;
    mru_cursor_ = 0;
  }
  int n = static_cast<int>(mru.size());
  int next = (static_cast<int>(mru_cursor_) + delta) % n;
  if (next < 0) next += n;
  mru_cursor_ = static_cast<size_t>(next);
  active_tab_id_ = mru[mru_cursor_];
  space_active_tab_[active_space_id_] = active_tab_id_;
  return ActiveTab();
}

void TabSpaceModel::CommitMRUCycle() {
  if (!mru_cycling_) return;
  mru_cycling_ = false;
  if (active_tab_id_ != 0) {
    TouchMRU(active_space_id_, active_tab_id_);
  }
  mru_cursor_ = 0;
}

void TabSpaceModel::ToggleTabLayout() {
  tab_layout_ = (tab_layout_ == TabLayout::kVertical) ? TabLayout::kHorizontal : TabLayout::kVertical;
}

JsonValue TabSpaceModel::ToJson() const {
  JsonValue::Object root;
  root["version"] = int64_t{1};
  root["activeSpaceId"] = static_cast<int64_t>(active_space_id_);
  root["activeTabId"] = static_cast<int64_t>(active_tab_id_);
  root["layout"] = std::string(TabLayoutName(tab_layout_));

  JsonValue::Array spaces;
  spaces.reserve(spaces_.size());
  for (const auto& space : spaces_) {
    JsonValue::Object item;
    item["id"] = static_cast<int64_t>(space.id);
    item["name"] = space.name;
    item["accent"] = space.accent_color;
    spaces.emplace_back(std::move(item));
  }
  root["spaces"] = std::move(spaces);

  JsonValue::Array groups;
  groups.reserve(groups_.size());
  for (const auto& g : groups_) {
    JsonValue::Object item;
    item["id"] = static_cast<int64_t>(g.id);
    item["spaceId"] = static_cast<int64_t>(g.space_id);
    item["name"] = g.name;
    item["color"] = g.color;
    item["collapsed"] = g.collapsed;
    groups.emplace_back(std::move(item));
  }
  root["groups"] = std::move(groups);

  JsonValue::Array tabs;
  tabs.reserve(tabs_.size());
  for (const auto& tab : tabs_) {
    JsonValue::Object item;
    item["id"] = static_cast<int64_t>(tab.id);
    item["spaceId"] = static_cast<int64_t>(tab.space_id);
    if (tab.group_id != 0) item["groupId"] = static_cast<int64_t>(tab.group_id);
    item["title"] = tab.title;
    item["url"] = tab.url;
    item["essential"] = tab.essential;
    item["pinned"] = tab.pinned;
    tabs.emplace_back(std::move(item));
  }
  root["tabs"] = std::move(tabs);

  JsonValue::Object active_tabs;
  for (const auto& [space_id, tab_id] : space_active_tab_) {
    active_tabs[std::to_string(space_id)] = static_cast<int64_t>(tab_id);
  }
  root["activeTabs"] = std::move(active_tabs);

  JsonValue::Object mru;
  for (const auto& [space_id, ids] : space_mru_) {
    JsonValue::Array list;
    list.reserve(ids.size());
    for (uint64_t id : ids) list.emplace_back(static_cast<int64_t>(id));
    mru[std::to_string(space_id)] = std::move(list);
  }
  root["mru"] = std::move(mru);

  return JsonValue(std::move(root));
}

bool TabSpaceModel::FromJson(const JsonValue& json, std::string* error) {
  auto fail = [error](std::string message) {
    if (error) *error = std::move(message);
    return false;
  };

  if (!json.IsObject()) return fail("session root must be an object");
  const JsonValue* version = json.Get("version");
  if (!version || !version->IsInt() || version->AsInt() != 1) {
    return fail("unsupported or missing session version");
  }

  const JsonValue* spaces_json = json.Get("spaces");
  if (!spaces_json || !spaces_json->IsArray()) {
    return fail("session is missing its spaces array");
  }
  if (spaces_json->AsArray().empty()) {
    return fail("session must contain at least one space");
  }

  TabSpaceModel loaded;
  std::unordered_set<uint64_t> known_spaces;
  for (const auto& entry : spaces_json->AsArray()) {
    if (!entry.IsObject()) return fail("space entries must be objects");
    const JsonValue* id_value = entry.Get("id");
    if (!id_value || !id_value->IsInt() || id_value->AsInt() <= 0) {
      return fail("space id must be a positive integer");
    }
    uint64_t id = static_cast<uint64_t>(id_value->AsInt());
    if (!known_spaces.insert(id).second) return fail("duplicate space id");

    const JsonValue* name_value = entry.Get("name");
    const JsonValue* accent_value = entry.Get("accent");
    std::string name =
        (name_value && name_value->IsString()) ? name_value->AsString() : "Space";
    std::string accent =
        (accent_value && accent_value->IsString()) ? accent_value->AsString() : "#7aa2f7";
    loaded.spaces_.push_back({id, std::move(name), std::move(accent)});
  }

  std::unordered_set<uint64_t> known_groups;
  if (const JsonValue* groups_json = json.Get("groups"); groups_json && groups_json->IsArray()) {
    for (const auto& entry : groups_json->AsArray()) {
      if (!entry.IsObject()) continue;
      const JsonValue* id_v = entry.Get("id");
      const JsonValue* sp_v = entry.Get("spaceId");
      if (!id_v || !id_v->IsInt() || id_v->AsInt() <= 0) continue;
      if (!sp_v || !sp_v->IsInt() || sp_v->AsInt() <= 0) continue;
      uint64_t gid = static_cast<uint64_t>(id_v->AsInt());
      uint64_t sid = static_cast<uint64_t>(sp_v->AsInt());
      if (known_spaces.count(sid) == 0 || !known_groups.insert(gid).second) continue;
      const JsonValue* nv = entry.Get("name");
      const JsonValue* cv = entry.Get("color");
      const JsonValue* colv = entry.Get("collapsed");
      loaded.groups_.push_back({gid, sid,
                                (nv && nv->IsString()) ? nv->AsString() : "Group",
                                (cv && cv->IsString()) ? cv->AsString() : "#7aa2f7",
                                colv && colv->AsBool()});
    }
  }

  const JsonValue* tabs_json = json.Get("tabs");
  if (!tabs_json || !tabs_json->IsArray()) {
    return fail("session is missing its tabs array");
  }

  std::unordered_set<uint64_t> known_tabs;
  for (const auto& entry : tabs_json->AsArray()) {
    if (!entry.IsObject()) return fail("tab entries must be objects");
    const JsonValue* id_value = entry.Get("id");
    const JsonValue* space_value = entry.Get("spaceId");
    if (!id_value || !id_value->IsInt() || id_value->AsInt() <= 0) {
      return fail("tab id must be a positive integer");
    }
    if (!space_value || !space_value->IsInt() || space_value->AsInt() <= 0) {
      return fail("tab spaceId must be a positive integer");
    }
    uint64_t id = static_cast<uint64_t>(id_value->AsInt());
    uint64_t space_id = static_cast<uint64_t>(space_value->AsInt());
    if (!known_tabs.insert(id).second) return fail("duplicate tab id");
    if (known_spaces.count(space_id) == 0) {
      return fail("tab references an unknown space");
    }

    const JsonValue* title_value = entry.Get("title");
    const JsonValue* url_value = entry.Get("url");
    const JsonValue* essential_value = entry.Get("essential");
    const JsonValue* pinned_value = entry.Get("pinned");
    const JsonValue* group_value = entry.Get("groupId");
    uint64_t group_id = 0;
    if (group_value && group_value->IsInt() && group_value->AsInt() > 0) {
      uint64_t candidate = static_cast<uint64_t>(group_value->AsInt());
      if (known_groups.count(candidate) > 0) group_id = candidate;
    }
    std::string title =
        (title_value && title_value->IsString()) ? title_value->AsString() : "";
    std::string url = (url_value && url_value->IsString()) ? url_value->AsString() : "";
    bool essential = essential_value && essential_value->AsBool();
    bool pinned = pinned_value && pinned_value->AsBool();
    loaded.tabs_.push_back(
        {id, space_id, group_id, std::move(title), std::move(url), essential, pinned, false});
  }

  uint64_t active_space = loaded.spaces_.front().id;
  if (const JsonValue* value = json.Get("activeSpaceId");
      value && value->IsInt() && value->AsInt() > 0) {
    uint64_t candidate = static_cast<uint64_t>(value->AsInt());
    if (known_spaces.count(candidate) > 0) active_space = candidate;
  }
  loaded.active_space_id_ = active_space;

  loaded.tab_layout_ = TabLayout::kVertical;
  if (const JsonValue* value = json.Get("layout");
      value && value->IsString() && value->AsString() == "horizontal") {
    loaded.tab_layout_ = TabLayout::kHorizontal;
  }

  std::unordered_map<uint64_t, uint64_t> saved_active;
  if (const JsonValue* value = json.Get("activeTabs"); value && value->IsObject()) {
    for (const auto& [key, tab_value] : value->AsObject()) {
      uint64_t space_id = 0;
      if (!ParseU64(key, &space_id) || known_spaces.count(space_id) == 0) continue;
      if (!tab_value.IsInt() || tab_value.AsInt() <= 0) continue;
      uint64_t tab_id = static_cast<uint64_t>(tab_value.AsInt());
      if (known_tabs.count(tab_id) == 0) continue;
      for (const auto& tab : loaded.tabs_) {
        if (tab.id == tab_id && tab.space_id == space_id) {
          saved_active[space_id] = tab_id;
          break;
        }
      }
    }
  }

  uint64_t active_tab = 0;
  if (const JsonValue* value = json.Get("activeTabId");
      value && value->IsInt() && value->AsInt() > 0) {
    uint64_t candidate = static_cast<uint64_t>(value->AsInt());
    if (known_tabs.count(candidate) > 0) active_tab = candidate;
  }
  if (active_tab != 0) {
    for (const auto& tab : loaded.tabs_) {
      if (tab.id == active_tab) {
        loaded.active_space_id_ = tab.space_id;
        break;
      }
    }
  } else {
    auto it = saved_active.find(loaded.active_space_id_);
    if (it != saved_active.end()) active_tab = it->second;
  }
  if (active_tab == 0) {
    for (const auto& tab : loaded.tabs_) {
      if (tab.space_id == loaded.active_space_id_) {
        active_tab = tab.id;
        break;
      }
    }
  }
  loaded.active_tab_id_ = active_tab;

  std::unordered_map<uint64_t, std::vector<uint64_t>> tabs_by_space;
  for (const auto& tab : loaded.tabs_) tabs_by_space[tab.space_id].push_back(tab.id);

  if (const JsonValue* value = json.Get("mru"); value && value->IsObject()) {
    for (const auto& [key, list_value] : value->AsObject()) {
      uint64_t space_id = 0;
      if (!ParseU64(key, &space_id) || known_spaces.count(space_id) == 0 ||
          !list_value.IsArray()) {
        continue;
      }
      auto& mru = loaded.space_mru_[space_id];
      std::unordered_set<uint64_t> seen;
      for (const auto& id_value : list_value.AsArray()) {
        if (!id_value.IsInt() || id_value.AsInt() <= 0) continue;
        uint64_t tab_id = static_cast<uint64_t>(id_value.AsInt());
        if (known_tabs.count(tab_id) == 0 || !seen.insert(tab_id).second) continue;
        bool belongs = false;
        for (uint64_t candidate : tabs_by_space[space_id]) {
          if (candidate == tab_id) {
            belongs = true;
            break;
          }
        }
        if (belongs) mru.push_back(tab_id);
      }
    }
  }
  for (const auto& [space_id, ids] : tabs_by_space) {
    auto& mru = loaded.space_mru_[space_id];
    std::unordered_set<uint64_t> seen(mru.begin(), mru.end());
    for (uint64_t tab_id : ids) {
      if (seen.insert(tab_id).second) mru.push_back(tab_id);
    }
  }

  for (const auto& [space_id, ids] : tabs_by_space) {
    uint64_t active = 0;
    if (space_id == loaded.active_space_id_ && loaded.active_tab_id_ != 0) {
      active = loaded.active_tab_id_;
    } else {
      auto it = saved_active.find(space_id);
      if (it != saved_active.end()) active = it->second;
    }
    if (active == 0 && !ids.empty()) active = ids.front();
    loaded.space_active_tab_[space_id] = active;
  }

  uint64_t max_space_id = 0;
  for (const auto& space : loaded.spaces_) {
    max_space_id = std::max(max_space_id, space.id);
  }
  uint64_t max_tab_id = 0;
  for (const auto& tab : loaded.tabs_) {
    max_tab_id = std::max(max_tab_id, tab.id);
  }
  uint64_t max_group_id = 0;
  for (const auto& g : loaded.groups_) {
    max_group_id = std::max(max_group_id, g.id);
  }
  if (max_space_id == UINT64_MAX || max_tab_id == UINT64_MAX || max_group_id == UINT64_MAX) {
    return fail("session id space exhausted");
  }
  loaded.next_space_id_ = max_space_id + 1;
  loaded.next_group_id_ = max_group_id + 1;
  loaded.next_tab_id_ = max_tab_id + 1;
  loaded.mru_cycling_ = false;
  loaded.mru_cursor_ = 0;

  *this = std::move(loaded);
  return true;
}

std::vector<TabInfo> TabSpaceModel::FilterTabsInActiveSpace(std::string_view query) const {
  struct Scored {
    TabInfo tab;
    int score;
  };
  std::vector<Scored> scored;
  for (const auto& t : tabs_) {
    if (t.space_id != active_space_id_) continue;
    int sc = std::max(FuzzyMatchScore(query, t.title), FuzzyMatchScore(query, t.url));
    if (sc > 0) scored.push_back({t, sc});
  }
  std::sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) {
    return a.score > b.score;
  });
  std::vector<TabInfo> out;
  out.reserve(scored.size());
  for (auto& s : scored) out.push_back(std::move(s.tab));
  return out;
}

void TabSpaceModel::RegisterSiteSearch(SiteSearchEngine engine) {
  engine.keyword = ToLower(engine.keyword);
  site_engines_.push_back(std::move(engine));
}

void TabSpaceModel::RegisterExtension(ExtensionAction ext) {
  extensions_.push_back(std::move(ext));
}

void TabSpaceModel::SetDefaultSearchTemplate(std::string name, std::string url_template) {
  default_search_name_ = std::move(name);
  default_search_template_ = std::move(url_template);
}

std::vector<PaletteResult> TabSpaceModel::QueryPalette(std::string_view raw_query,
                                                       const KeymapEngine& keymap) const {
  std::vector<PaletteResult> results;
  std::string trimmed = Trim(raw_query);

  // Command-only prefix: ">reload"
  bool commands_only = !trimmed.empty() && trimmed[0] == '>';
  std::string effective = commands_only ? Trim(std::string_view(trimmed).substr(1)) : trimmed;

  // Empty query: no open tabs in `t`/`l` (caller populates recent History)
  if (!commands_only && effective.empty()) {
    return results;
  }

  // 1. Arc-style Quick Site Search: "@yt neovim" or "gh chromium"
  if (!commands_only && !effective.empty()) {
    size_t sp = effective.find(' ');
    std::string first = (sp == std::string::npos) ? effective : effective.substr(0, sp);
    std::string rest = (sp == std::string::npos) ? "" : Trim(std::string_view(effective).substr(sp + 1));
    std::string kw = first;
    bool explicit_at = !kw.empty() && kw[0] == '@';
    if (explicit_at) kw = kw.substr(1);
    kw = ToLower(kw);

    for (const auto& eng : site_engines_) {
      if (eng.keyword == kw && (explicit_at || !rest.empty())) {
        PaletteResult r;
        r.kind = PaletteResultKind::kSiteSearch;
        r.title = "Search " + eng.name + (rest.empty() ? "..." : (": " + rest));
        r.subtitle = "@" + eng.keyword + " quick site search";
        r.target_url = ExpandTemplate(eng.url_template, rest);
        r.score = 1000;
        results.push_back(std::move(r));
        break;
      }
    }
  }

  // 2. Extensions (open tabs live in `b`, not `t`/`l`)
  if (!commands_only) {
    for (const auto& ext : extensions_) {
      int sc = std::max(FuzzyMatchScore(effective, ext.name), FuzzyMatchScore(effective, ext.description));
      if (sc > 0) {
        PaletteResult r;
        r.kind = PaletteResultKind::kExtension;
        r.title = ext.name;
        r.subtitle = "Extension — " + ext.description;
        r.action_id = "extension:" + ext.id;
        r.score = sc + 15;
        results.push_back(std::move(r));
      }
    }
  }

  // 4. Commands & searchable shortcuts (skip internal overlay-only helpers)
  for (const auto& hit : keymap.SearchCommands(effective)) {
    if (hit.command.id.rfind("overlay.", 0) == 0 || hit.command.id.rfind("tabs.list.", 0) == 0) {
      continue;
    }
    PaletteResult r;
    r.kind = PaletteResultKind::kCommand;
    r.title = hit.command.title;
    r.subtitle = hit.command.category;
    r.action_id = hit.command.id;
    if (!hit.shortcuts.empty()) r.shortcut = hit.shortcuts.front();
    r.score = hit.score + (commands_only ? 200 : 10);
    results.push_back(std::move(r));
  }

  // 5. Direct URL navigation or Default Web Search fallback
  if (!commands_only && !effective.empty()) {
    if (LooksLikeUrl(effective)) {
      PaletteResult r;
      r.kind = PaletteResultKind::kNavigateUrl;
      r.title = "Go to " + effective;
      r.subtitle = "Navigate directly";
      r.target_url = (effective.find("://") == std::string::npos) ? ("https://" + effective) : effective;
      r.score = 500;
      results.push_back(std::move(r));
    } else {
      PaletteResult r;
      r.kind = PaletteResultKind::kWebSearch;
      r.title = "Search " + default_search_name_ + " for \"" + effective + "\"";
      r.subtitle = default_search_name_;
      r.target_url = ExpandTemplate(default_search_template_, effective);
      r.score = 5;
      results.push_back(std::move(r));
    }
  }

  std::sort(results.begin(), results.end(), [](const PaletteResult& a, const PaletteResult& b) {
    return a.score > b.score;
  });
  return results;
}

}  // namespace kin
