#include "test_framework.h"

#include <cstring>
#include <string>
#include <vector>

#include "config/config.h"
#include "simulation/salon_drops.h"
#include "ui/panel_fields.h"

using namespace rr;
using namespace rr::sim;

namespace {

// The MAN Lion's Coach's left salon (session sb07 / sw04): two 7.56 x 1.10 m strips behind the driver and the window above the door ahead.
std::vector<SalonGamePane> ManLeftSalon() {
    return {{{3.78, 0.55}, {-1.20, 0.30, 4.40}}, {{3.78, 0.55}, {-1.20, 0.30, 11.90}}, {{0.33, 0.17}, {-1.15, 0.95, -0.90}}};
}

int Dummy[8];
const void* Tex(int i) { return &Dummy[i]; }

} // namespace

RR_TEST(SalonDrops_PaneMatchedBySizeAndPlace) {
    const auto panes = ManLeftSalon();
    // The same strip seen through a camera lagging a turning head by 12 cm.
    RR_CHECK(IsSalonGamePane(panes, {3.781, 0.549}, {-1.25, 0.32, 4.29}));
    RR_CHECK(IsSalonGamePane(panes, {0.33, 0.17}, {-1.15, 0.95, -0.90}));
    // The same size on the other side of the bus (2.4 m across) and a size 1 cm off are not salon glass.
    RR_CHECK(!IsSalonGamePane(panes, {3.78, 0.55}, {1.20, 0.30, 4.40}));
    RR_CHECK(!IsSalonGamePane(panes, {3.79, 0.55}, {-1.20, 0.30, 4.40}));
    // The driver's door window (0.58 x 0.81 m) and the windshield.
    RR_CHECK(!IsSalonGamePane(panes, {0.29, 0.405}, {-1.20, 0.10, -0.30}));
    RR_CHECK(!IsSalonGamePane(panes, {1.20, 0.70}, {0.0, 0.10, -1.40}));
    // A vehicle with no salon: nothing matches.
    RR_CHECK(!IsSalonGamePane({}, {3.78, 0.55}, {-1.20, 0.30, 4.40}));
}

RR_TEST(SalonDrops_TexturesFollowTheLatestReading) {
    SalonDropTextures t;
    RR_CHECK(!t.AnySalon() && !t.Keep(Tex(0)) && !t.Keep(nullptr));
    RR_CHECK(t.Note(Tex(0), true, 10) == SalonDropTextures::Change::NewSalon);
    RR_CHECK(t.Note(Tex(1), false, 10) == SalonDropTextures::Change::NewOther);
    RR_CHECK(t.Note(nullptr, true, 10) == SalonDropTextures::Change::None);
    RR_CHECK(t.Keep(Tex(0)) && !t.Keep(Tex(1)) && !t.Keep(Tex(2)));
    RR_CHECK(t.AnySalon() && t.SalonCount() == 1 && t.Count() == 2);
    // The same reading again changes nothing; an older reading than the one held is ignored.
    RR_CHECK(t.Note(Tex(0), true, 11) == SalonDropTextures::Change::None);
    RR_CHECK(t.Note(Tex(0), false, 9) == SalonDropTextures::Change::None);
    RR_CHECK(t.Keep(Tex(0)));
    // A pooled texture handed to the door window's pane: its drops are left out again, and back.
    RR_CHECK(t.Note(Tex(0), false, 12) == SalonDropTextures::Change::ToOther);
    RR_CHECK(!t.Keep(Tex(0)) && !t.AnySalon());
    RR_CHECK(t.Note(Tex(0), true, 13) == SalonDropTextures::Change::ToSalon);
    RR_CHECK(t.Keep(Tex(0)) && t.SalonCount() == 1);
    t.Clear();
    RR_CHECK(!t.AnySalon() && t.Count() == 0 && !t.Keep(Tex(0)));
}

RR_TEST(SalonDrops_FullTableGivesWayToTheOldestReading) {
    SalonDropTextures t;
    std::vector<int> many(SalonDropTextures::kMax + 1);
    for (std::size_t i = 0; i < SalonDropTextures::kMax; ++i) t.Note(&many[i], i == 0, 100 + i); // the first one, read longest ago, a salon's
    RR_CHECK(t.Count() == SalonDropTextures::kMax && t.SalonCount() == 1);
    RR_CHECK(t.Note(&many[SalonDropTextures::kMax], false, 500) == SalonDropTextures::Change::NewOther);
    RR_CHECK(t.Count() == SalonDropTextures::kMax);
    RR_CHECK(!t.Keep(&many[0]) && !t.AnySalon()); // gone, with its salon count
    RR_CHECK(t.Note(&many[0], true, 501) == SalonDropTextures::Change::NewSalon);
    RR_CHECK(t.Keep(&many[0]) && t.SalonCount() == 1);
}

RR_TEST(SalonDrops_SettingOffByDefaultOnTheLookPage) {
    const Config defaults;
    RR_CHECK(!defaults.busPassengerWindows); // the user, 2026-11-13: the player chooses to turn it on
    Config c;
    const ConfigLoadResult r = ParseConfigText("[Visual]\nBusPassengerWindows=true\n", c);
    RR_CHECK(r.parsed && r.warnings.empty() && c.busPassengerWindows);
    Config back;
    ParseConfigText(SerializeConfig(c), back);
    RR_CHECK(back.busPassengerWindows);
    RR_CHECK(SerializeConfig(defaults).find("BusPassengerWindows=false") != std::string::npos);
    const ui::BoolField* f = ui::FindField(&Config::busPassengerWindows);
    RR_CHECK(f && f->page == ui::kPageLook && std::strcmp(f->section, "Visual") == 0 && std::strcmp(f->key, "BusPassengerWindows") == 0);
}
