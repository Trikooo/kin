#include "kin/mode_controller.h"

namespace kin {

std::string_view InputModeName(InputMode mode) {
  switch (mode) {
    case InputMode::kNormal:      return "normal";
    case InputMode::kInput:       return "input";
    case InputMode::kPassthrough: return "passthrough";
  }
  return "normal";
}

std::string_view OverlayKindName(OverlayKind overlay) {
  switch (overlay) {
    case OverlayKind::kNone:           return "none";
    case OverlayKind::kTabList:        return "tab_list";
    case OverlayKind::kCommandPalette: return "command_palette";
    case OverlayKind::kSpaceSwitcher:  return "space_switcher";
    case OverlayKind::kKeybinds:       return "keybinds";
    case OverlayKind::kSettings:       return "settings";
    case OverlayKind::kHistory:        return "history";
    case OverlayKind::kDownloads:      return "downloads";
    case OverlayKind::kOnboarding:     return "onboarding";
  }
  return "none";
}

ModeController::ModeController(ModeOptions options) : options_(options) {}

void ModeController::EnterInput(bool manual) {
  mode_ = InputMode::kInput;
  if (manual) manual_input_pin_ = true;
}

void ModeController::ExitInput() {
  mode_ = InputMode::kNormal;
  manual_input_pin_ = false;
}

void ModeController::TogglePassthrough() {
  if (mode_ == InputMode::kPassthrough) {
    mode_ = InputMode::kNormal;
  } else {
    mode_ = InputMode::kPassthrough;
    manual_input_pin_ = false;
  }
}

void ModeController::OpenOverlay(OverlayKind kind, bool focus_search) {
  overlay_ = kind;
  overlay_search_ = (kind == OverlayKind::kCommandPalette || kind == OverlayKind::kKeybinds ||
                     kind == OverlayKind::kHistory)
                        ? true
                        : focus_search;
}

void ModeController::SetOverlaySearch(bool active) {
  if (overlay_ != OverlayKind::kNone) {
    overlay_search_ = active;
  }
}

void ModeController::DismissOverlay() {
  if (overlay_ == OverlayKind::kTabList && overlay_search_) {
    // First Esc in tab_list search exits search back to tab list navigation
    overlay_search_ = false;
    return;
  }
  overlay_ = OverlayKind::kNone;
  overlay_search_ = false;
}

void ModeController::OnNavigationCommitted(uint64_t timestamp_ms) {
  last_nav_commit_ms_ = timestamp_ms;
  manual_input_pin_ = false;
  if (mode_ == InputMode::kInput) {
    mode_ = InputMode::kNormal;
  }
}

void ModeController::OnUserPointerGesture(uint64_t timestamp_ms) {
  last_user_gesture_ms_ = timestamp_ms;
}

void ModeController::OnTextInputFocusChanged(bool has_text_input_focus, uint64_t timestamp_ms) {
  has_text_input_focus_ = has_text_input_focus;

  if (mode_ == InputMode::kPassthrough) return;
  if (!options_.auto_input_on_focus) return;

  if (has_text_input_focus) {
    if (options_.ignore_autofocus_on_load && last_nav_commit_ms_ > 0) {
      bool within_guard = timestamp_ms >= last_nav_commit_ms_ &&
                          (timestamp_ms - last_nav_commit_ms_) <= options_.autofocus_guard_ms;
      bool user_interacted_since_nav = last_user_gesture_ms_ >= last_nav_commit_ms_;
      if (within_guard && !user_interacted_since_nav) {
        return;  // Ignore unsolicited page-load autofocus
      }
    }
    mode_ = InputMode::kInput;
  } else {
    if (mode_ == InputMode::kInput && !manual_input_pin_) {
      mode_ = InputMode::kNormal;
    }
  }
}

void ModeController::MarkPhysicalKeyConsumed(const std::string& physical_code) {
  if (!physical_code.empty()) {
    consumed_physical_keys_.insert(physical_code);
  }
}

bool ModeController::ShouldSuppressFollowup(const KeyEvent& ev) {
  if (ev.physical_code.empty()) return false;
  if (ev.type == KeyEventType::kChar) {
    return consumed_physical_keys_.count(ev.physical_code) > 0;
  }
  if (ev.type == KeyEventType::kKeyUp) {
    return consumed_physical_keys_.erase(ev.physical_code) > 0;
  }
  return false;
}

void ModeController::FillContext(EvalContext& ctx) const {
  ctx.SetString("mode", std::string(InputModeName(mode_)));
  ctx.SetString("overlay", std::string(OverlayKindName(overlay_)));
  ctx.SetBool("overlaySearch", overlay_search_);
  ctx.SetBool("hasInputFocus", has_text_input_focus_);
}

}  // namespace kin
