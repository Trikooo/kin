#include "kin/key_event.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace kin {

namespace {

std::string ToLowerAscii(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (unsigned char c : sv) {
    out.push_back(static_cast<char>(std::tolower(c)));
  }
  return out;
}

std::string CanonicalKeyName(std::string_view raw, uint8_t& mods) {
  // Single uppercase ASCII letter implies Shift + lowercase letter (e.g. "H" -> shift+h)
  if (raw.size() == 1 && std::isupper(static_cast<unsigned char>(raw[0]))) {
    mods |= kModShift;
    return std::string(1, static_cast<char>(std::tolower(static_cast<unsigned char>(raw[0]))));
  }

  std::string lower = ToLowerAscii(raw);
  if (lower == "esc") return "escape";
  if (lower == "spc" || lower == "spacebar") return "space";
  if (lower == "ret" || lower == "return" || lower == "cr") return "enter";
  if (lower == "bs") return "backspace";
  if (lower == "del") return "delete";
  if (lower == "pgup") return "pageup";
  if (lower == "pgdn" || lower == "pgdown") return "pagedown";
  if (lower == "arrowup") return "up";
  if (lower == "arrowdown") return "down";
  if (lower == "arrowleft") return "left";
  if (lower == "arrowright") return "right";
  if (lower == "plus") return "+";
  return lower;
}

}  // namespace

PlatformOS CurrentPlatformOS() {
#if defined(__APPLE__)
  return PlatformOS::kMac;
#elif defined(_WIN32)
  return PlatformOS::kWindows;
#else
  return PlatformOS::kLinux;
#endif
}

std::string_view PlatformOSName(PlatformOS os) {
  switch (os) {
    case PlatformOS::kLinux:   return "linux";
    case PlatformOS::kMac:     return "mac";
    case PlatformOS::kWindows: return "win";
  }
  return "linux";
}

std::optional<KeyStroke> ParseKeyStroke(std::string_view input, PlatformOS os) {
  if (input.empty()) return std::nullopt;

  // Handle literal "+" key alone or trailing "+" (e.g. "ctrl++")
  std::vector<std::string_view> parts;
  size_t pos = 0;
  while (pos <= input.size()) {
    size_t plus = input.find('+', pos);
    if (plus == std::string_view::npos) {
      parts.push_back(input.substr(pos));
      break;
    }
    if (plus == pos && pos + 1 == input.size()) {
      parts.push_back("+");
      break;
    }
    if (plus == pos) {
      // Leading '+' or '++': treat '+' as the key token if at end
      parts.push_back("+");
      pos = plus + 1;
      continue;
    }
    parts.push_back(input.substr(pos, plus - pos));
    pos = plus + 1;
    if (pos == input.size()) {
      parts.push_back("+");
      break;
    }
  }

  if (parts.empty()) return std::nullopt;

  uint8_t mods = kModNone;
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    std::string m = ToLowerAscii(parts[i]);
    if (m == "ctrl" || m == "control") {
      mods |= kModCtrl;
    } else if (m == "alt" || m == "opt" || m == "option") {
      mods |= kModAlt;
    } else if (m == "shift") {
      mods |= kModShift;
    } else if (m == "meta" || m == "cmd" || m == "command" || m == "super" || m == "win") {
      mods |= kModMeta;
    } else if (m == "mod") {
      mods |= (os == PlatformOS::kMac) ? kModMeta : kModCtrl;
    } else {
      return std::nullopt;
    }
  }

  std::string_view raw_key = parts.back();
  if (raw_key.empty()) return std::nullopt;

  KeyStroke stroke;
  stroke.key = CanonicalKeyName(raw_key, mods);
  stroke.modifiers = mods;
  if (stroke.key.empty()) return std::nullopt;
  return stroke;
}

std::optional<KeyChord> ParseKeyChord(std::string_view input, PlatformOS os) {
  KeyChord chord;
  size_t i = 0;
  while (i < input.size()) {
    while (i < input.size() && std::isspace(static_cast<unsigned char>(input[i]))) {
      ++i;
    }
    if (i >= input.size()) break;
    size_t start = i;
    while (i < input.size() && !std::isspace(static_cast<unsigned char>(input[i]))) {
      ++i;
    }
    auto stroke = ParseKeyStroke(input.substr(start, i - start), os);
    if (!stroke.has_value()) return std::nullopt;
    chord.strokes.push_back(std::move(*stroke));
  }
  if (chord.empty()) return std::nullopt;
  return chord;
}

std::string FormatKeyStroke(const KeyStroke& stroke) {
  std::string out;
  if (stroke.modifiers & kModCtrl)  out += "ctrl+";
  if (stroke.modifiers & kModAlt)   out += "alt+";
  if (stroke.modifiers & kModShift) out += "shift+";
  if (stroke.modifiers & kModMeta)  out += "meta+";
  out += stroke.key;
  return out;
}

std::string FormatKeyChord(const KeyChord& chord) {
  std::string out;
  for (size_t i = 0; i < chord.strokes.size(); ++i) {
    if (i > 0) out.push_back(' ');
    out += FormatKeyStroke(chord.strokes[i]);
  }
  return out;
}

}  // namespace kin
