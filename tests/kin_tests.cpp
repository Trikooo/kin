#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "kin/adblock_engine.h"
#include "kin/browser_data.h"
#include "kin/browser_importer.h"
#include "kin/jsonc.h"
#include "kin/key_event.h"
#include "kin/keymap_engine.h"
#include "kin/mode_controller.h"
#include "kin/tab_space_model.h"
#include "kin/when_expr.h"

namespace {

int g_passed = 0;
int g_failed = 0;

#define EXPECT_TRUE(cond)                                                            \
  do {                                                                               \
    if (!(cond)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond << "\n";  \
      ++g_failed;                                                                    \
    } else {                                                                         \
      ++g_passed;                                                                    \
    }                                                                                \
  } while (0)

#define EXPECT_EQ(a, b)                                                                              \
  do {                                                                                               \
    auto _a = (a);                                                                                   \
    auto _b = (b);                                                                                   \
    if (!(_a == _b)) {                                                                               \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #a " != " #b << "\n";           \
      ++g_failed;                                                                                    \
    } else {                                                                                         \
      ++g_passed;                                                                                    \
    }                                                                                                \
  } while (0)

std::string ReadFile(const std::string& path) {
  std::ifstream f(path);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

kin::KeyEvent MakeKeyDown(std::string_view spec,
                          std::string phys = "KeyX",
                          uint64_t ts = 1000,
                          kin::PlatformOS os = kin::PlatformOS::kLinux) {
  kin::KeyEvent ev;
  ev.type = kin::KeyEventType::kRawKeyDown;
  ev.stroke = *kin::ParseKeyStroke(spec, os);
  ev.physical_code = std::move(phys);
  ev.timestamp_ms = ts;
  return ev;
}

void TestKeyParsing() {
  auto linux_mod = kin::ParseKeyStroke("mod+t", kin::PlatformOS::kLinux);
  EXPECT_TRUE(linux_mod.has_value());
  EXPECT_EQ(kin::FormatKeyStroke(*linux_mod), std::string("ctrl+t"));

  auto mac_mod = kin::ParseKeyStroke("mod+t", kin::PlatformOS::kMac);
  EXPECT_TRUE(mac_mod.has_value());
  EXPECT_EQ(kin::FormatKeyStroke(*mac_mod), std::string("meta+t"));

  auto upper_h = kin::ParseKeyStroke("H");
  EXPECT_TRUE(upper_h.has_value());
  EXPECT_EQ(kin::FormatKeyStroke(*upper_h), std::string("shift+h"));

  auto chord = kin::ParseKeyChord("spc y");
  EXPECT_TRUE(chord.has_value());
  EXPECT_EQ(kin::FormatKeyChord(*chord), std::string("space y"));
}

void TestWhenExpr() {
  kin::EvalContext ctx;
  ctx.SetString("mode", "normal");
  ctx.SetString("overlay", "none");
  ctx.SetBool("overlaySearch", false);
  ctx.SetString("domain", "docs.google.com");

  auto e1 = kin::WhenExpr::Parse("mode == normal && overlay == none && !overlaySearch");
  EXPECT_TRUE(e1.ok());
  EXPECT_TRUE(e1.expr->Evaluate(ctx));

  auto e2 = kin::WhenExpr::Parse("domain =~ \"^docs\\\\.\" || mode == input");
  EXPECT_TRUE(e2.ok());
  EXPECT_TRUE(e2.expr->Evaluate(ctx));

  ctx.SetString("mode", "input");
  EXPECT_TRUE(!e1.expr->Evaluate(ctx));

  auto bad = kin::WhenExpr::Parse("mode == (");
  EXPECT_TRUE(!bad.ok());
}

void TestJsonc() {
  const char* src = R"(
    // Top comment
    {
      /* block comment */
      "version": 1,
      "items": ["a", "b",], // trailing comma
    }
  )";
  auto res = kin::ParseJsonc(src);
  EXPECT_TRUE(res.ok());
  EXPECT_EQ(res.value->Get("version")->AsInt(), int64_t{1});
  EXPECT_EQ(res.value->Get("items")->AsArray().size(), size_t{2});

  auto bad = kin::ParseJsonc("{\n  \"a\": \n}");
  EXPECT_TRUE(!bad.ok());
  EXPECT_EQ(bad.line, size_t{3});
}

void TestModeControllerAndAutofocus() {
  kin::ModeController mc;
  EXPECT_EQ(mc.mode(), kin::InputMode::kNormal);

  // Page loads at t=1000 and immediately autofocuses an input at t=1100 -> stay Normal!
  mc.OnNavigationCommitted(1000);
  mc.OnTextInputFocusChanged(true, 1100);
  EXPECT_EQ(mc.mode(), kin::InputMode::kNormal);

  // User clicks at t=1200 and input focuses at t=1210 -> auto-enter Input!
  mc.OnUserPointerGesture(1200);
  mc.OnTextInputFocusChanged(true, 1210);
  EXPECT_EQ(mc.mode(), kin::InputMode::kInput);

  // Input blurs -> auto-exit back to Normal
  mc.OnTextInputFocusChanged(false, 1300);
  EXPECT_EQ(mc.mode(), kin::InputMode::kNormal);

  // Manual `i` pins Input mode even if focus blurs
  mc.EnterInput(true);
  mc.OnTextInputFocusChanged(false, 1400);
  EXPECT_EQ(mc.mode(), kin::InputMode::kInput);
  mc.ExitInput();
  EXPECT_EQ(mc.mode(), kin::InputMode::kNormal);

  // Tab list search: first Dismiss exits search, second closes overlay
  mc.OpenOverlay(kin::OverlayKind::kTabList, false);
  mc.SetOverlaySearch(true);
  mc.DismissOverlay();
  EXPECT_EQ(mc.overlay(), kin::OverlayKind::kTabList);
  EXPECT_TRUE(!mc.overlay_search());
  mc.DismissOverlay();
  EXPECT_EQ(mc.overlay(), kin::OverlayKind::kNone);
}

void TestKeymapEngineAndOrphanSuppression() {
  kin::KeymapEngine engine(kin::PlatformOS::kLinux);
  std::string defaults = ReadFile("chromium/default_keybindings.jsonc");
  auto rep = engine.LoadJsonc(defaults, false);
  EXPECT_TRUE(rep.ok);
  EXPECT_TRUE(rep.warnings.empty());

  // User layer: unbind `r`, add custom `t y` (should produce prefix-shadow warning against `t`)
  const char* user_cfg = R"({
    "bindings": [
      { "key": "r", "command": "-nav.reload" },
      { "key": "t y", "command": "palette.open", "args": { "initialQuery": "@yt " }, "when": "mode == normal && overlay == none" }
    ]
  })";
  auto urep = engine.LoadJsonc(user_cfg, true);
  EXPECT_TRUE(urep.ok);
  EXPECT_TRUE(!urep.warnings.empty());  // Shadowing warning detected

  kin::ModeController mode(engine.options().mode_options);
  kin::EvalContext ctx;

  // Press `b` in Normal mode -> opens tab list
  auto r1 = engine.HandleEvent(MakeKeyDown("b", "KeyB", 100), mode, ctx);
  EXPECT_EQ(r1.action, kin::DispatchAction::kExecuteCommand);
  EXPECT_EQ(r1.command, std::string("tabs.openList"));

  // Subsequent kChar for KeyB must be suppressed even if overlay enters search
  mode.OpenOverlay(kin::OverlayKind::kTabList, true);
  kin::KeyEvent orphan_char;
  orphan_char.type = kin::KeyEventType::kChar;
  orphan_char.physical_code = "KeyB";
  orphan_char.text = "b";
  auto r_orphan = engine.HandleEvent(orphan_char, mode, ctx);
  EXPECT_EQ(r_orphan.action, kin::DispatchAction::kConsume);

  // Release KeyB clears suppression
  kin::KeyEvent key_up;
  key_up.type = kin::KeyEventType::kKeyUp;
  key_up.physical_code = "KeyB";
  engine.HandleEvent(key_up, mode, ctx);

  // Dismiss overlay back to normal
  mode.DismissOverlay();
  mode.DismissOverlay();

  // Multi-key chord `g g` -> scrollTop
  auto g1 = engine.HandleEvent(MakeKeyDown("g", "KeyG", 500), mode, ctx);
  EXPECT_EQ(g1.action, kin::DispatchAction::kPendingChord);
  auto g2 = engine.HandleEvent(MakeKeyDown("g", "KeyG", 600), mode, ctx);
  EXPECT_EQ(g2.action, kin::DispatchAction::kExecuteCommand);
  EXPECT_EQ(g2.command, std::string("page.scrollTop"));

  // Unbound `r` in normal mode is swallowed
  auto r_swallow = engine.HandleEvent(MakeKeyDown("r", "KeyR", 700), mode, ctx);
  EXPECT_EQ(r_swallow.action, kin::DispatchAction::kConsume);

  // Shadowed `t` waits for chord timeout, then falls back to `palette.open`
  auto t1 = engine.HandleEvent(MakeKeyDown("t", "KeyT", 1000), mode, ctx);
  EXPECT_EQ(t1.action, kin::DispatchAction::kPendingChord);
  auto timed_out = engine.PollChordTimeout(1700);
  EXPECT_TRUE(timed_out.has_value());
  EXPECT_EQ(timed_out->command, std::string("palette.open"));

  // IME composing bypasses keymap completely
  kin::KeyEvent ime = MakeKeyDown("b", "KeyB", 2000);
  ime.is_composing = true;
  auto r_ime = engine.HandleEvent(ime, mode, ctx);
  EXPECT_EQ(r_ime.action, kin::DispatchAction::kForwardToPage);

  // Command search finds keybindings live
  auto hits = engine.SearchCommands("tab list");
  EXPECT_TRUE(!hits.empty());
  EXPECT_EQ(hits.front().command.id, std::string("tabs.openList"));
}

