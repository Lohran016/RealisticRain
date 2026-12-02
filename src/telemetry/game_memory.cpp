#include "telemetry/game_memory.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <vector>

#include "hooks/hook_manager.h"
#include "utils/log.h"
#include "utils/pattern.h"
#include "utils/seh.h"

namespace rr {

std::atomic<void*> g_playerTruckActor{nullptr};

namespace {

// ---- signatures (verified unique in ETS2 1.61.1.9)
// Console "run one command" wrapper: bool/int fn(string_view* rcx, int queue edx=-1).
constexpr const char* kSigCmdRun = "40 53 48 81 EC ?? ?? ?? ?? 48 8B D9 83 FA FF 0F 85 ?? ?? ?? ?? 48 8B 11 33 C0 41 B0 20";
// Tail of the g_set_weather handler: 'i' flag test, then mov rcx,[core]; mov rcx,[rcx+env]; call set_weather.
constexpr const char* kSigWeatherTail = "80 39 69 75 05 45 32 C0 EB 03 41 B0 01 48 8B 0D ?? ?? ?? ?? 48 8B 89 ?? ?? ?? ?? E8 ?? ?? ?? ??";
// set_weather stores current/target weather: mov [rcx+cur],edx; mov [rcx+target],edx; test edx,edx.
constexpr const char* kSigWeatherStores = "89 91 ?? ?? ?? ?? 89 91 ?? ?? ?? ?? 85 D2";
// Environment wetness updater: mulss xmm2,[rdi+rain]; subss; mulss; addss xmm2,[rdi+wetness].
constexpr const char* kSigWetness = "F3 0F 59 97 ?? ?? ?? ?? F3 0F 5C D6 F3 41 0F 59 D1 F3 0F 58 97 ?? ?? ?? ??";
// Writer of the rain intensity that reaches the player (zeroed inside no-weather areas).
constexpr const char* kSigVehicleRain = "48 8B 0D ?? ?? ?? ?? 84 C0 75 0C 0F 2F 0D ?? ?? ?? ?? 72 03 0F 28 F1 F3 0F 11 B1 ?? ?? ?? ??";
// The environment's update calling its weather mixer: mov eax,bad_set; mov edi,nice_set; cmovne edi,eax (the current weather
// is tested 31 bytes before); mov eax,[r14+..]; add rdi,[r14+climate]; ...; lea rcx,[rdi+index_array]. Unique in Euro Truck
// Simulator 2 and American Truck Simulator 1.62.
constexpr const char* kSigWeatherSets =
    "B8 ?? ?? 00 00 BF ?? ?? 00 00 0F 45 F8 41 8B 86 ?? ?? 00 00 49 03 BE ?? ?? 00 00 89 44 24 30 4C 8B CF F3 0F 11 44 24 28 48 8D 4F ??";
// "rain_intensity", the sun profile attribute's name, between two terminators. The game's attribute table points at it; an
// attribute's record there ends with its name: {type, offset, kind, 0, name}. So the offset stands three quadwords BEFORE the
// pointer to the name, and what follows the name is the next attribute's (lightning_intensity). Checked against the game's own
// code: `low_elevation` and `high_elevation` come out at +0x14 and +0x18, the two fields the weather mixer divides by; and
// rain_intensity at +0x548, which the profile reader copies to the state's +0xC0 - the environment's rain field the plugin has
// always read. (Session 149g took the quadwords after the name, held lightning_intensity at 1.00 and 0.30, and the rain
// stayed at 0.88.)
constexpr const char* kSigRainIntensityName = "00 72 61 69 6E 5F 69 6E 74 65 6E 73 69 74 79 00";
// "is the active camera the interior camera": mov rax/rcx,[camera_manager]; cmp dword [rax/rcx+type],2.
constexpr const char* kSigCameraRax = "48 8B 05 ?? ?? ?? ?? 83 78 ?? 02";
constexpr const char* kSigCameraRcx = "48 8B 0D ?? ?? ?? ?? 83 79 ?? 02";
// Telemetry getter of truck.wipers: cmp dword [rcx+mode],0; setne al; ret.
constexpr const char* kSigWiperGetter = "83 B9 ?? ?? 00 00 00 0F 95 C0 C3";
// The game's traffic manager (traffic_u; src/telemetry/engine_traffic.h), its one global, by two signatures that must agree (reverse-engineered
// 2026-11-17 on ETS2 1.62.3.3 and ATS 1.62.2.2, each unique in both - E:\RainReal_scratch\rea\NOTES_traffic.md):
//  A: a reader of it - `mov rbx,rcx; mov rcx,[rip+G]; test rcx,rcx; je; mov rax,[rbx+..]; test rax,rax` (the public ETS2LA plugin's
//     pattern, re-checked in 1.62): G = hit + 10 + int32(hit + 6);
//  B: traffic_u's constructor storing `this` into it (`mov [rip+G],rax` followed by its virtual tables' stores): G = hit + 7 + int32(hit + 3).
constexpr const char* kSigTrafficRead = "48 8B D9 48 8B 0D ?? ?? ?? ?? 48 85 C9 74 ?? 48 8B 83 ?? ?? ?? ?? 48 85 C0";
constexpr const char* kSigTrafficCtor =
    "48 89 05 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 48 89 01 48 8D 05 ?? ?? ?? ?? 48 89 41 10 48 8D 05 ?? ?? ?? ?? 4C 89 22 4C 89 61 20";

template <class T>
std::optional<T> SafeRead(std::uintptr_t address) {
    if (address < 0x10000 || address > 0x7FFFFFFEFFFFull || (address % alignof(T)) != 0) return std::nullopt;
    T value{};
    if (!GuardedInvoke([&] { std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T)); })) return std::nullopt;
    return value;
}

