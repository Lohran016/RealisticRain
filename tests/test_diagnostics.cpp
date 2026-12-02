#include "test_framework.h"

#include <cstdint>
#include <string>

#include "config/config.h"
#include "utils/flight_recorder.h"
#include "utils/privacy.h"
#include "utils/zip_writer.h"

using namespace rr;

RR_TEST(Privacy_ProfileFolderWrittenAsUserProfile) {
    const std::string profile = "C:\\Users\\Player";
    // The multiplayer client's module, as a player's log named it (any case, either slash).
    RR_CHECK_EQ(ReplaceUserProfile("Loaded module: C:\\Users\\Player\\AppData\\Roaming\\TruckersMP\\core.dll", profile),
                std::string("Loaded module: %USERPROFILE%\\AppData\\Roaming\\TruckersMP\\core.dll"));
    RR_CHECK_EQ(ReplaceUserProfile("c:/users/PLAYER/Documents/x and C:\\Users\\Player", profile),
                std::string("%USERPROFILE%/Documents/x and %USERPROFILE%"));
    // Another account whose name begins with this one's is not touched; nor are paths elsewhere.
    RR_CHECK_EQ(ReplaceUserProfile("C:\\Users\\Players\\x", profile), std::string("C:\\Users\\Players\\x"));
    RR_CHECK_EQ(ReplaceUserProfile("C:\\Program Files (x86)\\Steam", profile), std::string("C:\\Program Files (x86)\\Steam"));
    // A trailing slash on the profile changes nothing; no profile known: the text as it is.
    RR_CHECK_EQ(ReplaceUserProfile("C:\\Users\\Player\\a", "C:\\Users\\Player\\"), std::string("%USERPROFILE%\\a"));
    RR_CHECK_EQ(ReplaceUserProfile("C:\\Users\\Player\\a", ""), std::string("C:\\Users\\Player\\a"));
}

namespace {
std::uint32_t Read32(const std::string& s, std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(s[at])) | (static_cast<std::uint32_t>(static_cast<unsigned char>(s[at + 1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[at + 2])) << 16) | (static_cast<std::uint32_t>(static_cast<unsigned char>(s[at + 3])) << 24);
}
} // namespace

RR_TEST(Zip_StoredArchive) {
    // The CRC-32 check value of the standard ("123456789"), and an empty input.
    RR_CHECK_EQ(Crc32("123456789"), 0xCBF43926u);
    RR_CHECK_EQ(Crc32(""), 0u);
    const std::string zip = BuildZip({{"a.txt", "hello"}, {"dir/b.log", "world!"}});
    // Local header of the first entry, its name and bytes right after the 30-byte header.
    RR_CHECK_EQ(Read32(zip, 0), 0x04034B50u);
    RR_CHECK_EQ(Read32(zip, 14), Crc32("hello"));
    RR_CHECK_EQ(zip.substr(30, 5), std::string("a.txt"));
    RR_CHECK_EQ(zip.substr(35, 5), std::string("hello"));
    // The second entry follows; the end record (22 bytes) closes the archive with two entries and the central directory's place.
    const std::size_t second = 30 + 5 + 5;
    RR_CHECK_EQ(Read32(zip, second), 0x04034B50u);
    const std::size_t end = zip.size() - 22;
    RR_CHECK_EQ(Read32(zip, end), 0x06054B50u);
    RR_CHECK_EQ(static_cast<unsigned char>(zip[end + 10]), 2u);
    const std::uint32_t cdOffset = Read32(zip, end + 16);
    RR_CHECK_EQ(cdOffset, static_cast<std::uint32_t>(second + 30 + 9 + 6));
    RR_CHECK_EQ(Read32(zip, cdOffset), 0x02014B50u);
}

namespace {
// A frame at 60 fps: the water drawn before the HUD, the game's raindrops hidden.
FlightRecord Frame(std::uint32_t i, std::uint8_t water = 1, std::uint8_t flags = 0, float ms = 16.7f) {
    FlightRecord r;
    r.frame = i;
    r.t = static_cast<float>(i) / 60.0f;
    r.frameMs = ms;
    r.water = water;
    r.drops = 0;
    r.flags = flags;
    return r;
}
} // namespace