void TestTabsSpacesAndPalette() {
  kin::KeymapEngine keymap(kin::PlatformOS::kLinux);
  keymap.LoadJsonc(ReadFile("chromium/default_keybindings.jsonc"), false);

  kin::TabSpaceModel model;
  uint64_t work = model.CreateSpace("Work");
  uint64_t research = model.CreateSpace("Research");

  uint64_t t1 = model.OpenTab("Chromium Design Docs", "https://chromium.org/developers", true, work);
  uint64_t t2 = model.OpenTab("Neovim Manual", "https://neovim.io/doc/", true, work);
  uint64_t t3 = model.OpenTab("Arch Linux Wiki", "https://wiki.archlinux.org/", true, work);
  model.OpenTab("Rust Reference", "https://doc.rust-lang.org/reference/", true, research);

  // Active space is Work, active tab is t3. MRU order: [t3, t2, t1]
  EXPECT_EQ(model.ActiveTab()->id, t3);
  EXPECT_EQ(model.CycleTabMRU(+1)->id, t2);
  EXPECT_EQ(model.CycleTabMRU(+1)->id, t1);
  EXPECT_EQ(model.CycleTabMRU(-1)->id, t2);
  model.CommitMRUCycle();
  EXPECT_EQ(model.ActiveTab()->id, t2);

  // Vertical <-> Horizontal toggle
  EXPECT_EQ(model.tab_layout(), kin::TabLayout::kVertical);
  model.ToggleTabLayout();
  EXPECT_EQ(model.tab_layout(), kin::TabLayout::kHorizontal);

  // Switch space to Research
  EXPECT_TRUE(model.SwitchSpaceByIndex(1));
  EXPECT_EQ(model.ActiveSpace()->name, std::string("Research"));
  EXPECT_EQ(model.ActiveTab()->title, std::string("Rust Reference"));

  // Tab search in Work
  model.SwitchSpaceByIndex(0);
  auto filtered = model.FilterTabsInActiveSpace("nvim");
  EXPECT_EQ(filtered.size(), size_t{1});
  EXPECT_EQ(filtered.front().id, t2);

  // Unified palette `t`: Arc-style `@yt` quick site search
  auto yt = model.QueryPalette("@yt modal browser", keymap);
  EXPECT_TRUE(!yt.empty());
  EXPECT_EQ(yt.front().kind, kin::PaletteResultKind::kSiteSearch);
  EXPECT_EQ(yt.front().target_url, std::string("https://www.youtube.com/results?search_query=modal+browser"));

  // Unified palette `t`: Extension search
  model.RegisterExtension({"bitwarden", "Bitwarden Password Manager", "Autofill credentials"});
  auto ext = model.QueryPalette("bitwarden", keymap);
  EXPECT_TRUE(!ext.empty());
  EXPECT_EQ(ext.front().kind, kin::PaletteResultKind::kExtension);

  // Unified palette `t`: Command-only mode (`>`)
  auto cmds = model.QueryPalette(">ad blocker", keymap);
  EXPECT_TRUE(!cmds.empty());
  EXPECT_EQ(cmds.front().action_id, std::string("adblock.toggleSite"));
  EXPECT_EQ(cmds.front().shortcut, std::string("space a"));

  // Essentials & drag-and-drop tab reordering
  EXPECT_TRUE(model.SetTabEssential(t1, true));
  EXPECT_EQ(model.EssentialTabs().size(), size_t{1});
  EXPECT_EQ(model.RegularTabsInActiveSpace().size(), size_t{2});
  EXPECT_TRUE(model.MoveTabInActiveSpace(t3, 0));
  EXPECT_EQ(model.RegularTabsInActiveSpace().front().id, t3);

  // Tab Groups & persistence round-trip
  uint64_t gid = model.GroupTabsTogether(t2, t3);
  EXPECT_TRUE(gid > 0);
  EXPECT_EQ(model.GroupsInActiveSpace().size(), size_t{1});
  auto saved = model.ToJson();
  kin::TabSpaceModel restored;
  EXPECT_TRUE(restored.FromJson(saved));
  EXPECT_EQ(restored.GroupsInActiveSpace().size(), size_t{1});

  auto cleared = model.ClearRegularTabsInActiveSpace();
  EXPECT_EQ(cleared.size(), size_t{2});
  EXPECT_EQ(model.EssentialTabs().size(), size_t{1});
}