template <class T>
bool SafeWrite(std::uintptr_t address, T value) {
    if (address < 0x10000 || address > 0x7FFFFFFEFFFFull || (address % alignof(T)) != 0) return false;
    return GuardedInvoke([&] { std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(T)); });
}

// The engine's array: a pointer to the elements at +8, their count at +0x10.
struct GameArray {
    std::uintptr_t data = 0;
    std::uint64_t size = 0;
};
std::optional<GameArray> ReadArray(std::uintptr_t address) {
    const auto data = SafeRead<std::uintptr_t>(address + 8);
    const auto size = SafeRead<std::uint64_t>(address + 0x10);
    if (!data || !size || !*data) return std::nullopt;
    return GameArray{*data, *size};
}

std::vector<std::uintptr_t> ScanRange(std::uintptr_t begin, std::uintptr_t end, const char* sig, std::size_t maxHits = 16) {
    std::vector<std::uintptr_t> out;
    auto p = ParseBytePattern(sig);
    if (!p || end <= begin) return out;
    for (std::size_t off : FindPattern(reinterpret_cast<const std::uint8_t*>(begin), end - begin, *p, maxHits)) out.push_back(begin + off);
    return out;
}

using WiperGetterFn = bool (*)(void* actor);
WiperGetterFn g_wiperGetterOriginal = nullptr;

bool WiperGetterDetour(void* actor) {
    g_playerTruckActor.store(actor, std::memory_order_relaxed);
    return g_wiperGetterOriginal(actor);
}

} // namespace

void GameMemory::Scan() {
    if (ready_.load()) return;
    HMODULE exe = GetModuleHandleW(nullptr);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exe);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<const std::uint8_t*>(exe) + dos->e_lfanew);
    imageBegin_ = reinterpret_cast<std::uintptr_t>(exe);
    imageEnd_ = imageBegin_ + nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        char name[9] = {};
        std::memcpy(name, sec[i].Name, 8);
        const std::uintptr_t b = imageBegin_ + sec[i].VirtualAddress;
        const std::uintptr_t e = b + sec[i].Misc.VirtualSize;
        if (std::strcmp(name, ".text") == 0) { textBegin_ = b; textEnd_ = e; }
        if (std::strcmp(name, ".rdata") == 0) { rdataBegin_ = b; rdataEnd_ = e; }
        if (std::strcmp(name, ".data") == 0) { dataBegin_ = b; dataEnd_ = e; }
    }
    GameMemoryStatus st;
    st.scanned = true;
    if (!textBegin_) {
        st.report = "no .text section found";
    } else {
        const ULONGLONG t0 = GetTickCount64();
        st.console = FindConsole();
        st.environment = FindEnvironment();
        st.rainAtVehicle = FindRainAtVehicle();
        st.camera = FindCamera();
        st.wiper = FindWiperProbe();
        st.rainProfiles = st.environment && FindRainProfiles();
        st.traffic = FindTraffic();
        st.report = std::format("console={} environment={} rainAtVehicle={} camera={} wiper={} rainProfiles={} traffic={} ({} ms)", st.console,
                                st.environment, st.rainAtVehicle, st.camera, st.wiper, st.rainProfiles, st.traffic, GetTickCount64() - t0);
    }
    LogInfo("Game memory scan: {}", st.report);
    {
        std::lock_guard lock(statusMutex_);
        status_ = st;
    }
    ready_.store(true);
}

