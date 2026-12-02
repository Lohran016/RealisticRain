#include "test_framework.h"

#include "config/hotkey.h"

using namespace rr;

RR_TEST(Hotkey_ParsesDefaultAltR) {
    auto hk = ParseHotkey("ALT+R");
    RR_CHECK(hk.has_value());
    RR_CHECK_EQ(hk->vk, std::uint8_t{'R'});
    RR_CHECK(hk->alt);
    RR_CHECK(!hk->ctrl);
    RR_CHECK(!hk->shift);
}

RR_TEST(Hotkey_ParsesExamplesFromSpec) {
    struct Case { const char* text; std::uint8_t vk; bool ctrl, shift, alt; };
    const Case cases[] = {
        {"F10", 0x79, false, false, false},
        {"CTRL + R", 'R', true, false, false},
        {"SHIFT + F7", 0x76, false, true, false},
        {"ALT + F9", 0x78, false, false, true},
        {"CTRL + SHIFT + R", 'R', true, true, false},
        {"ctrl+shift+r", 'R', true, true, false},
        {"Control+Numpad5", 0x65, true, false, false},
        {"F24", 0x87, false, false, false},
    };
    for (const auto& c : cases) {
        auto hk = ParseHotkey(c.text);
        RR_CHECK(hk.has_value());
        if (!hk) continue;
        RR_CHECK_EQ(hk->vk, c.vk);
        RR_CHECK_EQ(hk->ctrl, c.ctrl);
        RR_CHECK_EQ(hk->shift, c.shift);
        RR_CHECK_EQ(hk->alt, c.alt);
    }
}

RR_TEST(Hotkey_RejectsInvalid) {
    RR_CHECK(!ParseHotkey("").has_value());
    RR_CHECK(!ParseHotkey("ALT").has_value());
    RR_CHECK(!ParseHotkey("CTRL+SHIFT").has_value());
    RR_CHECK(!ParseHotkey("ALT+R+T").has_value());
    RR_CHECK(!ParseHotkey("F25").has_value());
    RR_CHECK(!ParseHotkey("ALT++").has_value());
    RR_CHECK(!ParseHotkey("HYPER+R").has_value());
}

RR_TEST(Hotkey_FormatRoundTrip) {
    const char* inputs[] = {"ALT+R", "CTRL+SHIFT+R", "F10", "SHIFT+F7", "ALT+F9", "CTRL+NUMPAD0", "ALT+PAGEUP"};
    for (const char* in : inputs) {
        auto hk = ParseHotkey(in);
        RR_CHECK(hk.has_value());
        if (!hk) continue;
        const std::string text = FormatHotkey(*hk);
        auto again = ParseHotkey(text);
        RR_CHECK(again.has_value());
        if (again) RR_CHECK(*again == *hk);
    }
    RR_CHECK_EQ(FormatHotkey(*ParseHotkey("shift + ctrl + r")), std::string("CTRL+SHIFT+R"));
}

RR_TEST(Hotkey_MatchRequiresExactModifiers) {
    const Hotkey altR = *ParseHotkey("ALT+R");
    RR_CHECK(HotkeyMatches(altR, 'R', false, false, true));
    RR_CHECK(!HotkeyMatches(altR, 'R', true, false, true));  // CTRL+ALT+R must not trigger ALT+R
    RR_CHECK(!HotkeyMatches(altR, 'R', false, false, false));
    RR_CHECK(!HotkeyMatches(altR, 'T', false, false, true));
    RR_CHECK(!HotkeyMatches(Hotkey{}, 0, false, false, false));
}

RR_TEST(Hotkey_ModifierKeysAreNotMainKeys) {
    RR_CHECK(IsModifierVirtualKey(0x10));
    RR_CHECK(IsModifierVirtualKey(0xA4));
    RR_CHECK(!IsModifierVirtualKey('R'));
    RR_CHECK(!VirtualKeyFromName("VK10").has_value()); // SHIFT given as raw code is rejected
}
