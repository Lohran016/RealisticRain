#include "config/hotkey.h"

#include <cctype>
#include <cstdio>
#include <string>

namespace rr {
namespace {

struct KeyName {
    std::uint8_t vk;
    const char* name;
};

// Virtual-key values from WinUser.h, spelled out so this file stays free of <windows.h> and unit-testable.
constexpr KeyName kNamedKeys[] = {
    {0x08, "BACKSPACE"}, {0x09, "TAB"}, {0x0D, "ENTER"}, {0x13, "PAUSE"}, {0x14, "CAPSLOCK"}, {0x1B, "ESC"},
    {0x20, "SPACE"}, {0x21, "PAGEUP"}, {0x22, "PAGEDOWN"}, {0x23, "END"}, {0x24, "HOME"}, {0x25, "LEFT"},
    {0x26, "UP"}, {0x27, "RIGHT"}, {0x28, "DOWN"}, {0x2C, "PRINTSCREEN"}, {0x2D, "INSERT"}, {0x2E, "DELETE"},
    {0x60, "NUMPAD0"}, {0x61, "NUMPAD1"}, {0x62, "NUMPAD2"}, {0x63, "NUMPAD3"}, {0x64, "NUMPAD4"},
    {0x65, "NUMPAD5"}, {0x66, "NUMPAD6"}, {0x67, "NUMPAD7"}, {0x68, "NUMPAD8"}, {0x69, "NUMPAD9"},
    {0x6A, "MULTIPLY"}, {0x6B, "ADD"}, {0x6D, "SUBTRACT"}, {0x6E, "DECIMAL"}, {0x6F, "DIVIDE"},
    {0x90, "NUMLOCK"}, {0x91, "SCROLLLOCK"},
    {0xBA, "OEM1"}, {0xBB, "PLUS"}, {0xBC, "COMMA"}, {0xBD, "MINUS"}, {0xBE, "PERIOD"}, {0xBF, "OEM2"},
    {0xC0, "OEM3"}, {0xC1, "ABNT_C1"}, {0xC2, "ABNT_C2"}, {0xDB, "OEM4"}, {0xDC, "OEM5"}, {0xDD, "OEM6"},
    {0xDE, "OEM7"}, {0xE2, "OEM102"},
};

constexpr KeyName kAliases[] = {
    {0x0D, "RETURN"}, {0x1B, "ESCAPE"}, {0x2E, "DEL"}, {0x2D, "INS"}, {0x21, "PGUP"}, {0x22, "PGDN"},
    {0x14, "CAPS"}, {0x2C, "PRTSC"}, {0x13, "BREAK"},
};

std::string Upper(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c))) out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return out;
}

} // namespace

bool IsModifierVirtualKey(std::uint8_t vk) {
    switch (vk) {
    case 0x10: case 0x11: case 0x12:       // SHIFT, CONTROL, MENU
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: // L/R variants
    case 0x5B: case 0x5C:                  // Windows keys
        return true;
    default:
        return false;
    }
}

std::string VirtualKeyName(std::uint8_t vk) {
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::string(1, static_cast<char>(vk));
    if (vk >= 0x70 && vk <= 0x87) return "F" + std::to_string(vk - 0x70 + 1);
    for (const auto& k : kNamedKeys)
        if (k.vk == vk) return k.name;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "VK%02X", vk);
    return buf;
}

std::optional<std::uint8_t> VirtualKeyFromName(std::string_view rawName) {
    const std::string name = Upper(rawName);
    if (name.empty()) return std::nullopt;
    if (name.size() == 1) {
        const char c = name[0];
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return static_cast<std::uint8_t>(c);
        return std::nullopt;
    }
    if (name[0] == 'F' && name.size() <= 3) {
        int n = 0;
        for (size_t i = 1; i < name.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(name[i]))) { n = -1; break; }
            n = n * 10 + (name[i] - '0');
        }
        if (n >= 1 && n <= 24) return static_cast<std::uint8_t>(0x70 + n - 1);
    }
    for (const auto& k : kNamedKeys)
        if (name == k.name) return k.vk;
    for (const auto& k : kAliases)
        if (name == k.name) return k.vk;
    if (name.size() == 4 && name.rfind("VK", 0) == 0) {
        unsigned v = 0;
        for (size_t i = 2; i < 4; ++i) {
            const char c = name[i];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else return std::nullopt;
        }
        if (v != 0 && !IsModifierVirtualKey(static_cast<std::uint8_t>(v))) return static_cast<std::uint8_t>(v);
    }
    return std::nullopt;
}

std::optional<Hotkey> ParseHotkey(std::string_view text) {
    Hotkey hk;
    size_t start = 0;
    bool any = false;
    while (start <= text.size()) {
        size_t end = text.find('+', start);
        if (end == std::string_view::npos) end = text.size();
        std::string token = Upper(text.substr(start, end - start));
        start = end + 1;
        if (token.empty()) {
            if (end == text.size()) break;
            // "CTRL++" style: a literal '+' key is spelled PLUS, so an empty token is an error.
            return std::nullopt;
        }
        any = true;
        if (token == "CTRL" || token == "CONTROL") { hk.ctrl = true; continue; }
        if (token == "SHIFT") { hk.shift = true; continue; }
        if (token == "ALT" || token == "MENU") { hk.alt = true; continue; }
        auto vk = VirtualKeyFromName(token);
        if (!vk || hk.vk != 0) return std::nullopt;
        hk.vk = *vk;
        if (end == text.size()) break;
    }
    if (!any || hk.vk == 0) return std::nullopt;
    return hk;
}

std::string FormatHotkey(const Hotkey& hotkey) {
    if (!hotkey.Valid()) return "NONE";
    std::string out;
    if (hotkey.ctrl) out += "CTRL+";
    if (hotkey.shift) out += "SHIFT+";
    if (hotkey.alt) out += "ALT+";
    out += VirtualKeyName(hotkey.vk);
    return out;
}

bool HotkeyMatches(const Hotkey& hotkey, std::uint8_t pressedVk, bool ctrl, bool shift, bool alt) {
    return hotkey.Valid() && pressedVk == hotkey.vk && ctrl == hotkey.ctrl && shift == hotkey.shift && alt == hotkey.alt;
}

} // namespace rr