GameMemoryStatus GameMemory::Status() const {
    std::lock_guard lock(statusMutex_);
    return status_;
}

bool GameMemory::FindTraffic() {
    const auto reads = ScanRange(textBegin_, textEnd_, kSigTrafficRead);
    const auto ctors = ScanRange(textBegin_, textEnd_, kSigTrafficCtor);
    if (reads.size() != 1 || ctors.size() != 1) {
        LogWarn("Traffic manager signatures: {} and {} matches (expected 1 and 1) - the vehicle ahead is not read from the game (another game version)",
                reads.size(), ctors.size());
        return false;
    }
    const std::uintptr_t a = ResolveRipRelative(reinterpret_cast<const std::uint8_t*>(reads[0]) + 3, 3, 7);
    const std::uintptr_t b = ResolveRipRelative(reinterpret_cast<const std::uint8_t*>(ctors[0]), 3, 7);
    if (a != b || a < dataBegin_ || a >= dataEnd_) {
        LogWarn("Traffic manager signatures disagree (exe+{:#x} and exe+{:#x}) - the vehicle ahead is not read from the game", a - imageBegin_,
                b - imageBegin_);
        return false;
    }
    trafficGlobal_ = a;
    LogInfo("Traffic manager: its global at exe+{:#x}", a - imageBegin_);
    return true;
}

bool GameMemory::FindConsole() {
    const auto hits = ScanRange(textBegin_, textEnd_, kSigCmdRun);
    if (hits.size() != 1) {
        LogWarn("Console executor signature: {} matches (expected 1) - weather control disabled", hits.size());
        return false;
    }
    cmdRun_ = reinterpret_cast<CmdRunFn>(hits[0]);
    LogInfo("Console executor at exe+{:#x}", hits[0] - imageBegin_);
    return true;
}

bool GameMemory::FindEnvironment() {
    const auto tail = ScanRange(textBegin_, textEnd_, kSigWeatherTail);
    if (tail.size() != 1) {
        LogWarn("g_set_weather handler signature: {} matches - weather reading disabled", tail.size());
        return false;
    }
    // Everything is decoded into locals and stored only once all of it checks out: a half-found environment (another game
    // version) left the global set with the field offsets at 0, and the readers took a random value for the game's rain.
    const auto* p = reinterpret_cast<const std::uint8_t*>(tail[0]);
    const std::uintptr_t core = ResolveRipRelative(p + 13, 3, 7);
    const std::int32_t env = ReadI32(p + 23);
    const std::uintptr_t setWeather = ResolveRipRelative(p + 27, 1, 5);
    if (core < imageBegin_ || core >= imageEnd_ || env <= 0 || env > 0x10000 || setWeather < textBegin_ || setWeather >= textEnd_) {
        LogWarn("g_set_weather handler decoded to implausible values; weather reading disabled");
        return false;
    }
    const auto stores = ScanRange(setWeather, setWeather + 0x200, kSigWeatherStores, 2);
    const auto wet = ScanRange(textBegin_, textEnd_, kSigWetness);
    if (stores.size() != 1 || wet.size() != 1) {
        LogWarn("Environment field signatures: stores={} wetness={} - weather reading disabled", stores.size(), wet.size());
        return false;
    }
    currentWeatherOffset_ = ReadI32(reinterpret_cast<const std::uint8_t*>(stores[0]) + 2);
    rainIntensityOffset_ = ReadI32(reinterpret_cast<const std::uint8_t*>(wet[0]) + 4);
    wetnessOffset_ = ReadI32(reinterpret_cast<const std::uint8_t*>(wet[0]) + 21);
    envOffset_ = env;
    coreGlobal_ = core; // last: the readers check it
    LogInfo("Environment: core=exe+{:#x} env=+{:#x} weather=+{:#x} rain=+{:#x} wetness=+{:#x}", coreGlobal_ - imageBegin_, envOffset_,
            currentWeatherOffset_, rainIntensityOffset_, wetnessOffset_);
    return true;
}

