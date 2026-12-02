#pragma once
// The rain schedule: at which hours of which days it rains, how hard, of which kind, with a random spread for more and for less.
// The user, 2026-11-14: "implementar uma janelinha onde pode controlar quais horários vai chover, qual intensidade da chuva, uma
// aleatoriedade para mais e para menos (exemplo, entre 20 e 30 minutos de aleatoriedade nesse tempo determinado), escolher os dias
// da semana etc". The plan and the reasons behind every choice here: the design notes.
//
// - Time is "schedule minutes": minutes since 00:00 of day 0, a Monday. With the game's clock (the user's choice, 2026-11-16) they
//   are the SDK's game.time; with the PC's clock, minutes since 2001-01-01 local time (also a Monday). Day d's weekday: d mod 7.
// - Every slot makes at most one rain a day, on the days it is set for. Its rain belongs to the day it is due to start on.
// - The random spread is drawn from (seed, slot id, day) with a fixed generator: the same day always gives the same rain (a save
//   loaded again, a pause or an edit of another slot change nothing), and the next rain can be told in advance.
// - Each rain is an event with a shape: the sky closes first, the rain rises, holds or peaks, falls, and the sky opens after. The
//   shape depends on the kind (drizzle, steady rain, shower, storm), after how real rain behaves (plan, section 5).
// No game state here: tests/test_rain_schedule.cpp drives it.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rr::sim {

enum class RainKind : int { Drizzle = 0, Steady, Shower, Storm };
enum class ScheduleClock : int { Game = 0, Pc };
// Outside the slots: dry (the plugin keeps the game's weather fair and its rain at nothing; the user's choice, 2026-11-16), or
// the game's own weather (it may rain by itself; kept in the file only).
enum class OutsideSlots : int { Dry = 0, Game };
// Clouds: the sky closed before the rain; Rising, Raining, Falling: it rains; Clearing: the sky still closed after it.
enum class SchedulePhase : int { Dry = 0, Clouds, Rising, Raining, Falling, Clearing };

inline constexpr int kDayMinutes = 1440;
inline constexpr int kMaxSlots = 32;
inline constexpr int kMaxJitterMinutes = 180;
inline constexpr std::uint8_t kAllDays = 0x7F;      // bit 0 Monday .. bit 6 Sunday
inline constexpr std::uint8_t kWeekdays = 0x1F;
inline constexpr std::uint8_t kWeekend = 0x60;

const char* KindName(RainKind k);        // "Drizzle", "Steady", "Shower", "Storm" (the file's words)
const char* PhaseName(SchedulePhase p);  // "dry", "clouds", "rising", "raining", "falling", "clearing" (logs, status)
std::optional<RainKind> ParseKind(std::string_view text);

struct RainSlot {
    std::string id;               // stable: the random draws follow it, not the slot's place in the list
    std::string name;             // optional, from the file only (the panel has no text input: it names a slot by its content)
    bool enabled = true;
    std::uint8_t days = kAllDays;  // bit 0 Monday .. bit 6 Sunday
    int start = 17 * 60;           // minute of the day the rain is due to begin (0..1439)
    int end = 19 * 60;             // minute of the day it is due to end; not after `start`: the next day (equal: 24 h)
    RainKind kind = RainKind::Steady;
    double intensity = 0.40;       // the level at the peak, 0..1 (0.10 drizzle .. 1 storm)
    int startJitter = 30;          // +/- minutes the start may move (0..180)
    int durationJitter = 0;        // +/- minutes the length may change (0..180)
    double intensityJitter = 0.0;  // +/- share of the level (0..0.5)
    int chance = 100;              // percent of the days it is set for that it rains at all (1..100)

    int DurationMinutes() const;   // 1..1440
};

struct RainSchedule {
    int version = 1;
    bool enabled = false;
    ScheduleClock clock = ScheduleClock::Game;
    OutsideSlots outside = OutsideSlots::Dry;
    std::uint32_t seed = 1;
    std::vector<RainSlot> slots;
};

// ---- the file (RealisticRainSchedule.cfg, INI): [Schedule] and one [Slot.N] section per slot
struct ScheduleParse {
    RainSchedule schedule;
    std::vector<std::string> warnings; // each names the section and the line; a slot with a bad value is switched off, never dropped
    bool seedAuto = false;             // Seed=Auto, missing or invalid: the caller draws one and writes the file back
};
ScheduleParse ParseSchedule(std::string_view text);
std::string SerializeSchedule(const RainSchedule& s);
// A slot from one line of words, for the test harness and the tests: "days=weekdays start=17:30 end=19:00 type=shower int=0.7
// jit=30 djit=20 ijit=0.15 chance=100 id=ab12". Missing words keep the defaults above. Nullopt (and why) on a bad word.
std::optional<RainSlot> ParseSlotSpec(std::string_view spec, std::string* error = nullptr);
// "Mon,Tue", "All", "Weekdays", "Weekend", "None"; nullopt when a word is not a day.
std::optional<std::uint8_t> ParseDays(std::string_view text);
std::string DaysText(std::uint8_t days);
std::optional<int> ParseClockTime(std::string_view text); // "17:30" -> 1050; "24:00" -> 0
std::string ClockTimeText(int minuteOfDay);                // 1050 -> "17:30"
std::string MakeSlotId(std::uint64_t entropy);             // 8 hex digits

