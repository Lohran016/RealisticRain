#pragma once
// Visual identity of the Alt+R panel: palette, the four font roles (system fonts read from %WINDIR%\Fonts), the base
// ImGui style and the panel scale. Colours are sRGB hex (the UI is drawn through a UNORM view of the back buffer).

#include <imgui.h>

#include "ui/i18n.h"

namespace rr::ui {

// IM_COL32 from 0xRRGGBB.
constexpr ImU32 Hex(unsigned rgb, unsigned alpha = 255) {
    return (static_cast<ImU32>(alpha) << 24) | ((rgb & 0xFFu) << 16) | (rgb & 0xFF00u) | ((rgb >> 16) & 0xFFu);
}

namespace pal {
constexpr ImU32 kWindow = Hex(0x0D1015);     // window background (drawn at 0.96)
constexpr ImU32 kRailTop = Hex(0x11151B);    // AO VIVO rail, vertical gradient
constexpr ImU32 kRailBottom = Hex(0x0F1318);
constexpr ImU32 kCard = Hex(0x151A21);
constexpr ImU32 kControl = Hex(0x1C232C);    // segmented controls, pills, buttons, fields, tiles
constexpr ImU32 kHover = Hex(0x242C37);
constexpr ImU32 kActive = Hex(0x2C3643);
constexpr ImU32 kPopup = Hex(0x1A2029);      // tooltips, popups (drawn at 0.98)
constexpr ImU32 kChipGray = Hex(0x232A32);
constexpr ImU32 kDivider = Hex(0x232A33);
constexpr ImU32 kLineCard = Hex(0x262E38);
constexpr ImU32 kLineWindow = Hex(0x3E4957);
constexpr ImU32 kTrack = Hex(0x384350);      // empty slider track, bars, unlit gauge zones
constexpr ImU32 kStrong = Hex(0x46515F);     // ticks, unlit lamp, border of an off switch
constexpr ImU32 kScrollHover = Hex(0x4A5666);
constexpr ImU32 kSwitchHoverBorder = Hex(0x5A6676);
constexpr ImU32 kKeyShadow = Hex(0x0A0C10);
constexpr ImU32 kText = Hex(0xE9EEF3);       // labels, values
constexpr ImU32 kText2 = Hex(0xA3AFBD);      // card titles, state phrases, idle tabs
constexpr ImU32 kText3 = Hex(0x7D8A99);      // units, hints, "no effect now" labels (>= 4.5:1 on every surface)
constexpr ImU32 kOnLight = Hex(0x0D1015);    // text on a light, cyan or amber fill
constexpr ImU32 kAuto = Hex(0x35CBE6);       // AUTO: follows the game
constexpr ImU32 kManual = Hex(0xFFB020);     // MANUAL: only through the panel
constexpr ImU32 kOk = Hex(0x4CD38A);
constexpr ImU32 kFault = Hex(0xFF5D52);
constexpr ImU32 kFill = Hex(0xE9EEF3);       // filled slider, switch on, chosen segment
constexpr ImU32 kWhite = Hex(0xFFFFFF);
constexpr ImU32 kBlack = Hex(0x000000);
} // namespace pal

enum class FontRole { UI, UISemibold, Display, Num };

struct FontSet {
    ImFont* ui = nullptr;
    ImFont* uiSemibold = nullptr;
    ImFont* display = nullptr;
    ImFont* num = nullptr;
    // Without Bahnschrift, Display and Num fall back to Segoe UI, which renders ~25% smaller at the same size: every
    // Display/Num size is multiplied by this to keep the cap height.
    float displayScale = 1.0f;
};

// Loads the panel fonts into the current context's atlas (call once after CreateContext, before the first frame) and
// makes the UI role the default font. Missing files fall back (see theme.cpp); never asserts.
void LoadFonts();
// Whether the installed fonts can draw `lang` (always true for Portuguese and English): false for a language whose script no
// installed font has. LoadFonts decides it; the panel never offers a language it cannot draw.
bool LanguageDrawable(Lang lang);
// Picks the set of fonts for the panel's language (Han characters take Japanese or Chinese shapes) and makes its UI font the
// default. Cheap: called every frame.
void SelectFontLang(Lang lang);
// Draws with the fonts of `lang` while alive (the language list shows each name in its own language).
class FontLangScope {
public:
    explicit FontLangScope(Lang lang);
    ~FontLangScope();
    FontLangScope(const FontLangScope&) = delete;
    FontLangScope& operator=(const FontLangScope&) = delete;

private:
    const void* prev_;
};
const FontSet& Fonts();
ImFont* FontOf(FontRole role);
// Size multiplier of a role (displayScale for Display/Num, 1 otherwise).
float RoleScale(FontRole role);

// Style at scale 1 (spacing, rounding, colours). Never scale a style twice: build it again and ScaleAllSizes once.
ImGuiStyle BaseStyle();

// Panel scale for a back buffer of width x height. dpiMultiplier > 0 is an extra factor (tools/panel_preview --dpi);
// the game passes 0. Windows' DPI setting is ignored on purpose: the game is full screen at its own resolution.
float ComputePanelScale(float dpiMultiplier, float width, float height);

// Current scale (the style's FontScaleDpi) and a length at that scale.
inline float Scale() { return ImGui::GetStyle().FontScaleDpi; }
inline float Px(float v) { return v * ImGui::GetStyle().FontScaleDpi; }
inline ImVec2 Px(float x, float y) { return ImVec2(x * ImGui::GetStyle().FontScaleDpi, y * ImGui::GetStyle().FontScaleDpi); }
// Thin lines (borders, dividers, 1 px ticks) do not scale below 1.75.
inline float Thin() { return Scale() >= 1.75f ? 2.0f : 1.0f; }

} // namespace rr::ui