bool GameMemory::FindRainProfiles() {
    const auto site = ScanRange(textBegin_, textEnd_, kSigWeatherSets, 2);
    const auto name = ScanRange(rdataBegin_, rdataEnd_, kSigRainIntensityName, 2);
    if (site.size() != 1 || name.size() != 1) {
        LogWarn("Weather set signature: {} matches, the profile attribute's name: {} - the game's rain keeps its own intensity", site.size(),
                name.size());
        return false;
    }
    const auto* p = reinterpret_cast<const std::uint8_t*>(site[0]);
    const std::int32_t bad = ReadI32(p + 1), nice = ReadI32(p + 6), climate = ReadI32(p + 23);
    const std::int32_t index = p[43];
    // The same environment as the weather's: its current weather is tested just before (cmp dword [r14+weather],0).
    bool sameEnvironment = false;
    for (int back = 8; back <= 48 && !sameEnvironment; ++back) sameEnvironment = ReadI32(p - back) == currentWeatherOffset_;
    // The attribute table's record: {type, offset, kind, 0, name}. One pointer to the name in the image's data.
    const std::uintptr_t text = name[0] + 1;
    std::uintptr_t entry = 0;
    int entries = 0;
    auto find = [&](std::uintptr_t begin, std::uintptr_t end) {
        GuardedInvoke([&] {
            for (std::uintptr_t a = (begin + 7) & ~std::uintptr_t{7}; a + 8 <= end; a += 8)
                if (*reinterpret_cast<const std::uintptr_t*>(a) == text) {
                    entry = a;
                    ++entries;
                }
        });
    };
    find(dataBegin_, dataEnd_);
    find(rdataBegin_, rdataEnd_);
    const auto offset = entries == 1 ? SafeRead<std::uint64_t>(entry - 0x18) : std::nullopt;
    const auto kind = entries == 1 ? SafeRead<std::uint64_t>(entry - 0x10) : std::nullopt;
    if (!sameEnvironment || nice <= 0 || bad <= nice || bad > 0x1000 || climate <= 0 || climate > 0x10000 || index <= 0 || index >= bad - nice ||
        !offset || *offset < 0x40 || *offset > 0x4000 || (*offset % 8) != 0 || !kind || *kind != 6) {
        LogWarn("Weather sets decoded to implausible values (environment {}, sets +{:#x}/+{:#x}, climate +{:#x}, indices +{:#x}, attribute entries "
                "{}) - the game's rain keeps its own intensity",
                sameEnvironment, nice, bad, climate, index, entries);
        return false;
    }
    niceSetOffset_ = nice;
    badSetOffset_ = bad;
    setIndexOffset_ = index;
    rainArrayOffset_ = static_cast<std::int32_t>(*offset);
    climateOffset_ = climate; // last: HoldBadWeatherRain checks it
    LogInfo("Rain profiles: climate=+{:#x} bad set=+{:#x} (nice +{:#x}) indices=+{:#x} rain_intensity=+{:#x}", climateOffset_, badSetOffset_,
            niceSetOffset_, setIndexOffset_, rainArrayOffset_);
    return true;
}