void TestBrowserDataStore() {
  kin::BrowserDataStore store;
  store.RecordVisit("https://github.com/kin", "Kin Repo", 1700000100);
  store.RecordVisit("https://news.ycombinator.com", "Hacker News", 1700000200);
  store.RecordVisit("https://github.com/kin", "Kin Repo", 1700000300);

  auto hits = store.SearchHistory("kin");
  EXPECT_EQ(hits.size(), size_t{1});
  EXPECT_EQ(hits.front().visit_count, 2);

  store.AddBookmark("https://neovim.io", "Neovim", "Dev");
  EXPECT_EQ(store.SearchBookmarks("nvim").size(), size_t{1});

  uint64_t dl_id = store.NextDownloadId();
  store.UpsertDownload({dl_id, "kin.tar.gz", "https://kin.dev/kin.tar.gz", "/tmp/kin.tar.gz",
                        1024, 2048, "completed", 1700000400});
  EXPECT_EQ(store.downloads().size(), size_t{1});

  auto json = store.ToJson();
  kin::BrowserDataStore reloaded;
  EXPECT_TRUE(reloaded.FromJson(json));
  EXPECT_EQ(reloaded.history().size(), size_t{2});
  EXPECT_EQ(reloaded.bookmarks().size(), size_t{1});
  EXPECT_EQ(reloaded.downloads().size(), size_t{1});
}

