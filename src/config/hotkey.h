#pragma once
// Hotkey model: one non-modifier virtual key plus optional CTRL/SHIFT/ALT modifiers.
// Text form (used by the .cfg and the UI): "ALT+R", "CTRL+SHIFT+R", "F10", "SHIFT+F7".

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rr {

struct Hotkey {
    std::uint8_t vk = 0; // Windows virtual-key code of the main key
    bool ctrl = false;
    bool shift = false;
    bool alt = false;

    bool Valid() const { return vk != 0; }
    bool operator==(const Hotkey&) const = default;
};

// Parses case-insensitively; tokens separated by '+', spaces ignored. Returns nullopt when the text has
// no main key, an unknown key name, a duplicated main key, or only modifiers.
std::optional<Hotkey> ParseHotkey(std::string_view text);
std::string FormatHotkey(const Hotkey& hotkey);

// Name <-> virtual key mapping for the keys a hotkey may use (letters, digits, F1-F24, numpad, navigation...).
std::string VirtualKeyName(std::uint8_t vk);
std::optional<std::uint8_t> VirtualKeyFromName(std::string_view name);
bool IsModifierVirtualKey(std::uint8_t vk);

// Returns true when `pressedVk` together with the given modifier states equals the hotkey exactly
// (extra modifiers held means no match, so CTRL+ALT+R does not trigger ALT+R).
bool HotkeyMatches(const Hotkey& hotkey, std::uint8_t pressedVk, bool ctrl, bool shift, bool alt);

} // namespace rr