bool GameMemory::FindRainAtVehicle() {
    const auto hits = ScanRange(textBegin_, textEnd_, kSigVehicleRain);
    if (hits.size() != 1) {
        LogWarn("Vehicle rain signature: {} matches - tunnel/no-weather detection from the game disabled", hits.size());
        return false;
    }
    const auto* p = reinterpret_cast<const std::uint8_t*>(hits[0]);
    const std::uintptr_t global = ResolveRipRelative(p, 3, 7);
    const std::int32_t offset = ReadI32(p + 27);
    if (global < imageBegin_ || global >= imageEnd_ || offset <= 0 || offset > 0x10000) return false;
    vehicleRainOffset_ = offset;
    vehicleRainGlobal_ = global; // last: the readers check it
    LogInfo("Vehicle rain: global=exe+{:#x} field=+{:#x}", vehicleRainGlobal_ - imageBegin_, vehicleRainOffset_);
    return true;
}

bool GameMemory::FindCamera() {
    // Several independent code sites compare the active camera type with 2 (interior). They must all agree on the
    // camera-manager global and on the field offset.
    std::uintptr_t global = 0;
    std::int32_t offset = -1;
    int agree = 0, disagree = 0;
    auto consider = [&](const char* sig) {
        for (std::uintptr_t h : ScanRange(textBegin_, textEnd_, sig)) {
            const auto* p = reinterpret_cast<const std::uint8_t*>(h);
            const std::uintptr_t g = ResolveRipRelative(p, 3, 7);
            const std::int32_t off = p[9];
            if (global == 0) { global = g; offset = off; }
            if (g == global && off == offset) ++agree; else ++disagree;
        }
    };
    consider(kSigCameraRax);
    consider(kSigCameraRcx);
    if (agree < 2 || disagree > 0 || global < imageBegin_ || global >= imageEnd_) {
        LogWarn("Camera type signatures: {} agreeing / {} conflicting sites - camera detection falls back to depth heuristics", agree, disagree);
        return false;
    }
    cameraGlobal_ = global;
    cameraTypeOffset_ = offset;
    LogInfo("Camera manager: global=exe+{:#x} type=+{:#x} ({} sites)", cameraGlobal_ - imageBegin_, cameraTypeOffset_, agree);
    return true;
}

bool GameMemory::FindWiperProbe() {
    // Anchor on the channel name string: the SDK registration loads the getter with `lea rax,[rip+getter]` a few
    // bytes before `lea rax,[rip+"truck.wipers"]`.
    static const char kName[] = "truck.wipers";
    std::uintptr_t str = 0;
    for (std::uintptr_t p = rdataBegin_; p + sizeof(kName) <= rdataEnd_; ++p) {
        p = reinterpret_cast<std::uintptr_t>(std::memchr(reinterpret_cast<const void*>(p), 't', rdataEnd_ - p));
        if (!p) break;
        if (std::memcmp(reinterpret_cast<const void*>(p), kName, sizeof(kName)) == 0 && *reinterpret_cast<const char*>(p - 1) == '\0') {
            str = p;
            break;
        }
    }
    if (!str) {
        LogWarn("'truck.wipers' string not found - wiper mode unavailable (on/off still comes from telemetry)");
        return false;
    }
    void* getter = nullptr;
    for (std::uintptr_t h : ScanRange(textBegin_, textEnd_, "48 8D 05 ?? ?? ?? ??", 1u << 20)) {
        if (ResolveRipRelative(reinterpret_cast<const std::uint8_t*>(h), 3, 7) != str) continue;
        // Look back up to 0x30 bytes for the getter load.
        for (std::uintptr_t q = h - 7; q + 0x30 >= h && q > textBegin_; --q) {
            const auto* b = reinterpret_cast<const std::uint8_t*>(q);
            if (b[0] == 0x48 && b[1] == 0x8D && b[2] == 0x05) {
                const std::uintptr_t fn = ResolveRipRelative(b, 3, 7);
                if (fn >= textBegin_ && fn < textEnd_ && !ScanRange(fn, fn + 11, kSigWiperGetter, 1).empty()) {
                    getter = reinterpret_cast<void*>(fn);
                    break;
                }
            }
        }
        if (getter) break;
    }
    if (!getter) {
        LogWarn("Wiper getter not located - wiper mode unavailable");
        return false;
    }
    wiperOffset_ = ReadI32(static_cast<const std::uint8_t*>(getter) + 2);
    if (!hooks::Install(getter, reinterpret_cast<void*>(&WiperGetterDetour), reinterpret_cast<void**>(&g_wiperGetterOriginal),
                        "game::truck_wipers_getter")) {
        return false;
    }
    LogInfo("Wiper mode probe: getter=exe+{:#x} field=+{:#x}", reinterpret_cast<std::uintptr_t>(getter) - imageBegin_, wiperOffset_);
    return true;
}

