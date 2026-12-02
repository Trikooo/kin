#include "kin/keymap_engine.h"

#include <algorithm>
#include <cctype>

namespace kin {

namespace {

int FuzzyScore(std::string_view query, std::string_view target) {
  if (query.empty()) return 1;
  size_t qi = 0;
  int score = 0;
  int streak = 0;
  for (size_t ti = 0; ti < target.size() && qi < query.size(); ++ti) {
    char qc = static_cast<char>(std::tolower(static_cast<unsigned char>(query[qi])));
    char tc = static_cast<char>(std::tolower(static_cast<unsigned char>(target[ti])));
    if (qc == tc) {
      ++qi;
      ++streak;
      score += 10 + streak * 5;
      if (ti == 0 || target[ti - 1] == ' ' || target[ti - 1] == '.' || target[ti - 1] == '-') {
        score += 15;
      }
    } else {
      streak = 0;
    }
  }
  return qi == query.size() ? score : 0;
}

bool IsPrefix(const std::vector<KeyStroke>& prefix, const std::vector<KeyStroke>& full) {
  if (prefix.size() > full.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (!(prefix[i] == full[i])) return false;
  }
  return true;
}

}  // namespace

KeymapEngine::KeymapEngine(PlatformOS os) : os_(os) {
  RegisterBuiltInCommands();
}

void KeymapEngine::RegisterCommand(CommandDef def) {
  auto it = std::find_if(commands_.begin(), commands_.end(),
                         [&](const CommandDef& c) { return c.id == def.id; });
  if (it != commands_.end()) {
    *it = std::move(def);
  } else {
    commands_.push_back(std::move(def));
  }
}

void KeymapEngine::RegisterBuiltInCommands() {
  const CommandDef kBuiltIns[] = {
      {"tabs.openList", "Open Tab List", "Tabs", "Summon centered tab list overlay"},
      {"tabs.list.focusSearch", "Search Tab List", "Tabs", "Focus inline search filter inside tab list"},
      {"tabs.toggleLayout", "Toggle Tab Layout", "Tabs", "Switch between vertical and horizontal tab view"},
      {"tabs.nextMRU", "Next Tab (MRU)", "Tabs", "Switch to most recently used next tab"},
      {"tabs.prevMRU", "Previous Tab (MRU)", "Tabs", "Switch to previous tab in MRU history"},
      {"tabs.closeCurrent", "Close Current Tab", "Tabs", "Close the active tab"},
      {"tabs.list.closeSelected", "Close Highlighted Tab", "Tabs", "Close the highlighted tab inside tab switcher"},
      {"tabs.list.toggleEssential", "Toggle Essential Tab", "Tabs", "Promote or demote highlighted tab to Essentials"},
      {"tabs.list.toggleGroup", "Group / Ungroup Tab", "Tabs", "Add or remove highlighted tab in a Tab Group"},
      {"tabs.new", "New Tab", "Tabs", "Open a new blank/start tab in active Space"},
      {"hints.follow", "Follow Link Hints", "Navigation", "Show home-row link hints to click any element"},
      {"hints.followNewTab", "Open Link Hint in New Tab", "Navigation", "Show link hints to open a link in a new tab"},
      {"nav.yankUrl", "Copy Current URL", "Navigation", "Yank active page URL to clipboard"},
      {"hud.toggleUrlBar", "Toggle Top Full URL Pill", "Navigation", "Show or hide the complete current page URL at top"},
      {"origin.inspect", "Inspect Origin & Security", "Privacy", "Show verified domain, TLS status, and adblock stats"},
      {"palette.open", "Open Command & Search Bar (New Tab)", "Palette", "Open command bar to search or open a new tab"},
      {"palette.editUrl", "Edit Current Page URL", "Palette", "Open command bar with current URL selected to edit in place"},
      {"spaces.openSwitcher", "Cycle Next Space", "Spaces", "Cycle to the next workspace / tab space"},
      {"spaces.switch", "Switch Space by Index", "Spaces", "Jump directly to a numbered Space"},
      {"nav.back", "Navigate Back", "Navigation", "Go back in tab history"},
      {"nav.forward", "Navigate Forward", "Navigation", "Go forward in tab history"},
      {"nav.reload", "Reload Page", "Navigation", "Reload current page"},
      {"page.scrollDown", "Scroll Down", "Page", "Physics smooth scroll downward"},
      {"page.scrollUp", "Scroll Up", "Page", "Physics smooth scroll upward"},
      {"page.halfPageDown", "Half-Page Down", "Page", "Critically damped spring half-page down"},
      {"page.halfPageUp", "Half-Page Up", "Page", "Critically damped spring half-page up"},
      {"page.scrollTop", "Scroll to Top", "Page", "Critically damped spring to top of page"},
      {"page.scrollBottom", "Scroll to Bottom", "Page", "Critically damped spring to bottom of page"},
      {"overlay.selectNext", "Overlay: Next Item", "Overlay", "Move overlay selection down"},
      {"overlay.selectPrev", "Overlay: Previous Item", "Overlay", "Move overlay selection up"},
      {"overlay.confirm", "Overlay: Confirm", "Overlay", "Execute or open selected overlay item"},
      {"overlay.dismiss", "Overlay: Dismiss", "Overlay", "Exit search or close active overlay"},
      {"mode.enterInputFocusFirst", "Insert Mode (Focus First Input)", "Mode", "Enter Input mode and focus the first visible text input"},
      {"mode.enterInput", "Insert Mode (No Focus)", "Mode", "Enter Input mode without changing page focus"},
      {"mode.exitInput", "Exit Input Mode", "Mode", "Blur page input and return to Normal mode"},
      {"mode.togglePassthrough", "Toggle Passthrough Mode", "Mode", "Send all keys (including Esc) directly to web app"},
      {"keybinds.open", "Search Keybindings", "Config", "Open searchable keybindings overlay"},
      {"settings.open", "Open Settings", "Config", "Configure Kin theme, tab switcher, ad blocker, and search engine"},
      {"history.open", "Open Browsing History", "Navigation", "Search and revisit browsing history"},
      {"downloads.open", "Open Downloads", "Navigation", "View and manage downloaded files"},
      {"onboarding.open", "Import & Onboarding Wizard", "Config", "Import history, bookmarks, cookies, and extensions from other browsers"},
      {"adblock.toggleSite", "Toggle Ad Blocker on Site", "Privacy", "Enable or disable built-in ad blocker for current domain"},
  };
  for (const auto& c : kBuiltIns) RegisterCommand(c);
}

LoadReport KeymapEngine::LoadJsonc(std::string_view jsonc, bool is_user_layer) {
  LoadReport report;
  auto parsed = ParseJsonc(jsonc);
  if (!parsed.ok()) {
    report.ok = false;
    report.error = parsed.error;
    report.error_line = parsed.line;
    report.error_column = parsed.column;
    return report;
  }
  if (!parsed.value->IsObject()) {
    report.ok = false;
    report.error = "Root JSON value must be an object";
    return report;
  }

  KeymapOptions next_opts = options_;
  if (const auto* opts = parsed.value->Get("options"); opts && opts->IsObject()) {
    if (const auto* v = opts->Get("chordTimeoutMs"); v && v->IsNumber()) {
      next_opts.chord_timeout_ms = static_cast<uint64_t>(std::max<int64_t>(50, v->AsInt()));
    }
    if (const auto* v = opts->Get("layoutMode"); v && v->IsString()) {
      next_opts.layout_mode = v->AsString();
    }
    if (const auto* v = opts->Get("autoInputOnFocus"); v && v->IsBool()) {
      next_opts.mode_options.auto_input_on_focus = v->AsBool();
    }
    if (const auto* v = opts->Get("ignoreAutofocusOnLoad"); v && v->IsBool()) {
      next_opts.mode_options.ignore_autofocus_on_load = v->AsBool();
    }
  }

  std::vector<KeyBinding> loaded;
  if (const auto* bindings = parsed.value->Get("bindings"); bindings && bindings->IsArray()) {
    for (size_t idx = 0; idx < bindings->AsArray().size(); ++idx) {
      const auto& item = bindings->AsArray()[idx];
      if (!item.IsObject()) {
        report.warnings.push_back("Skipping non-object binding at index " + std::to_string(idx));
        continue;
      }
      const auto* key_val = item.Get("key");
      const auto* cmd_val = item.Get("command");
      if (!key_val || !key_val->IsString() || !cmd_val || !cmd_val->IsString()) {
        report.warnings.push_back("Skipping binding missing 'key' or 'command' at index " + std::to_string(idx));
        continue;
      }

      auto chord = ParseKeyChord(key_val->AsString(), os_);
      if (!chord.has_value()) {
        report.warnings.push_back("Invalid key syntax '" + key_val->AsString() + "'");
        continue;
      }

      KeyBinding b;
      b.chord = std::move(*chord);
      b.is_user = is_user_layer;
      std::string cmd = cmd_val->AsString();
      if (!cmd.empty() && cmd[0] == '-') {
        b.is_unbind = true;
        b.command = cmd.substr(1);
      } else {
        b.command = std::move(cmd);
      }

      if (const auto* when_val = item.Get("when"); when_val && when_val->IsString()) {
        b.when_raw = when_val->AsString();
        auto when_res = WhenExpr::Parse(b.when_raw);
        if (!when_res.ok()) {
          report.warnings.push_back("Invalid 'when' clause '" + b.when_raw + "': " + when_res.error);
          continue;
        }
        b.when_expr = std::move(when_res.expr);
      }
      if (const auto* args_val = item.Get("args")) {
        b.args = *args_val;
      }
      loaded.push_back(std::move(b));
    }
  }

  options_ = next_opts;
  if (is_user_layer) {
    user_bindings_ = std::move(loaded);
  } else {
    default_bindings_ = std::move(loaded);
  }
  RebuildActiveBindings(report.warnings);
  return report;
}

void KeymapEngine::RebuildActiveBindings(std::vector<std::string>& warnings) {
  active_bindings_.clear();
  // Copy defaults first
  for (const auto& b : default_bindings_) {
    if (!b.is_unbind) {
      KeyBinding copy;
      copy.chord = b.chord;
      copy.command = b.command;
      copy.when_raw = b.when_raw;
      copy.args = b.args;
      copy.is_user = false;
      if (!copy.when_raw.empty()) {
        copy.when_expr = WhenExpr::Parse(copy.when_raw).expr;
      }
      active_bindings_.push_back(std::move(copy));
    }
  }

  // Apply user layer (supports -command unbinding and overrides)
  for (const auto& ub : user_bindings_) {
    if (ub.is_unbind) {
      active_bindings_.erase(
          std::remove_if(active_bindings_.begin(), active_bindings_.end(),
                         [&](const KeyBinding& cur) {
                           return cur.command == ub.command &&
                                  (ub.chord.empty() || cur.chord == ub.chord) &&
                                  (ub.when_raw.empty() || cur.when_raw == ub.when_raw);
                         }),
          active_bindings_.end());
    } else {
      KeyBinding copy;
      copy.chord = ub.chord;
      copy.command = ub.command;
      copy.when_raw = ub.when_raw;
      copy.args = ub.args;
      copy.is_user = true;
      if (!copy.when_raw.empty()) {
        copy.when_expr = WhenExpr::Parse(copy.when_raw).expr;
      }
      active_bindings_.push_back(std::move(copy));
    }
  }

  // Detect prefix-shadowing conflicts (e.g. `t` and `t y` in same when-clause)
  for (size_t i = 0; i < active_bindings_.size(); ++i) {
    for (size_t j = 0; j < active_bindings_.size(); ++j) {
      if (i == j) continue;
      const auto& a = active_bindings_[i];
      const auto& b = active_bindings_[j];
      if (a.chord.strokes.size() < b.chord.strokes.size() &&
          IsPrefix(a.chord.strokes, b.chord.strokes) &&
          a.when_raw == b.when_raw) {
        warnings.push_back("Prefix shadow: '" + FormatKeyChord(a.chord) + "' (" + a.command +
                           ") is shadowed by chord '" + FormatKeyChord(b.chord) + "' (" + b.command +
                           ") and will wait chordTimeoutMs");
      }
    }
  }
}

void KeymapEngine::ClearPendingChord() {
  pending_strokes_.clear();
  pending_since_ms_ = 0;
  pending_exact_fallback_.reset();
}

std::optional<DispatchResult> KeymapEngine::PollChordTimeout(uint64_t now_ms) {
  if (pending_strokes_.empty()) return std::nullopt;
  if (now_ms >= pending_since_ms_ && (now_ms - pending_since_ms_) >= options_.chord_timeout_ms) {
    auto fallback = std::move(pending_exact_fallback_);
    ClearPendingChord();
    return fallback;
  }
  return std::nullopt;
}

DispatchResult KeymapEngine::HandleEvent(const KeyEvent& ev,
                                         ModeController& mode,
                                         const EvalContext& base_ctx) {
  // 1. Never interfere with OS IME composition
  if (ev.is_composing) {
    return {DispatchAction::kForwardToPage, {}, {}, {}};
  }

  // 2. Suppress orphan kChar / kKeyUp for a kRawKeyDown we already consumed
  if (ev.type != KeyEventType::kRawKeyDown) {
    if (mode.ShouldSuppressFollowup(ev)) {
      return {DispatchAction::kConsume, {}, {}, {}};
    }
    if (mode.overlay() != OverlayKind::kNone && mode.overlay_search()) {
      return {DispatchAction::kRouteToOverlayInput, {}, {}, {}};
    }
    if (mode.mode() == InputMode::kNormal && mode.options().swallow_unbound_in_normal) {
      return {DispatchAction::kConsume, {}, {}, {}};
    }
    return {DispatchAction::kForwardToPage, {}, {}, {}};
  }

  // Expire stale chord if timeout elapsed before this press
  if (!pending_strokes_.empty() && ev.timestamp_ms >= pending_since_ms_ &&
      (ev.timestamp_ms - pending_since_ms_) >= options_.chord_timeout_ms) {
    ClearPendingChord();
  }

  // Build effective context
  EvalContext ctx = base_ctx;
  mode.FillContext(ctx);
  ctx.SetString("os", std::string(PlatformOSName(os_)));

  // Candidate sequence = pending_strokes_ + current stroke
  std::vector<KeyStroke> candidate = pending_strokes_;
  candidate.push_back(ev.stroke);

  // Evaluate from last to first so later / user bindings take precedence
  const KeyBinding* best_exact = nullptr;
  bool has_longer_prefix = false;

  for (auto it = active_bindings_.rbegin(); it != active_bindings_.rend(); ++it) {
    const KeyBinding& b = *it;
    if (b.when_expr.has_value() && !b.when_expr->Evaluate(ctx)) continue;

    if (b.chord.strokes == candidate) {
      if (!best_exact) best_exact = &b;
    } else if (b.chord.strokes.size() > candidate.size() &&
               IsPrefix(candidate, b.chord.strokes)) {
      has_longer_prefix = true;
    }
  }

  if (best_exact && !has_longer_prefix) {
    ClearPendingChord();
    mode.MarkPhysicalKeyConsumed(ev.physical_code);
    return {DispatchAction::kExecuteCommand, best_exact->command, best_exact->args, {}};
  }

  if (has_longer_prefix) {
    pending_strokes_ = std::move(candidate);
    pending_since_ms_ = ev.timestamp_ms;
    if (best_exact) {
      pending_exact_fallback_ =
          DispatchResult{DispatchAction::kExecuteCommand, best_exact->command, best_exact->args, {}};
    } else {
      pending_exact_fallback_.reset();
    }
    mode.MarkPhysicalKeyConsumed(ev.physical_code);
    KeyChord pending_chord{pending_strokes_};
    return {DispatchAction::kPendingChord, {}, {}, FormatKeyChord(pending_chord)};
  }

  // No match with pending prefix: reset chord and retry as fresh single stroke if needed
  if (!pending_strokes_.empty()) {
    ClearPendingChord();
    return HandleEvent(ev, mode, base_ctx);
  }

  // No binding matched
  if (mode.overlay() != OverlayKind::kNone) {
    if (mode.overlay_search()) {
      return {DispatchAction::kRouteToOverlayInput, {}, {}, {}};
    }
    mode.MarkPhysicalKeyConsumed(ev.physical_code);
    return {DispatchAction::kConsume, {}, {}, {}};
  }

  if (mode.mode() == InputMode::kNormal && mode.options().swallow_unbound_in_normal) {
    mode.MarkPhysicalKeyConsumed(ev.physical_code);
    return {DispatchAction::kConsume, {}, {}, {}};
  }

  return {DispatchAction::kForwardToPage, {}, {}, {}};
}

std::vector<std::string> KeymapEngine::GetShortcutsForCommand(std::string_view command_id) const {
  std::vector<std::string> out;
  for (const auto& b : active_bindings_) {
    if (b.command == command_id) {
      std::string formatted = FormatKeyChord(b.chord);
      if (std::find(out.begin(), out.end(), formatted) == out.end()) {
        out.push_back(std::move(formatted));
      }
    }
  }
  return out;
}

std::vector<CommandSearchHit> KeymapEngine::SearchCommands(std::string_view query) const {
  std::vector<CommandSearchHit> hits;
  for (const auto& cmd : commands_) {
    auto shortcuts = GetShortcutsForCommand(cmd.id);
    int best = std::max({FuzzyScore(query, cmd.id),
                         FuzzyScore(query, cmd.title),
                         FuzzyScore(query, cmd.category)});
    for (const auto& sc : shortcuts) {
      best = std::max(best, FuzzyScore(query, sc));
    }
    if (best > 0) {
      hits.push_back({cmd, std::move(shortcuts), best});
    }
  }
  std::sort(hits.begin(), hits.end(), [](const CommandSearchHit& a, const CommandSearchHit& b) {
    if (a.score != b.score) return a.score > b.score;
    return a.command.title < b.command.title;
  });
  return hits;
}

std::string KeymapEngine::ExportUserLayerJson() const {
  JsonValue::Object root;
  root["version"] = 1;

  JsonValue::Object opts;
  opts["chordTimeoutMs"] = static_cast<int64_t>(options_.chord_timeout_ms);
  opts["layoutMode"] = options_.layout_mode;
  opts["autoInputOnFocus"] = options_.mode_options.auto_input_on_focus;
  opts["ignoreAutofocusOnLoad"] = options_.mode_options.ignore_autofocus_on_load;
  root["options"] = std::move(opts);

  JsonValue::Array arr;
  for (const auto& b : user_bindings_) {
    JsonValue::Object entry;
    entry["key"] = FormatKeyChord(b.chord);
    entry["command"] = b.is_unbind ? ("-" + b.command) : b.command;
    if (!b.when_raw.empty()) entry["when"] = b.when_raw;
    if (!b.args.IsNull()) entry["args"] = b.args;
    arr.push_back(std::move(entry));
  }
  root["bindings"] = std::move(arr);
  return JsonValue(std::move(root)).Dump(2);
}

}  // namespace kin
