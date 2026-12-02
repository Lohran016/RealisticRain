#include "test_framework.h"

#include "config/config.h"
#include "ui/i18n.h"
#include "ui/number_format.h"
#include "ui/panel_fields.h"

#include <cstring>

using namespace rr;
using namespace rr::ui;

RR_TEST(Panel_EnglishTextsLineUpWithTheDescriptors) {
    RR_CHECK(EnglishTextsMatch());
    SetLang(Lang::En);
    for (const auto& f : FloatFields()) RR_CHECK(LabelOf(f) && *LabelOf(f) && TipOf(f) && *TipOf(f));
    for (const auto& f : BoolFields()) RR_CHECK(LabelOf(f) && *LabelOf(f) && TipOf(f) && *TipOf(f));
    for (const auto& f : EnumFields()) {
        RR_CHECK(LabelOf(f) && *LabelOf(f));
        for (int i = 0; i < f.count; ++i) RR_CHECK(OptionOf(f, i) && *OptionOf(f, i));
    }
    RR_CHECK(std::strcmp(LabelOf(*FindField(&Config::intensity)), "Intensity") == 0);
    SetLang(Lang::PtBR);
    RR_CHECK(std::strcmp(LabelOf(*FindField(&Config::intensity)), "Intensidade") == 0);
}

// The air conditioning's intensity sits on the CLIMA page with the config's range; restoring the page puts it back at full speed. Its
// label is not the volume's in any language (Chinese and Japanese had "风量"/"風量", airflow, for the volume until 2026-11-17).
RR_TEST(Panel_AcIntensityIsOnTheClimatePage) {
    const FloatField* f = FindField(&Config::acIntensity);
    RR_CHECK(f != nullptr);
    if (!f) return;
    RR_CHECK(f->page == kPageClimate && f->lo == 0.25f && f->hi == 1.0f && std::strcmp(f->section, "Climate") == 0 &&
             std::strcmp(f->key, "AcIntensity") == 0);
    Config c;
    RR_CHECK(!IsChanged(c, *f));
    c.acIntensity = 0.5f;
    RR_CHECK(IsChanged(c, *f) && CountChangedOnPage(c, kPageClimate) == 1);
    RestorePageDefaults(c, kPageClimate);
    RR_CHECK(c.acIntensity == 1.0f);
    const FloatField* vol = FindField(&Config::acVolume);
    for (Lang l : {Lang::PtBR, Lang::En, Lang::Ru, Lang::Zh, Lang::Ja, Lang::Es, Lang::Pl, Lang::De, Lang::Tr, Lang::Ko}) {
        SetLang(l);
        RR_CHECK(std::strcmp(LabelOf(*f), LabelOf(*vol)) != 0 && *TipOf(*f));
    }
    SetLang(Lang::En);
    RR_CHECK(std::strcmp(LabelOf(*f), "Fan speed") == 0);
    SetLang(Lang::PtBR);
    RR_CHECK(std::strcmp(LabelOf(*f), "Intensidade do ar") == 0);
}

RR_TEST(Panel_NumbersFollowTheLanguage) {
    char b[32];
    SetLang(Lang::PtBR);
    RR_CHECK(std::strcmp(FormatFixed(b, sizeof(b), 1234.5, 2, true), "1.234,50") == 0);
    SetLang(Lang::En);
    RR_CHECK(std::strcmp(FormatFixed(b, sizeof(b), 1234.5, 2, true), "1,234.50") == 0);
    RR_CHECK(std::strcmp(FormatFixed(b, sizeof(b), -0.001, 2), "0.00") == 0);
    SetLang(Lang::PtBR);
    RR_CHECK(LangFromSetting("en") == Lang::En && LangFromSetting("EN") == Lang::En);
    RR_CHECK(LangFromSetting("pt-BR") == Lang::PtBR && LangFromSetting("") == Lang::PtBR);
}

RR_TEST(Panel_DefaultTabsKeepTheUserValues) {
    Config user;
    user.intensity = 0.2f;              // CHUVA
    user.rainSource = RainSource::Manual;
    user.windSpeed = 12.0f;             // VENTO E AR
    user.refraction = 1.7f;             // APARÊNCIA
    user.enabled = true;
    SetDefaultTabsMask(user, (1u << kPageRain) | (1u << kPageWind));
    RR_CHECK(user.defaultTabs == "rain,wind");
    RR_CHECK(DefaultTabsMask(user) == ((1u << kPageRain) | (1u << kPageWind)));

    Config active;
    ApplyDefaultTabs(user, active);
    const Config defaults;
    RR_CHECK(active.intensity == defaults.intensity && active.rainSource == defaults.rainSource); // set aside
    RR_CHECK(active.windSpeed == defaults.windSpeed);
    RR_CHECK(active.refraction == 1.7f);                                                         // not listed: kept
    RR_CHECK(user.intensity == 0.2f && user.windSpeed == 12.0f);                                 // the user's values stay
    RR_CHECK(active.enabled);                                                                    // the master switch is never a default

    user.defaultTabs = " Glass , unknown,look";
    RR_CHECK(DefaultTabsMask(user) == ((1u << kPageGlass) | (1u << kPageLook)));
    SetDefaultTabsMask(user, 0u);
    RR_CHECK(user.defaultTabs.empty());
}