std::optional<std::uintptr_t> GameMemory::Env() const {
    if (!coreGlobal_) return std::nullopt;
    const auto core = SafeRead<std::uintptr_t>(coreGlobal_);
    if (!core || !*core) return std::nullopt;
    const auto env = SafeRead<std::uintptr_t>(*core + static_cast<std::uintptr_t>(envOffset_));
    if (!env || !*env) return std::nullopt;
    return *env;
}

std::optional<int> GameMemory::ExecuteCommand(const std::string& line) {
    if (!cmdRun_) return std::nullopt;
    // The executor takes a string view whose first field points at a NUL-terminated command line (that is how the
    // game's own exec/autoexec code calls it). A writable copy is passed because the tokenizer may edit it.
    std::vector<char> buffer(line.begin(), line.end());
    buffer.push_back('\0');
    struct StringView {
        const char* text;
        std::uint64_t reserved[3];
    } view{buffer.data(), {0, 0, 0}};
    int result = 0;
    unsigned long code = 0;
    if (!GuardedInvoke([&] { result = cmdRun_(&view, -1); }, &code)) {
        LogError("Console command '{}' raised exception {:#010x}; console bridge disabled", line, code);
        cmdRun_ = nullptr;
        return std::nullopt;
    }
    LogInfo("Console command '{}' -> {}", line, result);
    return result;
}

std::optional<float> GameMemory::WeatherRainIntensity() const {
    const auto env = Env();
    if (!env) return std::nullopt;
    const auto v = SafeRead<float>(*env + static_cast<std::uintptr_t>(rainIntensityOffset_));
    if (!v || !std::isfinite(*v) || *v < -0.01f || *v > 1.5f) return std::nullopt;
    return *v;
}