// ---- time
std::int64_t DayOf(double minutes);   // floor(minutes / 1440)
int WeekdayOf(std::int64_t day);      // 0 Monday .. 6 Sunday
std::string MomentText(double minutes); // "Mon 17:30" (logs)
// Minutes since 2001-01-01 00:00 (a Monday) of a local date and time: the PC's clock as schedule minutes.
double PcClockMinutes(int year, int month, int day, int hour, int minute, int second, int millisecond);

// ---- the shape of each kind of rain (plan, section 6.4). Minutes are the schedule clock's.
struct KindShape {
    double cloudsBefore;            // minutes the sky is closed before the rain
    double clearAfter;              // ... and after it
    double upShare, upMin, upMax;   // the rise: share of the event, bounded in minutes
    double downShare, downMin, downMax;
    double peakAt;                  // share of the event at the peak; 0: a plateau
    double tail;                    // peaked kinds: the level the rain decays to by the end, share of the peak
    double sag;                     // plateau kinds: how much lower than its top the plateau's ends sit (top at a third)
    double flutter;                 // the level's swing, share (up and down)
    double flutterMinutes;          // its period
    bool lulls;                     // short breaks (showers)
    double lightning;               // storms: the lightning level at the peak
    double suggestedIntensity;      // what the panel proposes for a new slot of this kind
    int suggestedMinutes;
};
const KindShape& ShapeOf(RainKind k);

// One day's rain of one slot, drawn.
struct RainEvent {
    int slot = -1;
    std::int64_t day = 0;     // the day it belongs to
    bool happens = false;     // the chance came out (drawn whatever the chance, so the window stays the same)
    double nominal = 0.0;     // the due start, absolute minutes
    double start = 0.0;       // the rain's start and end after the spread, absolute minutes
    double end = 0.0;
    double peak = 0.0;        // the level at the peak after the spread
    std::uint64_t noise = 0;  // seed of the event's own flutter
    // The rise and fall lengths (minutes) the shape gives this event.
    double up = 0.0, down = 0.0;
};
bool SlotOnDay(const RainSlot& s, std::int64_t day);
RainEvent DrawEvent(const RainSlot& s, int slotIndex, std::uint32_t seed, std::int64_t day);
// The event's phase and rain at a moment (Dry outside its sky's window).
struct EventSample {
    SchedulePhase phase = SchedulePhase::Dry;
    double intensity = 0.0;
    double lightning = 0.0;
};
EventSample SampleEvent(const RainEvent& e, RainKind kind, double minutes);

// ---- the schedule at a moment
struct ScheduleState {
    SchedulePhase phase = SchedulePhase::Dry;
    double intensity = 0.0;   // the rain wanted now, 0..1
    double lightning = 0.0;   // 0..1 (storms)
    bool badWeather = false;  // the sky closed: clouds before, rain, clearing after
    int slot = -1;            // the slot whose event sets the phase
    RainKind kind = RainKind::Steady;
    double eventStart = 0.0, eventEnd = 0.0, peak = 0.0; // that event's rain (absolute minutes)
};
ScheduleState Evaluate(const RainSchedule& s, double minutes);

// The next rain whose start is after `minutes` (within `horizonDays`). With `onlyHappening` false, a rain whose chance did not
// come out is listed too: the panel tells the window and the chance without giving away whether it rains.
struct UpcomingRain {
    int slot = -1;
    std::int64_t day = 0;
    RainKind kind = RainKind::Steady;
    double nominal = 0.0, earliest = 0.0, latest = 0.0; // the due start and its window
    double start = 0.0, end = 0.0, peak = 0.0;          // the draw (the harness and the log only)
    bool happens = false;
    int chance = 100;
};
std::optional<UpcomingRain> NextRain(const RainSchedule& s, double minutes, bool onlyHappening, int horizonDays = 8);
// The next moment the weather the schedule wants changes (a sky closing, a rain starting or ending, a sky opening).
std::optional<double> NextChange(const RainSchedule& s, double minutes, int horizonDays = 8);

// Smooth noise in [-1, 1], period about 1 in t, deterministic for a seed (exposed for tests).
double ScheduleNoise(double t, std::uint64_t seed);

} // namespace rr::sim
