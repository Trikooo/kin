#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kin {

enum class PlatformOS {
  kLinux,
  kMac,
  kWindows,
};

PlatformOS CurrentPlatformOS();
std::string_view PlatformOSName(PlatformOS os);

enum class KeyEventType {
  kRawKeyDown,
  kChar,
  kKeyUp,
};

enum Modifier : uint8_t {
  kModNone  = 0,
  kModCtrl  = 1 << 0,
  kModAlt   = 1 << 1,
  kModShift = 1 << 2,
  kModMeta  = 1 << 3,
};

struct KeyStroke {
  uint8_t modifiers = kModNone;
  std::string key;  // Canonical lowercase key name (e.g., "b", "tab", "escape", "space")

  bool operator==(const KeyStroke& other) const = default;
};

struct KeyChord {
  std::vector<KeyStroke> strokes;

  bool empty() const { return strokes.empty(); }
  bool operator==(const KeyChord& other) const = default;
};

struct KeyEvent {
  KeyEventType type = KeyEventType::kRawKeyDown;
  KeyStroke stroke;
  std::string physical_code;  // Physical key identifier (e.g., "KeyB", "Escape")
  std::string text;           // Printable text for kChar events
  bool is_composing = false;  // True while IME composition is active
  bool is_repeat = false;
  uint64_t timestamp_ms = 0;
};

// Parses a single stroke such as "ctrl+shift+tab", "H" (-> shift+h), "mod+t", "esc".
std::optional<KeyStroke> ParseKeyStroke(std::string_view input,
                                        PlatformOS os = CurrentPlatformOS());

// Parses a space-separated key chord such as "g g", "space y", "ctrl+k ctrl+s".
std::optional<KeyChord> ParseKeyChord(std::string_view input,
                                      PlatformOS os = CurrentPlatformOS());

std::string FormatKeyStroke(const KeyStroke& stroke);
std::string FormatKeyChord(const KeyChord& chord);

}  // namespace kin