void TestNativeAdblocker() {
  kin::AdblockEngine ab;
  auto stats = ab.LoadFilterList(ReadFile("chromium/filter_lists/kin_default_filters.txt"));
  EXPECT_TRUE(stats.network_block_rules >= 15);
  EXPECT_TRUE(stats.cosmetic_rules >= 4);

  // Domain-anchored tracker blocked (including subdomain)
  auto r1 = ab.ShouldBlock({"https://stats.g.doubleclick.net/r/collect?v=1",
                            "https://news.ycombinator.com/",
                            kin::ResourceType::kXmlHttpRequest});
  EXPECT_TRUE(r1.blocked);

  // Third-party script rule blocks on external site, allows first-party
  auto r2 = ab.ShouldBlock({"https://connect.facebook.net/en_US/fbevents.js",
                            "https://example.org/article",
                            kin::ResourceType::kScript});
  EXPECT_TRUE(r2.blocked);

  auto r3 = ab.ShouldBlock({"https://connect.facebook.net/en_US/fbevents.js",
                            "https://facebook.net/home",
                            kin::ResourceType::kScript});
  EXPECT_TRUE(!r3.blocked);

  // Exception rule overrides block rule
  ab.LoadFilterList("||cdn.example.com^$script\n");
  auto r4 = ab.ShouldBlock({"https://cdn.example.com/analytics-safe.js",
                            "https://app.test/",
                            kin::ResourceType::kScript});
  EXPECT_TRUE(!r4.blocked);
  EXPECT_TRUE(r4.excepted);

  // Per-site toggle disables blocking on that domain
  EXPECT_TRUE(!ab.ToggleSite("news.ycombinator.com"));
  auto r5 = ab.ShouldBlock({"https://stats.g.doubleclick.net/r/collect",
                            "https://news.ycombinator.com/",
                            kin::ResourceType::kXmlHttpRequest});
  EXPECT_TRUE(!r5.blocked);

  // Cosmetic CSS generation (includes YouTube-specific rule + generic selectors)
  std::string yt_css = ab.BuildCosmeticStylesheet("www.youtube.com");
  EXPECT_TRUE(yt_css.find("ytd-ad-slot-renderer") != std::string::npos);
  EXPECT_TRUE(yt_css.find(".ad-banner") != std::string::npos);

  // Cosmetic exception removes selector
  ab.LoadFilterList("youtube.com#@#ytd-ad-slot-renderer\n");
  std::string yt_css_after = ab.BuildCosmeticStylesheet("www.youtube.com");
  EXPECT_TRUE(yt_css_after.find("ytd-ad-slot-renderer") == std::string::npos);
}

