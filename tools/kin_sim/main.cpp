#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "kin/adblock_engine.h"
#include "kin/key_event.h"
#include "kin/keymap_engine.h"
#include "kin/mode_controller.h"
#include "kin/tab_space_model.h"

namespace {

std::string ReadFile(const std::string& path) {
  std::ifstream f(path);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

void PrintStatus(const kin::ModeController& mode,
                 const kin::TabSpaceModel& tabs,
                 const kin::AdblockEngine& ab) {
  const auto* space = tabs.ActiveSpace();
  const auto* tab = tabs.ActiveTab();
  std::cout << "[mode=" << kin::InputModeName(mode.mode())
            << " | overlay=" << kin::OverlayKindName(mode.overlay())
            << (mode.overlay_search() ? "(search)" : "")
            << " | layout=" << kin::TabLayoutName(tabs.tab_layout())
            << " | space=" << (space ? space->name : "-")
            << " | tab=" << (tab ? tab->title : "-")
            << " | blocked=" << ab.total_blocked() << "]\n";
}

void PrintHelp() {
  std::cout << "Kin Local Simulator Commands:\n"
            << "  key <stroke>            Simulate key press (e.g. 'key b', 'key s', 'key t', 'key ctrl+tab', 'key g')\n"
            << "  palette <query>         Query the `t` command/search palette (e.g. 'palette @yt neovim', 'palette >ad')\n"
            << "  tabs [filter]           Show centered tab list for active space\n"
            << "  adblock <url> [src]     Test built-in ad blocker on a request URL\n"
            << "  cosmetic <domain>       Print injected cosmetic CSS for a domain\n"
            << "  status                  Show current modal/space/tab state\n"
            << "  quit                    Exit simulator\n";
}

}  // namespace

int main() {
  kin::KeymapEngine keymap;
  auto load = keymap.LoadJsonc(ReadFile("chromium/default_keybindings.jsonc"), false);
  if (!load.ok) {
    std::cerr << "Failed to load defaults: " << load.error << "\n";
    return 1;
  }

  kin::ModeController mode(keymap.options().mode_options);
  kin::TabSpaceModel tabs;
  kin::AdblockEngine adblock;
  adblock.LoadFilterList(ReadFile("chromium/filter_lists/kin_default_filters.txt"));

  uint64_t work = tabs.CreateSpace("Work");
  uint64_t chill = tabs.CreateSpace("Media");
  tabs.OpenTab("Kin Architecture", "https://kin.dev/docs", true, work);
  tabs.OpenTab("Chromium Source", "https://source.chromium.org", true, work);
  tabs.OpenTab("Neovim Docs", "https://neovim.io/doc", true, work);
  tabs.OpenTab("YouTube", "https://www.youtube.com", true, chill);
  tabs.RegisterExtension({"1pass", "1Password", "Password manager autofill"});
  tabs.RegisterExtension({"darkreader", "Dark Reader", "Force dark theme on pages"});

  std::cout << "=== Kin Core Interactive Simulator ===\n";
  PrintHelp();
  PrintStatus(mode, tabs, adblock);

  uint64_t clock_ms = 1000;
  std::string line;
  while (true) {
    std::cout << "kin> ";
    if (!std::getline(std::cin, line)) break;
    std::istringstream iss(line);
    std::string cmd;
    iss >> cmd;
    if (cmd.empty()) continue;
    if (cmd == "quit" || cmd == "exit") break;
    if (cmd == "help") {
      PrintHelp();
      continue;
    }
    if (cmd == "status") {
      PrintStatus(mode, tabs, adblock);
      continue;
    }

    if (cmd == "key") {
      std::string stroke_str;
      iss >> stroke_str;
      auto stroke = kin::ParseKeyStroke(stroke_str);
      if (!stroke) {
        std::cout << "Invalid key stroke: " << stroke_str << "\n";
        continue;
      }
      kin::KeyEvent ev;
      ev.type = kin::KeyEventType::kRawKeyDown;
      ev.stroke = *stroke;
      ev.physical_code = "Sim_" + stroke->key;
      ev.timestamp_ms = (clock_ms += 100);

      kin::EvalContext ctx;
      if (const auto* tab = tabs.ActiveTab()) {
        ctx.SetString("url", tab->url);
        ctx.SetString("domain", kin::AdblockEngine::ExtractHost(tab->url));
      }

      auto res = keymap.HandleEvent(ev, mode, ctx);
      switch (res.action) {
        case kin::DispatchAction::kExecuteCommand:
          std::cout << "-> EXEC: " << res.command << "\n";
          if (res.command == "tabs.openList") mode.OpenOverlay(kin::OverlayKind::kTabList, false);
          else if (res.command == "tabs.list.focusSearch") mode.SetOverlaySearch(true);
          else if (res.command == "tabs.toggleLayout") tabs.ToggleTabLayout();
          else if (res.command == "palette.open") mode.OpenOverlay(kin::OverlayKind::kCommandPalette, true);
          else if (res.command == "spaces.openSwitcher") mode.OpenOverlay(kin::OverlayKind::kSpaceSwitcher, false);
          else if (res.command == "keybinds.open") mode.OpenOverlay(kin::OverlayKind::kKeybinds, true);
          else if (res.command == "overlay.dismiss") mode.DismissOverlay();
          else if (res.command == "mode.enterInput") mode.EnterInput(true);
          else if (res.command == "mode.exitInput") mode.ExitInput();
          else if (res.command == "mode.togglePassthrough") mode.TogglePassthrough();
          else if (res.command == "tabs.nextMRU") { tabs.CycleTabMRU(+1); tabs.CommitMRUCycle(); }
          else if (res.command == "tabs.prevMRU") { tabs.CycleTabMRU(-1); tabs.CommitMRUCycle(); }
          else if (res.command == "spaces.switch") {
            if (const auto* idx = res.args.Get("index")) tabs.SwitchSpaceByIndex(static_cast<size_t>(idx->AsInt()));
          } else if (res.command == "adblock.toggleSite") {
            if (const auto* tab = tabs.ActiveTab()) {
              std::string host = kin::AdblockEngine::ExtractHost(tab->url);
              bool enabled = adblock.ToggleSite(host);
              std::cout << "   Adblock on " << host << ": " << (enabled ? "ON" : "OFF") << "\n";
            }
          }
          break;
        case kin::DispatchAction::kPendingChord:
          std::cout << "-> PENDING CHORD: " << res.pending_chord << "...\n";
          break;
        case kin::DispatchAction::kConsume:
          std::cout << "-> CONSUMED (swallowed in normal/overlay mode)\n";
          break;
        case kin::DispatchAction::kForwardToPage:
          std::cout << "-> FORWARDED TO WEBPAGE\n";
          break;
        case kin::DispatchAction::kRouteToOverlayInput:
          std::cout << "-> TYPED INTO OVERLAY SEARCH BOX\n";
          break;
      }
      PrintStatus(mode, tabs, adblock);
    } else if (cmd == "palette") {
      std::string query;
      std::getline(iss, query);
      auto results = tabs.QueryPalette(query, keymap);
      for (size_t i = 0; i < std::min<size_t>(results.size(), 8); ++i) {
        const auto& r = results[i];
        std::cout << "  [" << i + 1 << "] " << r.title;
        if (!r.shortcut.empty()) std::cout << "  (" << r.shortcut << ")";
        std::cout << "  — " << r.subtitle;
        if (!r.target_url.empty()) std::cout << "  => " << r.target_url;
        std::cout << "\n";
      }
    } else if (cmd == "tabs") {
      std::string filter;
      std::getline(iss, filter);
      if (!filter.empty() && filter[0] == ' ') filter.erase(0, 1);
      auto list = tabs.FilterTabsInActiveSpace(filter);
      std::cout << "Tab List (" << kin::TabLayoutName(tabs.tab_layout()) << "):\n";
      for (const auto& t : list) {
        bool active = tabs.ActiveTab() && tabs.ActiveTab()->id == t.id;
        std::cout << (active ? " * " : "   ") << t.title << " (" << t.url << ")\n";
      }
    } else if (cmd == "adblock") {
      std::string url, src;
      iss >> url >> src;
      if (src.empty()) src = "https://example.org/";
      auto m = adblock.ShouldBlock({url, src, kin::ResourceType::kScript});
      std::cout << (m.blocked ? "BLOCKED" : (m.excepted ? "ALLOWED (exception)" : "ALLOWED"));
      if (!m.matched_rule.empty()) std::cout << " by rule: " << m.matched_rule;
      std::cout << "\n";
    } else if (cmd == "cosmetic") {
      std::string domain;
      iss >> domain;
      std::cout << adblock.BuildCosmeticStylesheet(domain) << "\n";
    } else {
      std::cout << "Unknown command '" << cmd << "'. Type 'help'.\n";
    }
  }
  return 0;
}