RR_TEST(Panel_SimpleRainIsOneChoiceForThreeSettings) {
    // The user's save, 2026-11-10: manual source at 1.00, the Storm preset - and no rain in the world. In the simple panel the
    // rain is one choice; each choice sets the source, the game weather control and the preset together.
    Config c;
    RR_CHECK(SimpleRainOf(c) == SimpleRain::Game); // the defaults: the game decides
    RR_CHECK(SetSimpleRain(c, SimpleRain::Storm) == WeatherPreset::Storm);
    RR_CHECK(c.rainSource == RainSource::Manual && c.controlGameWeather && c.intensity == 1.0f);
    RR_CHECK(SimpleRainOf(c) == SimpleRain::Storm);
    RR_CHECK(SetSimpleRain(c, SimpleRain::Rain) == WeatherPreset::Rain);
    RR_CHECK(c.rainSource == RainSource::Manual && c.intensity == 0.5f);
    RR_CHECK(SimpleRainOf(c) == SimpleRain::Rain);
    // The slider inside a choice is kept; across the line it reads as the other choice.
    c.intensity = 0.3f;
    RR_CHECK(SimpleRainOf(c) == SimpleRain::Rain);
    RR_CHECK(SetSimpleRain(c, SimpleRain::Rain) == WeatherPreset::Rain && c.intensity == 0.3f);
    c.intensity = 0.9f;
    RR_CHECK(SimpleRainOf(c) == SimpleRain::Storm);
    c.intensity = 0.0f;
    RR_CHECK(SimpleRainOf(c) == SimpleRain::Dry);
    // No rain: the game's own rain is followed, and the game asked for fair weather.
    RR_CHECK(SetSimpleRain(c, SimpleRain::Dry) == WeatherPreset::Clear);
    RR_CHECK(c.rainSource == RainSource::Game && c.controlGameWeather);
    c.weatherPreset = WeatherPreset::Clear;
    RR_CHECK(SimpleRainOf(c) == SimpleRain::Dry);
    // The game decides again.
    RR_CHECK(SetSimpleRain(c, SimpleRain::Game) == WeatherPreset::Auto);
    c.weatherPreset = WeatherPreset::Auto;
    RR_CHECK(c.rainSource == RainSource::Game && SimpleRainOf(c) == SimpleRain::Game);
    // The water switch of the full panel, left off: a choice turns it on again.
    c.rainSimulation = false;
    SetSimpleRain(c, SimpleRain::Rain);
    RR_CHECK(c.rainSimulation);
    // Settings as the full panel could leave them: the game's source with a rainy preset and the control on.
    Config old;
    old.controlGameWeather = true;
    old.weatherPreset = WeatherPreset::Storm;
    RR_CHECK(SimpleRainOf(old) == SimpleRain::Storm);
    old.controlGameWeather = false; // a preset without the control never reached the game
    RR_CHECK(SimpleRainOf(old) == SimpleRain::Game);
}

RR_TEST(Panel_SimpleHidesNothingThatActsUnseen) {
    // What the simple panel does not show still acts: it is counted, and one button puts all of it back.
    Config c;
    RR_CHECK(CountHiddenChanges(c) == 0);
    SetSimpleRain(c, SimpleRain::Storm);
    c.weatherPreset = WeatherPreset::Storm;
    c.dropDensity = 2.0f;
    c.sideWindows = false;
    c.interiorFog = true;
    c.quality = Quality::High;
    RR_CHECK(CountHiddenChanges(c) == 0); // all of it is on the simple panel
    c.wiperSource = WiperSource::Off;     // the wipers never clear the glass
    c.autoCalibrate = false;
    c.gameDrops = GameDrops::Keep;
    c.glassDistance = 2.0f;
    c.defaultTabs = "rain";
    c.debugMode = true;
    RR_CHECK(CountHiddenChanges(c) == 6);
    c.language = "en";
    c.menuHotkey = Hotkey{'K', true, false, false};
    c.enabled = false;
    c.expertPanel = true;
    RestoreAllDefaults(c);
    RR_CHECK(CountHiddenChanges(c) == 0);
    RR_CHECK(c.wiperSource == WiperSource::Telemetry && c.autoCalibrate && c.gameDrops == GameDrops::Hide && c.defaultTabs.empty());
    RR_CHECK(SimpleRainOf(c) == SimpleRain::Game && c.weatherPreset == WeatherPreset::Auto && c.dropDensity == 1.0f && c.sideWindows);
    // ... but who the player is: language, hotkey, the master switch, the panel asked for.
    RR_CHECK(c.language == "en" && c.menuHotkey.vk == 'K' && !c.enabled && c.expertPanel);
}

