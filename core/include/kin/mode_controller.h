#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>

#include "kin/key_event.h"
#include "kin/when_expr.h"

namespace kin {

enum class InputMode {
  kNormal,
  kInput,
  kPassthrough,
};

enum class OverlayKind {
  kNone,
  kTabList,
  kCommandPalette,
  kSpaceSwitcher,
  kKeybinds,
  kSettings,
  kHistory,
  kDownloads,
  kOnboarding,
};

struct ModeOptions {
  bool auto_input_on_focus = true;
  bool ignore_autofocus_on_load = true;
  uint64_t autofocus_guard_ms = 600;
  bool swallow_unbound_in_normal = true;
};

std::string_view InputModeName(InputMode mode);
std::string_view OverlayKindName(OverlayKind overlay);

class ModeController {
 public:
  explicit ModeController(ModeOptions options = {});

  InputMode mode() const { return mode_; }
  OverlayKind overlay() const { return overlay_; }
  bool overlay_search() const { return overlay_search_; }
  const ModeOptions& options() const { return options_; }
  void SetOptions(ModeOptions options) { options_ = options; }

  // Explicit mode transitions
  void EnterInput(bool manual = true);
  void ExitInput();
  void TogglePassthrough();

  // Overlay transitions
  void OpenOverlay(OverlayKind kind, bool focus_search = false);
  void SetOverlaySearch(bool active);
  void DismissOverlay();

  // Signals from Chromium's RenderWidgetHost / Navigation / Input
  void OnNavigationCommitted(uint64_t timestamp_ms);
  void OnUserPointerGesture(uint64_t timestamp_ms);
  void OnTextInputFocusChanged(bool has_text_input_focus, uint64_t timestamp_ms);

  // Orphan kChar / kKeyUp suppression when kRawKeyDown was consumed by Kin
  void MarkPhysicalKeyConsumed(const std::string& physical_code);
  bool ShouldSuppressFollowup(const KeyEvent& ev);

  // Populates `mode`, `overlay`, `overlaySearch`, `hasInputFocus` into context
  void FillContext(EvalContext& ctx) const;

 private:
  ModeOptions options_;
  InputMode mode_ = InputMode::kNormal;
  OverlayKind overlay_ = OverlayKind::kNone;
  bool overlay_search_ = false;
  bool manual_input_pin_ = false;
  bool has_text_input_focus_ = false;

  uint64_t last_nav_commit_ms_ = 0;
  uint64_t last_user_gesture_ms_ = 0;
  std::unordered_set<std::string> consumed_physical_keys_;
};

}  // namespace kin