int GameMemory::HoldBadWeatherRain(float value) {
    if (!climateOffset_ || rainProfilesBroken_ || !std::isfinite(value)) return 0;
    const auto env = Env();
    if (!env) return 0;
    const auto climate = SafeRead<std::uintptr_t>(*env + static_cast<std::uintptr_t>(climateOffset_));
    if (!climate || !*climate) return 0;
    const std::uintptr_t set = *climate + static_cast<std::uintptr_t>(badSetOffset_);
    const auto profiles = ReadArray(set);
    const auto indices = ReadArray(set + static_cast<std::uintptr_t>(setIndexOffset_));
    if (!profiles || !indices || profiles->size == 0 || profiles->size > 256 || indices->size < profiles->size) return 0;
    const float v = std::clamp(value, 0.0f, 1.0f);
    for (HeldValue& h : heldRain_) h.seen = false;
    int held = 0;
    for (std::uint64_t k = 0; k < profiles->size; ++k) {
        const auto profile = SafeRead<std::uintptr_t>(profiles->data + 8 * k);
        const auto index = SafeRead<std::uint32_t>(indices->data + 8 * k);
        if (!profile || !*profile || !index) continue;
        const auto rain = ReadArray(*profile + static_cast<std::uintptr_t>(rainArrayOffset_));
        if (!rain || *index >= rain->size || rain->size > 4096) continue;
        const std::uintptr_t address = rain->data + 4 * static_cast<std::uintptr_t>(*index);
        const auto now = SafeRead<float>(address);
        if (!now) continue;
        if (!std::isfinite(*now) || *now < 0.0f || *now > 1.5f) {
            // Not an intensity: this is not the structure it was taken for. Everything is put back and nothing written again.
            LogWarn("Rain profiles: a value of {} where an intensity should be (profile {} of {}) - the game's rain keeps its own intensity", *now, k,
                    profiles->size);
            rainProfilesBroken_ = true;
            ReleaseBadWeatherRain();
            return 0;
        }
        HeldValue* h = nullptr;
        for (HeldValue& e : heldRain_)
            if (e.address == address) h = &e;
        if (!h) {
            heldRain_.push_back(HeldValue{address, *now, *now, false});
            h = &heldRain_.back();
        } else if (*now != h->written) {
            h->original = *now; // the game wrote it anew (its data loaded again): that is its value now
        }
        if (*now != v && !SafeWrite(address, v)) continue;
        h->written = v;
        h->seen = true;
        ++held;
    }
    // What belongs to another climate now (or is no longer reachable): put back where the value written still stands, and let go.
    for (std::size_t i = 0; i < heldRain_.size();) {
        HeldValue& h = heldRain_[i];
        if (h.seen) {
            ++i;
            continue;
        }
        const auto now = SafeRead<float>(h.address);
        if (now && *now == h.written) SafeWrite(h.address, h.original);
        heldRain_.erase(heldRain_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    return held;
}

std::uintptr_t GameMemory::ClimateId() const {
    if (!climateOffset_ || rainProfilesBroken_) return 0;
    const auto env = Env();
    if (!env) return 0;
    const auto climate = SafeRead<std::uintptr_t>(*env + static_cast<std::uintptr_t>(climateOffset_));
    return climate ? *climate : 0;
}

int GameMemory::ReleaseBadWeatherRain() {
    int back = 0;
    for (const HeldValue& h : heldRain_) {
        const auto now = SafeRead<float>(h.address);
        if (now && *now == h.written && SafeWrite(h.address, h.original)) ++back;
    }
    heldRain_.clear();
    return back;
}

GameMemory::HeldRain GameMemory::HeldBadWeatherRain() const {
    HeldRain r;
    for (const HeldValue& h : heldRain_) {
        r.lo = r.values == 0 ? h.original : std::min(r.lo, h.original);
        r.hi = r.values == 0 ? h.original : std::max(r.hi, h.original);
        ++r.values;
    }
    return r;
}

std::optional<float> GameMemory::RoadWetness() const {
    const auto env = Env();
    if (!env) return std::nullopt;
    const auto v = SafeRead<float>(*env + static_cast<std::uintptr_t>(wetnessOffset_));
    if (!v || !std::isfinite(*v) || *v < -0.01f || *v > 2.0f) return std::nullopt;
    return *v;
}

std::optional<int> GameMemory::CurrentWeather() const {
    const auto env = Env();
    if (!env) return std::nullopt;
    const auto v = SafeRead<std::int32_t>(*env + static_cast<std::uintptr_t>(currentWeatherOffset_));
    if (!v || *v < 0 || *v > 64) return std::nullopt;
    return *v;
}

std::optional<float> GameMemory::RainAtVehicle() const {
    if (!vehicleRainGlobal_) return std::nullopt;
    const auto obj = SafeRead<std::uintptr_t>(vehicleRainGlobal_);
    if (!obj || !*obj) return std::nullopt;
    const auto v = SafeRead<float>(*obj + static_cast<std::uintptr_t>(vehicleRainOffset_));
    if (!v || !std::isfinite(*v) || *v < -0.01f || *v > 1.5f) return std::nullopt;
    return *v;
}

std::optional<int> GameMemory::CameraType() const {
    if (!cameraGlobal_) return std::nullopt;
    const auto mgr = SafeRead<std::uintptr_t>(cameraGlobal_);
    if (!mgr || !*mgr) return std::nullopt;
    const auto t = SafeRead<std::int32_t>(*mgr + static_cast<std::uintptr_t>(cameraTypeOffset_));
    if (!t || *t < 0 || *t > 32) return std::nullopt;
    return *t;
}

std::optional<int> GameMemory::WiperMode() const {
    void* actor = g_playerTruckActor.load(std::memory_order_relaxed);
    if (!actor || !wiperOffset_) return std::nullopt;
    const auto m = SafeRead<std::int32_t>(reinterpret_cast<std::uintptr_t>(actor) + static_cast<std::uintptr_t>(wiperOffset_));
    if (!m || *m < 0 || *m > 8) return std::nullopt;
    return *m;
}

} // namespace rr