RR_TEST(Panel_VehicleSprayIsOnTheGraphicsRainTab) {
    const FloatField* f = FindField(&Config::vehicleSpray);
    RR_CHECK(f != nullptr);
    if (!f) return;
    RR_CHECK(f->page == kPageGraphics && f->lo == 0.0f && f->hi == 2.0f && std::strcmp(f->section, "Visual") == 0 &&
             std::strcmp(f->key, "VehicleSpray") == 0);
    RR_CHECK(GraphicsTabOf("Visual", "VehicleSpray") == kGfxRain);
    Config c;
    RR_CHECK(!IsChanged(c, *f));
    c.vehicleSpray = 1.0f;
    RR_CHECK(IsChanged(c, *f) && CountChangedOnGraphicsTab(c, kGfxRain) == 1);
    RestorePageDefaults(c, kPageGraphics);
    RR_CHECK(c.vehicleSpray == 0.0f);
    SetLang(Lang::PtBR);
    RR_CHECK(std::strcmp(LabelOf(*f), "Spray de outros veículos") == 0 && *TipOf(*f));
    SetLang(Lang::En);
    RR_CHECK(std::strcmp(LabelOf(*f), "Spray from other vehicles") == 0 && *TipOf(*f));
    SetLang(Lang::PtBR);
}
RR_TEST(Panel_GraphicsPageGathersTheGraphicsSettings) {
    // Every descriptor on the GRAPHICS page has a sub-tab, and no other descriptor has one (2026-11-16 menu).
    int onPage = 0;
    for (const auto& f : FloatFields()) {
        if (f.page == kPageGraphics) ++onPage;
        RR_CHECK((GraphicsTabOf(f.section, f.key) >= 0) == (f.page == kPageGraphics));
    }
    for (const auto& f : BoolFields()) {
        if (f.page == kPageGraphics) ++onPage;
        RR_CHECK((GraphicsTabOf(f.section, f.key) >= 0) == (f.page == kPageGraphics));
    }
    for (const auto& f : EnumFields()) {
        if (f.page == kPageGraphics) ++onPage;
        RR_CHECK((GraphicsTabOf(f.section, f.key) >= 0) == (f.page == kPageGraphics));
    }
    RR_CHECK(onPage == 21);
    RR_CHECK(FindEnum("Visual", "WaterLook")->page == kPageGraphics && GraphicsTabOf("Visual", "WaterLook") == kGfxRain);
    RR_CHECK(FindField(&Config::sideWindows)->page == kPageGraphics && GraphicsTabOf("Glass", "SideWindows") == kGfxWindows);
    RR_CHECK(FindField(&Config::otherWindows)->page == kPageGraphics && FindField(&Config::useGameGlass)->page == kPageGraphics);
    RR_CHECK(FindEnum("Glass", "GameDrops")->page == kPageGraphics && FindEnum("Advanced", "InjectionPoint")->page == kPageGraphics);
    RR_CHECK(FindField(&Config::busPassengerWindows)->page == kPageGraphics && FindField(&Config::cabinDepth)->page == kPageGraphics);
    // The old LOOK id stays the id of the page in [General] DefaultTabs.
    RR_CHECK(std::strcmp(DefaultTabId(kPageGraphics), "look") == 0);
    // Changed dots per sub-tab; restoring the page puts every moved setting back.
    Config c;
    RR_CHECK(CountChangedOnPage(c, kPageGraphics) == 0);
    c.waterLook = WaterLook::Classic;
    c.sideWindows = false;
    c.quality = Quality::Low;
    RR_CHECK(CountChangedOnGraphicsTab(c, kGfxRain) == 1 && CountChangedOnGraphicsTab(c, kGfxWindows) == 1 && CountChangedOnGraphicsTab(c, kGfxQuality) == 1);
    RR_CHECK(CountChangedOnPage(c, kPageGraphics) == 3 && CountChangedOnPage(c, kPageGlass) == 0 && CountChangedOnPage(c, kPageWater) == 0);
    RestorePageDefaults(c, kPageGraphics);
    RR_CHECK(c.waterLook == WaterLook::Reference && c.sideWindows && c.quality == Quality::Ultra);
    // The water look names are product names in every language.
    const EnumField* look = FindEnum("Visual", "WaterLook");
    for (Lang l : {Lang::PtBR, Lang::En}) {
        SetLang(l);
        RR_CHECK(std::strcmp(OptionOf(*look, 0), "Newest") == 0 && std::strcmp(OptionOf(*look, 1), "Legacy") == 0);
    }
    SetLang(Lang::PtBR);
}
