#include "simulation/rain_schedule.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

#include "config/ini.h"

namespace rr::sim {
namespace {

constexpr const char* kDayWords[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};

// The random draws (version 1 of their order: chance, start, length, level, flutter seed). SplitMix64, fixed on every compiler:
// never rand() or std::hash, which differ between builds.
std::uint64_t SplitMix(std::uint64_t& state) {
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
std::uint64_t Mix(std::uint64_t x) { return SplitMix(x); }
double Unit(std::uint64_t& state) { return static_cast<double>(SplitMix(state) >> 11) * (1.0 / 9007199254740992.0); } // [0, 1)
double Triangular(std::uint64_t& state) { return Unit(state) + Unit(state) - 1.0; }                                // -1..1, peaked at 0
std::uint64_t Fnv1a(std::string_view s) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x100000001b3ull;
    }
    return h;
}
double Smooth01(double v) {
    v = std::clamp(v, 0.0, 1.0);
    return v * v * (3.0 - 2.0 * v);
}

// Kind:            clouds clear  up: share min max   down: share min max   peakAt tail  sag   flutter period lulls lightning  suggested
constexpr KindShape kShapes[4] = {
    /* Drizzle */ {20.0, 15.0, 0.15, 10.0, 30.0, 0.15, 10.0, 30.0, 0.0, 1.0, 0.0, 0.10, 20.0, false, 0.0, 0.10, 120},
    /* Steady  */ {45.0, 30.0, 0.15, 10.0, 40.0, 0.20, 15.0, 45.0, 0.0, 1.0, 0.12, 0.15, 12.0, false, 0.0, 0.40, 180},
    /* Shower  */ {25.0, 20.0, 0.08, 3.0, 8.0, 0.20, 10.0, 20.0, 0.25, 0.35, 0.0, 0.30, 4.0, true, 0.0, 0.70, 60},
    /* Storm   */ {40.0, 30.0, 0.06, 2.0, 6.0, 0.20, 10.0, 25.0, 0.28, 0.25, 0.0, 0.35, 3.0, false, 1.0, 0.90, 90},
};

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool StartsWithI(std::string_view s, std::string_view prefix) { return s.size() >= prefix.size() && IEquals(s.substr(0, prefix.size()), prefix); }

bool IsHexId(std::string_view v) {
    if (v.empty() || v.size() > 16) return false;
    for (char c : v)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

// The day word at the start of `w` (English or Portuguese, any case, three letters or more), or -1.
int DayIndex(std::string_view w) {
    static constexpr const char* kEn[7] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
    static constexpr const char* kPt[7] = {"seg", "ter", "qua", "qui", "sex", "sab", "dom"};
    std::string l = Lower(w);
    if (l.size() >= 4 && l.compare(0, 2, "s\xc3") == 0) l = "sab"; // "sáb" (UTF-8)
    if (l.size() < 3) return -1;
    for (int i = 0; i < 7; ++i)
        if (l.compare(0, 3, kEn[i]) == 0 || l.compare(0, 3, kPt[i]) == 0) return i;
    return -1;
}

std::int64_t DaysFromCivil(std::int64_t y, unsigned m, unsigned d) {
    y -= m <= 2 ? 1 : 0;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const std::int64_t yoe = y - era * 400;
    const std::int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const std::int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

struct Lengths {
    double up = 0.0, down = 0.0;
};
Lengths RampLengths(const KindShape& sh, double duration) {
    Lengths l;
    l.up = std::min(std::clamp(sh.upShare * duration, sh.upMin, sh.upMax), 0.4 * duration);
    l.down = std::min(std::clamp(sh.downShare * duration, sh.downMin, sh.downMax), 0.4 * duration);
    return l;
}

} // namespace

const char* KindName(RainKind k) {
    switch (k) {
    case RainKind::Drizzle: return "Drizzle";
    case RainKind::Steady: return "Steady";
    case RainKind::Shower: return "Shower";
    case RainKind::Storm: return "Storm";
    }
    return "Steady";
}

const char* PhaseName(SchedulePhase p) {
    switch (p) {
    case SchedulePhase::Dry: return "dry";
    case SchedulePhase::Clouds: return "clouds";
    case SchedulePhase::Rising: return "rising";
    case SchedulePhase::Raining: return "raining";
    case SchedulePhase::Falling: return "falling";
    case SchedulePhase::Clearing: return "clearing";
    }
    return "dry";
}

std::optional<RainKind> ParseKind(std::string_view text) {
    const std::string l = Lower(Trim(text));
    if (l == "drizzle" || l == "garoa") return RainKind::Drizzle;
    if (l == "steady" || l == "continua" || l == "cont\xc3\xadnua") return RainKind::Steady;
    if (l == "shower" || l == "pancada") return RainKind::Shower;
    if (l == "storm" || l == "tempestade") return RainKind::Storm;
    return std::nullopt;
}

int RainSlot::DurationMinutes() const {
    int d = end - start;
    if (d <= 0) d += kDayMinutes;
    return std::clamp(d, 1, kDayMinutes);
}

// ---- days, clock times, ids

std::optional<std::uint8_t> ParseDays(std::string_view text) {
    const std::string l = Lower(Trim(text));
    if (l == "all" || l == "everyday" || l == "todos") return kAllDays;
    if (l == "weekdays" || l == "uteis" || l == "\xc3\xbateis") return kWeekdays;
    if (l == "weekend" || l == "fimdesemana") return kWeekend;
    if (l == "none" || l.empty()) return std::uint8_t{0};
    std::uint8_t days = 0;
    std::string_view rest = text;
    while (!rest.empty()) {
        const size_t cut = rest.find_first_of(", ;+/");
        const std::string_view word = Trim(rest.substr(0, cut));
        if (!word.empty()) {
            const int i = DayIndex(word);
            if (i < 0) return std::nullopt;
            days = static_cast<std::uint8_t>(days | (1u << i));
        }
        if (cut == std::string_view::npos) break;
        rest.remove_prefix(cut + 1);
    }
    return days;
}

std::string DaysText(std::uint8_t days) {
    days &= kAllDays;
    if (days == kAllDays) return "All";
    if (days == kWeekdays) return "Weekdays";
    if (days == kWeekend) return "Weekend";
    if (days == 0) return "None";
    std::string out;
    for (int i = 0; i < 7; ++i)
        if (days & (1u << i)) out += (out.empty() ? "" : ",") + std::string(kDayWords[i]);
    return out;
}

std::optional<int> ParseClockTime(std::string_view text) {
    text = Trim(text);
    const size_t colon = text.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon > 2 || text.size() - colon - 1 != 2) return std::nullopt;
    const auto h = ParseIntValue(text.substr(0, colon));
    const auto m = ParseIntValue(text.substr(colon + 1));
    if (!h || !m || *h < 0 || *h > 24 || *m < 0 || *m > 59 || (*h == 24 && *m != 0)) return std::nullopt;
    return static_cast<int>((*h * 60 + *m) % kDayMinutes);
}

std::string ClockTimeText(int minuteOfDay) {
    minuteOfDay = ((minuteOfDay % kDayMinutes) + kDayMinutes) % kDayMinutes;
    return std::format("{:02}:{:02}", minuteOfDay / 60, minuteOfDay % 60);
}

std::string MakeSlotId(std::uint64_t entropy) { return std::format("{:08x}", static_cast<std::uint32_t>(Mix(entropy ^ 0xC2B2AE3D27D4EB4Full))); }

// ---- time

std::int64_t DayOf(double minutes) { return static_cast<std::int64_t>(std::floor(minutes / kDayMinutes)); }

int WeekdayOf(std::int64_t day) { return static_cast<int>(((day % 7) + 7) % 7); }

std::string MomentText(double minutes) {
    const std::int64_t day = DayOf(minutes);
    const int m = std::clamp(static_cast<int>(std::floor(minutes - static_cast<double>(day) * kDayMinutes)), 0, kDayMinutes - 1);
    return std::format("{} {}", kDayWords[WeekdayOf(day)], ClockTimeText(m));
}

double PcClockMinutes(int year, int month, int day, int hour, int minute, int second, int millisecond) {
    const std::int64_t days = DaysFromCivil(year, static_cast<unsigned>(std::clamp(month, 1, 12)), static_cast<unsigned>(std::clamp(day, 1, 31))) -
                              DaysFromCivil(2001, 1, 1);
    return static_cast<double>(days) * kDayMinutes + hour * 60.0 + minute + second / 60.0 + millisecond / 60000.0;
}

// ---- shapes and events

const KindShape& ShapeOf(RainKind k) {
    const int i = std::clamp(static_cast<int>(k), 0, 3);
    return kShapes[i];
}

double ScheduleNoise(double t, std::uint64_t seed) {
    auto lattice = [](std::int64_t i, std::uint64_t s) {
        std::uint64_t state = Mix(s ^ (static_cast<std::uint64_t>(i) * 0x9E3779B97F4A7C15ull));
        return Unit(state) * 2.0 - 1.0;
    };
    auto value = [&](double x, std::uint64_t s) {
        const double fl = std::floor(x);
        const std::int64_t i = static_cast<std::int64_t>(fl);
        const double f = Smooth01(x - fl);
        const double a = lattice(i, s), b = lattice(i + 1, s);
        return a + (b - a) * f;
    };
    return 0.75 * value(t, seed) + 0.25 * value(t * 2.7 + 5.3, seed ^ 0xD1B54A32D192ED03ull);
}

bool SlotOnDay(const RainSlot& s, std::int64_t day) { return s.enabled && (s.days & (1u << WeekdayOf(day))) != 0; }

RainEvent DrawEvent(const RainSlot& s, int slotIndex, std::uint32_t seed, std::int64_t day) {
    std::uint64_t state = Mix(Mix(static_cast<std::uint64_t>(seed) ^ 0x5DEECE66Dull) ^ Fnv1a(s.id)) ^ Mix(static_cast<std::uint64_t>(day) + 0x632BE59BD9B4E019ull);
    const double uChance = Unit(state);
    const double tStart = Triangular(state);
    const double tLength = Triangular(state);
    const double tLevel = Triangular(state);
    const std::uint64_t noise = SplitMix(state);

    RainEvent e;
    e.slot = slotIndex;
    e.day = day;
    e.happens = uChance * 100.0 < static_cast<double>(std::clamp(s.chance, 0, 100));
    const double nominalLength = s.DurationMinutes();
    const double jitter = std::clamp(s.startJitter, 0, kMaxJitterMinutes);
    const double lengthJitter = std::clamp(s.durationJitter, 0, kMaxJitterMinutes);
    e.nominal = static_cast<double>(day) * kDayMinutes + std::clamp(s.start, 0, kDayMinutes - 1);
    e.start = e.nominal + jitter * tStart;
    const double minLength = std::min(nominalLength, std::max(10.0, 0.3 * nominalLength));
    const double length = std::clamp(nominalLength + lengthJitter * tLength, minLength, static_cast<double>(kDayMinutes));
    e.end = e.start + length;
    const double level = std::clamp(s.intensity, 0.0, 1.0);
    e.peak = level <= 0.0 ? 0.0 : std::clamp(level * (1.0 + std::clamp(s.intensityJitter, 0.0, 0.5) * tLevel), 0.02, 1.0);
    e.noise = noise;
    const Lengths l = RampLengths(ShapeOf(s.kind), length);
    e.up = l.up;
    e.down = l.down;
    return e;
}

EventSample SampleEvent(const RainEvent& e, RainKind kind, double t) {
    EventSample out;
    if (!e.happens) return out;
    const KindShape& sh = ShapeOf(kind);
    if (t < e.start - sh.cloudsBefore || t >= e.end + sh.clearAfter) return out;
    if (t < e.start) {
        out.phase = SchedulePhase::Clouds;
        return out;
    }
    if (t >= e.end) {
        out.phase = SchedulePhase::Clearing;
        return out;
    }
    const double length = std::max(e.end - e.start, 1e-6);
    const double x = (t - e.start) / length;
    double level;
    if (sh.peakAt > 0.0) {
        if (x < sh.peakAt) level = 0.55 + 0.45 * Smooth01(x / sh.peakAt);
        else level = sh.tail + (1.0 - sh.tail) * std::exp(-3.0 * (x - sh.peakAt) / std::max(1.0 - sh.peakAt, 1e-6));
    } else {
        constexpr double kTop = 1.0 / 3.0;
        const double d = x < kTop ? (kTop - x) / kTop : (x - kTop) / (1.0 - kTop);
        level = 1.0 - sh.sag * d * d;
    }
    const double rise = e.up > 0.0 ? Smooth01((t - e.start) / e.up) : 1.0;
    const double fall = e.down > 0.0 ? Smooth01((e.end - t) / e.down) : 1.0;
    const double ramp = rise * fall;
    const double flutter = 1.0 + sh.flutter * ScheduleNoise(t / std::max(sh.flutterMinutes, 0.5), e.noise);
    double lull = 1.0;
    if (sh.lulls) {
        const double n = ScheduleNoise(t / (std::max(sh.flutterMinutes, 0.5) * 2.3) + 17.0, e.noise ^ 0xA5A5A5A55A5A5A5Aull);
        lull = 1.0 - 0.6 * Smooth01((-n - 0.5) / 0.6);
    }
    out.intensity = std::clamp(e.peak * level * ramp * flutter * lull, 0.0, 1.0);
    out.lightning = sh.lightning > 0.0 ? std::clamp(sh.lightning * Smooth01((level - 0.6) / 0.4) * ramp, 0.0, 1.0) : 0.0;
    if (t < e.start + e.up) out.phase = SchedulePhase::Rising;
    else if (t >= e.end - e.down) out.phase = SchedulePhase::Falling;
    else out.phase = SchedulePhase::Raining;
    return out;
}

ScheduleState Evaluate(const RainSchedule& s, double minutes) {
    ScheduleState out;
    if (!s.enabled || s.slots.empty() || !std::isfinite(minutes)) return out;
    const std::int64_t day0 = DayOf(minutes);
    const int count = std::min(static_cast<int>(s.slots.size()), kMaxSlots);
    double bestWet = -1.0;
    bool clouds = false, clearing = false;
    ScheduleState cloudsState, clearingState;
    // An event spans at most its day's 24 h, the start's spread (3 h) either way and its sky before and after: the day before
    // yesterday to tomorrow covers every event that can reach this moment.
    for (std::int64_t d = day0 - 2; d <= day0 + 1; ++d) {
        for (int i = 0; i < count; ++i) {
            const RainSlot& slot = s.slots[static_cast<size_t>(i)];
            if (!SlotOnDay(slot, d)) continue;
            const RainEvent e = DrawEvent(slot, i, s.seed, d);
            const EventSample smp = SampleEvent(e, slot.kind, minutes);
            if (smp.phase == SchedulePhase::Dry) continue;
            out.badWeather = true;
            auto describe = [&](ScheduleState& st) {
                st.slot = i;
                st.kind = slot.kind;
                st.eventStart = e.start;
                st.eventEnd = e.end;
                st.peak = e.peak;
            };
            if (smp.phase == SchedulePhase::Clouds) {
                if (!clouds || e.start < cloudsState.eventStart) describe(cloudsState);
                clouds = true;
            } else if (smp.phase == SchedulePhase::Clearing) {
                if (!clearing || e.end > clearingState.eventEnd) describe(clearingState);
                clearing = true;
            } else {
                out.lightning = std::max(out.lightning, smp.lightning);
                if (smp.intensity > bestWet) {
                    bestWet = smp.intensity;
                    out.phase = smp.phase;
                    describe(out);
                }
            }
        }
    }
    if (bestWet >= 0.0) {
        out.intensity = bestWet;
    } else if (clouds) {
        const bool bad = out.badWeather;
        out = cloudsState;
        out.phase = SchedulePhase::Clouds;
        out.badWeather = bad;
    } else if (clearing) {
        const bool bad = out.badWeather;
        out = clearingState;
        out.phase = SchedulePhase::Clearing;
        out.badWeather = bad;
    }
    return out;
}

std::optional<UpcomingRain> NextRain(const RainSchedule& s, double minutes, bool onlyHappening, int horizonDays) {
    if (!s.enabled || s.slots.empty() || !std::isfinite(minutes)) return std::nullopt;
    const std::int64_t day0 = DayOf(minutes);
    const int count = std::min(static_cast<int>(s.slots.size()), kMaxSlots);
    std::optional<UpcomingRain> best;
    for (std::int64_t d = day0 - 1; d <= day0 + std::max(horizonDays, 1); ++d) {
        for (int i = 0; i < count; ++i) {
            const RainSlot& slot = s.slots[static_cast<size_t>(i)];
            if (!SlotOnDay(slot, d)) continue;
            const RainEvent e = DrawEvent(slot, i, s.seed, d);
            if ((onlyHappening && !e.happens) || e.start <= minutes) continue;
            if (best && e.start >= best->start) continue;
            UpcomingRain u;
            u.slot = i;
            u.day = d;
            u.kind = slot.kind;
            const double jitter = std::clamp(slot.startJitter, 0, kMaxJitterMinutes);
            u.nominal = e.nominal;
            u.earliest = e.nominal - jitter;
            u.latest = e.nominal + jitter;
            u.start = e.start;
            u.end = e.end;
            u.peak = e.peak;
            u.happens = e.happens;
            u.chance = std::clamp(slot.chance, 0, 100);
            best = u;
        }
    }
    return best;
}

std::optional<double> NextChange(const RainSchedule& s, double minutes, int horizonDays) {
    if (!s.enabled || s.slots.empty() || !std::isfinite(minutes)) return std::nullopt;
    const std::int64_t day0 = DayOf(minutes);
    const int count = std::min(static_cast<int>(s.slots.size()), kMaxSlots);
    std::optional<double> best;
    for (std::int64_t d = day0 - 2; d <= day0 + std::max(horizonDays, 1); ++d) {
        for (int i = 0; i < count; ++i) {
            const RainSlot& slot = s.slots[static_cast<size_t>(i)];
            if (!SlotOnDay(slot, d)) continue;
            const RainEvent e = DrawEvent(slot, i, s.seed, d);
            if (!e.happens) continue;
            const KindShape& sh = ShapeOf(slot.kind);
            for (double b : {e.start - sh.cloudsBefore, e.start, e.end, e.end + sh.clearAfter})
                if (b > minutes && (!best || b < *best)) best = b;
        }
    }
    return best;
}

// ---- the file

namespace {

struct SlotReader {
    RainSlot slot;
    bool off = false; // a value that could not be read: the slot is switched off
};

// One key of a [Slot.N] section. Returns false for an unknown key.
bool ReadSlotKey(SlotReader& r, std::string_view key, std::string_view value, const std::string& where, std::vector<std::string>& warnings) {
    auto bad = [&](const char* why) {
        warnings.push_back(std::format("{}: {}; the slot is switched off", where, why));
        r.off = true;
    };
    auto clampWarn = [&](double v, double lo, double hi) {
        const double c = std::clamp(v, lo, hi);
        if (c != v) warnings.push_back(std::format("{}: outside {}..{}, taken as {}", where, FormatFloatValue(lo), FormatFloatValue(hi), FormatFloatValue(c)));
        return c;
    };
    if (IEquals(key, "Id")) {
        if (IsHexId(Trim(value))) r.slot.id = Lower(Trim(value));
        else warnings.push_back(std::format("{}: not 1 to 16 hex digits; an id is made from the section's name", where));
    } else if (IEquals(key, "Name")) {
        r.slot.name = std::string(Trim(value)).substr(0, 64);
    } else if (IEquals(key, "Enabled")) {
        const auto b = ParseBoolValue(value);
        if (!b) bad("expected true/false");
        else r.slot.enabled = *b;
    } else if (IEquals(key, "Days")) {
        const auto d = ParseDays(value);
        if (!d) bad("not a list of days (Mon,Tue,... or All, Weekdays, Weekend)");
        else r.slot.days = *d;
    } else if (IEquals(key, "Start") || IEquals(key, "End")) {
        const auto t = ParseClockTime(value);
        if (!t) bad("not a time of day (HH:MM)");
        else (IEquals(key, "Start") ? r.slot.start : r.slot.end) = *t;
    } else if (IEquals(key, "Type")) {
        const auto k = ParseKind(value);
        if (!k) bad("not a kind of rain (Drizzle, Steady, Shower, Storm)");
        else r.slot.kind = *k;
    } else if (IEquals(key, "Intensity") || IEquals(key, "IntensityJitter")) {
        const auto v = ParseDoubleValue(value);
        if (!v || !std::isfinite(*v)) bad("expected a number");
        else if (IEquals(key, "Intensity")) r.slot.intensity = clampWarn(*v, 0.0, 1.0);
        else r.slot.intensityJitter = clampWarn(*v, 0.0, 0.5);
    } else if (IEquals(key, "StartJitter") || IEquals(key, "DurationJitter") || IEquals(key, "Chance")) {
        const auto v = ParseIntValue(value);
        if (!v) bad("expected a whole number");
        else if (IEquals(key, "Chance")) r.slot.chance = static_cast<int>(clampWarn(static_cast<double>(*v), 1.0, 100.0));
        else (IEquals(key, "StartJitter") ? r.slot.startJitter : r.slot.durationJitter) =
                 static_cast<int>(clampWarn(static_cast<double>(*v), 0.0, kMaxJitterMinutes));
    } else {
        return false;
    }
    return true;
}

} // namespace

ScheduleParse ParseSchedule(std::string_view text) {
    ScheduleParse r;
    r.seedAuto = true;
    std::vector<std::string> iniWarnings;
    const IniDocument doc = IniDocument::Parse(text, &iniWarnings);
    for (auto& w : iniWarnings) r.warnings.push_back(std::move(w));
    for (const auto& sec : doc.Sections()) {
        if (sec.name.empty()) {
            if (!sec.entries.empty()) r.warnings.push_back(std::format("lines before the first section (line {}) ignored", sec.entries.front().line));
            continue;
        }
        if (IEquals(sec.name, "Schedule")) {
            for (const auto& e : sec.entries) {
                const std::string where = std::format("[Schedule] {}={} (line {})", e.key, e.value, e.line);
                if (IEquals(e.key, "Version")) {
                    const auto v = ParseIntValue(e.value);
                    if (!v || *v < 1) r.warnings.push_back(where + ": not a version; read as version 1");
                    else if (*v > 1) r.warnings.push_back(where + ": written by a newer version of the plugin; read as version 1");
                } else if (IEquals(e.key, "Enabled")) {
                    const auto b = ParseBoolValue(e.value);
                    if (!b) r.warnings.push_back(where + ": expected true/false; the schedule stays off");
                    else r.schedule.enabled = *b;
                } else if (IEquals(e.key, "Clock")) {
                    if (IEquals(Trim(e.value), "Game")) r.schedule.clock = ScheduleClock::Game;
                    else if (IEquals(Trim(e.value), "PC")) r.schedule.clock = ScheduleClock::Pc;
                    else r.warnings.push_back(where + ": expected Game or PC; the game's clock is used");
                } else if (IEquals(e.key, "OutsideSlots")) {
                    if (IEquals(Trim(e.value), "Dry")) r.schedule.outside = OutsideSlots::Dry;
                    else if (IEquals(Trim(e.value), "Game")) r.schedule.outside = OutsideSlots::Game;
                    else r.warnings.push_back(where + ": expected Dry or Game; Dry is used");
                } else if (IEquals(e.key, "Seed")) {
                    const auto v = ParseIntValue(e.value);
                    if (IEquals(Trim(e.value), "Auto")) r.seedAuto = true;
                    else if (v && *v >= 0 && *v <= 0xFFFFFFFFll) {
                        r.schedule.seed = static_cast<std::uint32_t>(*v);
                        r.seedAuto = false;
                    } else {
                        r.warnings.push_back(where + ": expected Auto or a whole number; a new seed is drawn");
                    }
                } else {
                    r.warnings.push_back(std::format("unknown setting [Schedule] {} (line {}) ignored", e.key, e.line));
                }
            }
            continue;
        }
        if (StartsWithI(sec.name, "Slot")) {
            if (static_cast<int>(r.schedule.slots.size()) >= kMaxSlots) {
                r.warnings.push_back(std::format("[{}]: more than {} slots; this one is ignored", sec.name, kMaxSlots));
                continue;
            }
            SlotReader reader;
            for (const auto& e : sec.entries) {
                const std::string where = std::format("[{}] {}={} (line {})", sec.name, e.key, e.value, e.line);
                if (!ReadSlotKey(reader, e.key, e.value, where, r.warnings))
                    r.warnings.push_back(std::format("unknown setting [{}] {} (line {}) ignored", sec.name, e.key, e.line));
            }
            if (reader.slot.id.empty()) reader.slot.id = MakeSlotId(Fnv1a(Lower(sec.name)));
            if (reader.off) reader.slot.enabled = false;
            for (const RainSlot& other : r.schedule.slots)
                if (other.id == reader.slot.id)
                    r.warnings.push_back(std::format("[{}]: Id {} is used by another slot too; both rain on the same draws", sec.name, reader.slot.id));
            r.schedule.slots.push_back(std::move(reader.slot));
            continue;
        }
        r.warnings.push_back(std::format("unknown section [{}] ignored", sec.name));
    }
    return r;
}

std::string SerializeSchedule(const RainSchedule& s) {
    std::string out =
        "; RealisticRain - rain schedule (RealisticRainSchedule.cfg). The panel writes it; edits by hand are read again while the game runs.\n"
        "; Times are the schedule's clock: the game's (the clock on its screen) or this PC's. A slot's rain belongs to the day it starts on;\n"
        "; an End not after its Start ends the next day.\n"
        "; Slot keys: Id (stable, hex: the random spread follows it), Name (optional), Enabled, Days (Mon,Tue,... or All, Weekdays, Weekend),\n"
        ";   Start and End (HH:MM), Type (Drizzle, Steady, Shower, Storm), Intensity (the level at the peak: 0.10 drizzle, 0.30 light,\n"
        ";   0.50 moderate, 0.75 heavy, 1 storm), StartJitter and DurationJitter (+/- minutes, 0..180), IntensityJitter (+/- share, 0..0.5),\n"
        ";   Chance (percent of the days it rains at all).\n\n";
    out += "[Schedule]\n";
    out += "Version=1\n";
    out += std::format("; Master switch of the schedule (true/false)\nEnabled={}\n", s.enabled ? "true" : "false");
    out += std::format("; Game (the game's clock) or PC (this computer's clock)\nClock={}\n", s.clock == ScheduleClock::Pc ? "PC" : "Game");
    out += std::format("; Outside the slots: Dry (the plugin keeps it dry) or Game (the game's own weather decides)\nOutsideSlots={}\n",
                       s.outside == OutsideSlots::Game ? "Game" : "Dry");
    out += std::format("; Seed of the random spread (a whole number; Auto draws a new one)\nSeed={}\n", s.seed);
    int n = 0;
    for (const RainSlot& slot : s.slots) {
        out += std::format("\n[Slot.{}]\n", ++n);
        out += std::format("Id={}\n", slot.id);
        if (!slot.name.empty()) out += std::format("Name={}\n", slot.name);
        out += std::format("Enabled={}\n", slot.enabled ? "true" : "false");
        out += std::format("Days={}\n", DaysText(slot.days));
        out += std::format("Start={}\nEnd={}\n", ClockTimeText(slot.start), ClockTimeText(slot.end));
        out += std::format("Type={}\n", KindName(slot.kind));
        out += std::format("Intensity={}\n", FormatFloatValue(slot.intensity, 3));
        out += std::format("StartJitter={}\nDurationJitter={}\n", slot.startJitter, slot.durationJitter);
        out += std::format("IntensityJitter={}\n", FormatFloatValue(slot.intensityJitter, 3));
        out += std::format("Chance={}\n", slot.chance);
    }
    return out;
}

std::optional<RainSlot> ParseSlotSpec(std::string_view spec, std::string* error) {
    RainSlot slot;
    slot.id = MakeSlotId(Fnv1a(spec));
    std::vector<std::string> warnings;
    SlotReader reader;
    reader.slot = slot;
    std::string_view rest = spec;
    while (!rest.empty()) {
        const size_t space = rest.find_first_of(" \t");
        const std::string_view word = rest.substr(0, space);
        if (!word.empty()) {
            const size_t eq = word.find('=');
            if (eq == std::string_view::npos) {
                if (error) *error = std::format("'{}' is not key=value", word);
                return std::nullopt;
            }
            const std::string key = Lower(word.substr(0, eq));
            const std::string_view value = word.substr(eq + 1);
            static constexpr std::pair<const char*, const char*> kAliases[] = {
                {"id", "Id"}, {"name", "Name"}, {"on", "Enabled"}, {"enabled", "Enabled"}, {"days", "Days"}, {"start", "Start"},
                {"end", "End"}, {"type", "Type"}, {"kind", "Type"}, {"int", "Intensity"}, {"intensity", "Intensity"},
                {"jit", "StartJitter"}, {"startjitter", "StartJitter"}, {"djit", "DurationJitter"}, {"durationjitter", "DurationJitter"},
                {"ijit", "IntensityJitter"}, {"intensityjitter", "IntensityJitter"}, {"chance", "Chance"}};
            const char* fileKey = nullptr;
            for (const auto& [alias, k] : kAliases)
                if (key == alias) fileKey = k;
            if (!fileKey) {
                if (error) *error = std::format("unknown word '{}'", key);
                return std::nullopt;
            }
            ReadSlotKey(reader, fileKey, value, std::string(word), warnings);
            if (reader.off) {
                if (error) *error = warnings.empty() ? std::string("bad value") : warnings.back();
                return std::nullopt;
            }
        }
        if (space == std::string_view::npos) break;
        rest.remove_prefix(space + 1);
    }
    return reader.slot;
}

} // namespace rr::sim