void TestSessionSerialization() {
  kin::TabSpaceModel model;
  uint64_t work = model.CreateSpace("Work", "#7aa2f7");
  uint64_t media = model.CreateSpace("Media", "#a78bfa");
  uint64_t t1 = model.OpenTab("Start", "kin://start", true, work);
  uint64_t t2 = model.OpenTab("Hacker News", "https://news.ycombinator.com", true, work);
  uint64_t t3 = model.OpenTab("Wikipedia", "https://en.wikipedia.org", true, media);
  model.SetTabEssential(t2, true);
  model.ToggleTabLayout();
  model.SwitchSpaceById(media);
  EXPECT_EQ(model.ActiveTab()->id, t3);

  std::string dump = model.ToJson().Dump();
  EXPECT_TRUE(dump.find("\"activeSpaceId\"") != std::string::npos);
  EXPECT_TRUE(dump.find("\"mru\"") != std::string::npos);

  auto parsed = kin::ParseJsonc(dump);
  EXPECT_TRUE(parsed.ok());

  kin::TabSpaceModel restored;
  std::string error;
  EXPECT_TRUE(restored.FromJson(*parsed.value, &error));
  EXPECT_TRUE(error.empty());
  EXPECT_EQ(restored.spaces().size(), size_t{2});
  EXPECT_EQ(restored.tabs().size(), size_t{3});
  EXPECT_EQ(restored.ActiveSpace()->id, media);
  EXPECT_EQ(restored.ActiveTab()->id, t3);
  EXPECT_EQ(restored.tab_layout(), kin::TabLayout::kHorizontal);
  EXPECT_EQ(restored.EssentialTabs().size(), size_t{1});
  EXPECT_EQ(restored.EssentialTabs().front().id, t2);

  // Restored model continues issuing fresh ids.
  uint64_t t4 = restored.OpenTab("New Tab", "https://example.com", true, work);
  EXPECT_TRUE(t4 > t3);
  EXPECT_TRUE(t4 > t2);
  EXPECT_TRUE(t4 > t1);

  // Invalid sessions are rejected without touching the current model.
  kin::TabSpaceModel kept;
  kept.CreateSpace("Keep");
  kept.OpenTab("Keep", "https://keep.example", true);
  auto invalid = kin::ParseJsonc(
      R"({"version":1,"spaces":[{"id":1,"name":"A"}],
          "tabs":[{"id":1,"spaceId":99,"title":"x","url":"y"}]})");
  EXPECT_TRUE(invalid.ok());
  error.clear();
  EXPECT_TRUE(!kept.FromJson(*invalid.value, &error));
  EXPECT_TRUE(!error.empty());
  EXPECT_EQ(kept.spaces().size(), size_t{1});
  EXPECT_EQ(kept.spaces().front().name, std::string("Keep"));
}

