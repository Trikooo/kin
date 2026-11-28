#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kin/jsonc.h"
#include "kin/key_event.h"
#include "kin/mode_controller.h"
#include "kin/when_expr.h"

namespace kin {

struct CommandDef {
  std::string id;
  std::string title;
  std::string category;
  std::string description;
};

struct KeyBinding {
  KeyChord chord;
  std::string command;
  std::string when_raw;
  std::optional<WhenExpr> when_expr;
  JsonValue args;
  bool is_unbind = false;
  bool is_user = false;
};

struct KeymapOptions {
  uint64_t chord_timeout_ms = 600;
  std::string layout_mode = "logical";
  ModeOptions mode_options;
};

struct LoadReport {
  bool ok = true;
  std::string error;
  size_t error_line = 0;
  size_t error_column = 0;
  std::vector<std::string> warnings;
};

enum class DispatchAction {
  kExecuteCommand,
  kPendingChord,
  kConsume,
  kForwardToPage,
  kRouteToOverlayInput,
};

struct DispatchResult {
  DispatchAction action = DispatchAction::kForwardToPage;
  std::string command;
  JsonValue args;
  std::string pending_chord;
};

struct CommandSearchHit {
  CommandDef command;
  std::vector<std::string> shortcuts;
  int score = 0;
};

class KeymapEngine {
 public:
  explicit KeymapEngine(PlatformOS os = CurrentPlatformOS());

  void RegisterCommand(CommandDef def);
  void RegisterBuiltInCommands();

  // Loads bindings + options from JSONC. User layer overrides/unbinds defaults.
  LoadReport LoadJsonc(std::string_view jsonc, bool is_user_layer);

  // Processes an incoming KeyEvent through the Pre-Blink pipeline.
  DispatchResult HandleEvent(const KeyEvent& ev,
                             ModeController& mode,
                             const EvalContext& base_ctx);

  // Checks whether a buffered chord has timed out and flushes an exact prefix match if any.
  std::optional<DispatchResult> PollChordTimeout(uint64_t now_ms);

  void ClearPendingChord();
  bool HasPendingChord() const { return !pending_strokes_.empty(); }

  const KeymapOptions& options() const { return options_; }
  const std::vector<KeyBinding>& active_bindings() const { return active_bindings_; }

  // Search commands and shortcuts (for `t` command palette and keybinding viewer).
  std::vector<CommandSearchHit> SearchCommands(std::string_view query) const;

  // Returns effective formatted shortcut strings for a command id.
  std::vector<std::string> GetShortcutsForCommand(std::string_view command_id) const;

  // Exports user-layer bindings as JSONC-compatible JSON string for saving/syncing.
  std::string ExportUserLayerJson() const;

 private:
  void RebuildActiveBindings(std::vector<std::string>& warnings);

  PlatformOS os_;
  KeymapOptions options_;
  std::vector<CommandDef> commands_;
  std::vector<KeyBinding> default_bindings_;
  std::vector<KeyBinding> user_bindings_;
  std::vector<KeyBinding> active_bindings_;

  // Active chord buffer
  std::vector<KeyStroke> pending_strokes_;
  uint64_t pending_since_ms_ = 0;
  std::optional<DispatchResult> pending_exact_fallback_;
};

}  // namespace kin
