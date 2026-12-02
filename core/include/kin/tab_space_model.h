#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kin/keymap_engine.h"

namespace kin {

enum class TabLayout {
  kVertical,
  kHorizontal,
};

std::string_view TabLayoutName(TabLayout layout);

struct SpaceInfo {
  uint64_t id = 0;
  std::string name;
  std::string accent_color;
};

struct TabGroupInfo {
  uint64_t id = 0;
  uint64_t space_id = 0;
  std::string name;
  std::string color = "#7aa2f7";
  bool collapsed = false;
};

struct TabInfo {
  uint64_t id = 0;
  uint64_t space_id = 0;
  uint64_t group_id = 0;  // 0 = ungrouped
  std::string title;
  std::string url;
  bool essential = false;
  bool pinned = false;
  bool audio_playing = false;
};

struct SiteSearchEngine {
  std::string keyword;       // e.g. "yt", "gh", "w"
  std::string name;          // e.g. "YouTube", "GitHub"
  std::string url_template;  // Contains "{query}"
};

struct ExtensionAction {
  std::string id;
  std::string name;
  std::string description;
};

enum class PaletteResultKind {
  kSiteSearch,
  kOpenTab,
  kCommand,
  kExtension,
  kNavigateUrl,
  kWebSearch,
};

struct PaletteResult {
  PaletteResultKind kind = PaletteResultKind::kWebSearch;
  std::string title;
  std::string subtitle;
  std::string action_id;
  std::string target_url;
  std::string shortcut;
  uint64_t tab_id = 0;
  int score = 0;
};

class TabSpaceModel {
 public:
  TabSpaceModel();

  // Spaces
  uint64_t CreateSpace(std::string name, std::string accent_color = "#7aa2f7");
  bool SwitchSpaceByIndex(size_t index);
  bool SwitchSpaceById(uint64_t space_id);
  const SpaceInfo* ActiveSpace() const;
  const std::vector<SpaceInfo>& spaces() const { return spaces_; }

  // Tab Groups (Ardia/Arc collapsible named groups per Space)
  uint64_t CreateTabGroup(std::string name, std::string color = "#7aa2f7",
                          std::optional<uint64_t> space_id = std::nullopt);
  bool AssignTabToGroup(uint64_t tab_id, uint64_t group_id);
  uint64_t GroupTabsTogether(uint64_t tab_a, uint64_t tab_b);
  bool ToggleGroupCollapsed(uint64_t group_id);
  bool RenameTabGroup(uint64_t group_id, std::string name);
  bool DeleteTabGroup(uint64_t group_id);
  const TabGroupInfo* FindGroup(uint64_t group_id) const;
  std::vector<TabGroupInfo> GroupsInActiveSpace() const;

  // Tabs
  uint64_t OpenTab(std::string title, std::string url, bool activate = true,
                   std::optional<uint64_t> space_id = std::nullopt);
  bool CloseTab(uint64_t tab_id);
  bool ActivateTab(uint64_t tab_id);
  bool UpdateTab(uint64_t tab_id, std::optional<std::string> title, std::optional<std::string> url);
  bool SetTabEssential(uint64_t tab_id, bool essential);
  bool ToggleTabEssential(uint64_t tab_id);
  bool MoveTabInActiveSpace(uint64_t tab_id, size_t target_regular_index);
  std::vector<uint64_t> ClearRegularTabsInActiveSpace();
  const TabInfo* ActiveTab() const;
  std::vector<TabInfo> EssentialTabs() const;
  std::vector<TabInfo> RegularTabsInActiveSpace() const;
  std::vector<TabInfo> TabsInActiveSpace() const;
  std::vector<TabInfo> MruTabsInActiveSpace() const;
  const std::vector<TabInfo>& tabs() const { return tabs_; }

  // Session persistence. FromJson validates the whole document before
  // replacing the current state; on failure the model is left untouched.
  JsonValue ToJson() const;
  bool FromJson(const JsonValue& json, std::string* error = nullptr);

  // MRU cycling for Ctrl+Tab / Ctrl+Shift+Tab
  const TabInfo* CycleTabMRU(int delta);
  void CommitMRUCycle();

  // Tab view layout
  TabLayout tab_layout() const { return tab_layout_; }
  void ToggleTabLayout();

  // Centered Tab List search (`b` -> `s`)
  std::vector<TabInfo> FilterTabsInActiveSpace(std::string_view query) const;

  // Arc-style site search & extensions
  void RegisterSiteSearch(SiteSearchEngine engine);
  void RegisterExtension(ExtensionAction ext);
  void SetDefaultSearchTemplate(std::string name, std::string url_template);

  // Unified Command / Search Palette (`t`)
  std::vector<PaletteResult> QueryPalette(std::string_view raw_query,
                                          const KeymapEngine& keymap) const;

 private:
  void TouchMRU(uint64_t space_id, uint64_t tab_id);
  std::vector<uint64_t>& EnsureMruList(uint64_t space_id);

  uint64_t next_space_id_ = 1;
  uint64_t next_group_id_ = 1;
  uint64_t next_tab_id_ = 1;
  uint64_t active_space_id_ = 0;
  uint64_t active_tab_id_ = 0;
  TabLayout tab_layout_ = TabLayout::kVertical;

  std::vector<SpaceInfo> spaces_;
  std::vector<TabGroupInfo> groups_;
  std::vector<TabInfo> tabs_;
  std::unordered_map<uint64_t, std::vector<uint64_t>> space_mru_;  // front = most recent
  std::unordered_map<uint64_t, uint64_t> space_active_tab_;

  bool mru_cycling_ = false;
  size_t mru_cursor_ = 0;

  std::vector<SiteSearchEngine> site_engines_;
  std::vector<ExtensionAction> extensions_;
  std::string default_search_name_ = "DuckDuckGo";
  std::string default_search_template_ = "https://duckduckgo.com/?q={query}";
};

}  // namespace kin