void TestFilterCache() {
  kin::AdblockEngine engine;
  engine.LoadFilterList(ReadFile("chromium/filter_lists/kin_default_filters.txt"));
  engine.LoadFilterList(
      "||tracker.example^$third-party\n"
      "##.cache-test-ad\n"
      "site.example##.site-ad\n"
      "site.example#@#.cache-test-ad\n");
  const auto before = engine.stats();

  auto path = std::filesystem::temp_directory_path() / "kin_filter_cache_test.bin";
  std::string error;
  EXPECT_TRUE(engine.SaveBinary(path.string(), &error));
  EXPECT_TRUE(error.empty());

  kin::AdblockEngine restored;
  EXPECT_TRUE(restored.LoadBinary(path.string(), &error));
  EXPECT_TRUE(error.empty());
  EXPECT_EQ(restored.stats().network_block_rules, before.network_block_rules);
  EXPECT_EQ(restored.stats().network_exception_rules, before.network_exception_rules);
  EXPECT_EQ(restored.stats().cosmetic_rules, before.cosmetic_rules);
  EXPECT_EQ(restored.stats().cosmetic_exception_rules, before.cosmetic_exception_rules);

  auto blocked = restored.ShouldBlock({"https://tracker.example/pixel",
                                       "https://news.example/",
                                       kin::ResourceType::kImage});
  EXPECT_TRUE(blocked.blocked);

  std::string css = restored.BuildCosmeticStylesheet("www.site.example");
  EXPECT_TRUE(css.find(".site-ad") != std::string::npos);
  EXPECT_TRUE(css.find(".cache-test-ad") == std::string::npos);

  // A corrupt cache must be rejected without clobbering the existing engine.
  {
    std::ofstream bad(path, std::ios::binary | std::ios::trunc);
    bad << "not a kin cache";
  }
  kin::AdblockEngine kept;
  kept.LoadFilterList("||keep.example^\n");
  error.clear();
  EXPECT_TRUE(!kept.LoadBinary(path.string(), &error));
  EXPECT_TRUE(!error.empty());
  EXPECT_TRUE(kept.ShouldBlock({"https://keep.example/x", "https://a.test/",
                                kin::ResourceType::kScript})
                  .blocked);

  std::filesystem::remove(path);
}

void TestNewBindingsAndPaletteNoSwitchTab() {
  kin::KeymapEngine engine(kin::PlatformOS::kLinux);
  auto loaded = engine.LoadJsonc(
      ReadFile("chromium/default_keybindings.jsonc"), false);
  EXPECT_TRUE(loaded.ok);

  kin::ModeController mode(engine.options().mode_options);
  kin::EvalContext ctx;

  auto res_i = engine.HandleEvent(MakeKeyDown("i", "KeyI", 100), mode, ctx);
  EXPECT_EQ(res_i.action, kin::DispatchAction::kExecuteCommand);
  EXPECT_EQ(res_i.command, std::string("mode.enterInputFocusFirst"));

  auto res_a = engine.HandleEvent(MakeKeyDown("a", "KeyA", 200), mode, ctx);
  EXPECT_EQ(res_a.action, kin::DispatchAction::kExecuteCommand);
  EXPECT_EQ(res_a.command, std::string("mode.enterInput"));

  auto res_q = engine.HandleEvent(MakeKeyDown("?", "Slash", 300), mode, ctx);
  EXPECT_EQ(res_q.action, kin::DispatchAction::kExecuteCommand);
  EXPECT_EQ(res_q.command, std::string("keybinds.open"));

  // Palette queries must never return Switch to Tab (kOpenTab).
  kin::TabSpaceModel model;
  uint64_t work = model.CreateSpace("Work");
  model.OpenTab("Kin Browser", "https://github.com/trikoo/kin", true, work);
  for (const auto& item : model.QueryPalette("", engine)) {
    EXPECT_TRUE(item.kind != kin::PaletteResultKind::kOpenTab);
  }
  for (const auto& item : model.QueryPalette("github", engine)) {
    EXPECT_TRUE(item.kind != kin::PaletteResultKind::kOpenTab);
  }
}

}  // namespace

int main() {
  TestKeyParsing();
  TestWhenExpr();
  TestJsonc();
  TestModeControllerAndAutofocus();
  TestKeymapEngineAndOrphanSuppression();
  TestTabsSpacesAndPalette();
  TestBrowserDataStore();
  TestSessionSerialization();
  TestNativeAdblocker();
  TestFilterCache();
  TestNewBindingsAndPaletteNoSwitchTab();

  std::cout << "Kin Core Tests: " << g_passed << " passed, " << g_failed << " failed.\n";
  return g_failed == 0 ? 0 : 1;
}