RR_TEST(FlightRecorder_WaterLostOnlyForAFault) {
    using A = FlightRecorder::Anomaly;
    FlightRecorder rec(4096);
    std::uint32_t i = 0;
    for (; i < 400; ++i) RR_CHECK(rec.Push(Frame(i)) == A::None);
    // 59 frames without water for a fault: nothing yet; the 60th: the water lost.
    for (int k = 0; k < 59; ++k, ++i) RR_CHECK(rec.Push(Frame(i, 10, FlightRecord::kWaterFault)) == A::None);
    RR_CHECK(rec.Push(Frame(i++, 10, FlightRecord::kWaterFault)) == A::WaterLost);
    // The camera taken outside the cabin (no fault): no anomaly however long it lasts.
    for (int k = 0; k < 400; ++k, ++i) rec.Push(Frame(i));
    bool any = false;
    for (int k = 0; k < 200; ++k, ++i) any = any || rec.Push(Frame(i, 3)) != A::None;
    RR_CHECK(!any);
    // The records of the last second: 60 frames, oldest first.
    const auto last = rec.Recent(59.5 / 60.0);
    RR_CHECK_EQ(last.size(), std::size_t{60});
    RR_CHECK(last.front().frame < last.back().frame);
}

RR_TEST(FlightRecorder_DepthSwitchHitchAndDropsWhilePlaying) {
    using A = FlightRecorder::Anomaly;
    FlightRecorder rec(4096);
    std::uint32_t i = 0;
    for (; i < 2000; ++i) rec.Push(Frame(i));
    RR_CHECK(rec.Push(Frame(i++, 1, FlightRecord::kDepthSwitched)) == A::DepthSwitch);
    RR_CHECK(rec.Push(Frame(i++, 1, FlightRecord::kDepthLost)) == A::DepthLost);
    // Paused: a switch then is the pause menu's.
    RR_CHECK(rec.Push(Frame(i++, 1, FlightRecord::kDepthSwitched | FlightRecord::kPaused)) == A::None);
    RR_CHECK(rec.Push(Frame(i++, 1, 0, 300.0f)) == A::Hitch);
    // The game's raindrops hidden and shown: the 8th change within 600 frames.
    A seen = A::None;
    for (int k = 0; k < 8; ++k, ++i) {
        FlightRecord r = Frame(i);
        r.drops = (k % 2 == 0) ? 4 : 0;
        const A a = rec.Push(r);
        if (a != A::None) seen = a;
    }
    RR_CHECK(seen == A::DropsFlicker);
    // Not playing (no water for 200 frames): a switch is no anomaly.
    for (int k = 0; k < 200; ++k, ++i) rec.Push(Frame(i, 3));
    RR_CHECK(rec.Push(Frame(i++, 3, FlightRecord::kDepthSwitched)) == A::None);
    RR_CHECK(!FlightRecorder::Format(rec.Recent(1.0), nullptr).empty());
}

RR_TEST(Config_DifferencesFromTheDefaults) {
    const Config defaults;
    Config c;
    RR_CHECK(ConfigDifferences(defaults, c).empty());
    c.enabled = !c.enabled;
    c.intensity = 0.8f;
    const auto diff = ConfigDifferences(defaults, c);
    RR_CHECK_EQ(diff.size(), std::size_t{2});
    RR_CHECK_EQ(diff[0], std::string(c.enabled ? "General.Enabled=true" : "General.Enabled=false"));
    RR_CHECK_EQ(diff[1].rfind("Rain.Intensity=0.8", 0), std::size_t{0});
    const auto withOld = ConfigDifferences(defaults, c, true);
    RR_CHECK_EQ(withOld[0], std::string(c.enabled ? "General.Enabled: false -> true" : "General.Enabled: true -> false"));
}
