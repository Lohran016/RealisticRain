#pragma once
// Optional, read-mostly access to game state the SCS SDK does not expose (weather, camera type, wiper mode) and to
// the engine's console command executor (weather control).
//
// Everything is located at runtime by byte signatures in eurotrucks2.exe (never hard-coded addresses). Each feature
// is validated independently (unique match, consistent cross-references, sane values) and simply stays unavailable
// when its signature does not resolve - e.g. after a game update - without affecting the rest of the plugin.

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace rr {

struct GameMemoryStatus {
    bool scanned = false;
    bool console = false;       // console command executor found
    bool environment = false;   // weather/environment object (rain intensity, current weather)
    bool rainAtVehicle = false; // effective rain at the player's truck (0 in tunnels / no-weather areas)
    bool camera = false;        // active camera type
    bool wiper = false;         // wiper mode probe installed
    bool rainProfiles = false;  // the climate profiles' rain intensity (HoldBadWeatherRain)
    bool traffic = false;       // the traffic manager's global (the vehicle ahead: telemetry/engine_traffic.h)
    std::string report;         // human-readable summary for the log/panel
};

class GameMemory {
public:
    // Scans the game executable. Safe to call from a worker thread; results are published atomically.
    void Scan();
    GameMemoryStatus Status() const;

    // Must run on the game's main thread (inside an SDK callback). Returns the executor's status code.
    std::optional<int> ExecuteCommand(const std::string& line);

    // Test harness only (`enable_cheat`), game's main thread: registers the console command `cheat`, which the retail
    // build ships with its handler but never registers ("unknown command"). Found by its name and by the registration
    // routine's own message, checked, then registered as the game registers its other commands. False when anything does
    // not match (another game version): nothing is touched then.

    // Any thread. std::nullopt when unavailable or when the pointer chain is not valid right now (menus, loading).
    std::optional<float> WeatherRainIntensity() const; // environment rain intensity 0..1 (sky/weather, ignores cover)
    std::optional<float> RainAtVehicle() const;        // rain actually reaching the truck (0 in tunnels/no-weather areas)
    std::optional<float> RoadWetness() const;          // environment wetness accumulator

    // The rain of the game's bad weather held at an intensity (0..1): the game's own drops in the air, their sound, the wet
    // road - all of it the game's, at the strength the plugin's manual rain has on the glass.
    //
    // How hard it rains is not a state of the environment: every frame the game reads `rain_intensity` from the climate's
    // sun profiles (an array of floats in each profile) for the two profiles around the sun's elevation, mixes them and only
    // then writes the environment's field the plugin reads. Session 149f wrote that field itself, each frame, at 1.00,
    // 0.00 and 0.50: the game put its own 0.07 back every time, and what it lets reach the truck never moved. So the value is
    // written where the game takes it from: every profile value of the bad weather of the climate in use. What stood there is
    // remembered and put back by ReleaseBadWeatherRain, and for a climate that is no longer the one in use - only where the
    // value written is still there (memory the game has since given to something else is left alone).
    // The caller's thread (the present hook) for all three; never in multiplayer (the caller's rule).
    // Returns how many profile values hold the intensity now; 0: not available (another game version: the log says so at
    // start), or no climate right now (menus, loading).
    int HoldBadWeatherRain(float value);
    int ReleaseBadWeatherRain(); // how many values were put back
    // The game's climate of the moment as an opaque id (the address of its climate object; 0: not readable) - sim::WeatherRequest
    // follows it to ask the default climate again when the game goes back to the region's.
    std::uintptr_t ClimateId() const;
    // The game's own values of what is held now: how many, the lowest and the highest.
    struct HeldRain {
        int values = 0;
        float lo = 0.0f, hi = 0.0f;
    };
    HeldRain HeldBadWeatherRain() const;
    std::optional<int> CurrentWeather() const;         // 0 = nice, odd = bad
    std::optional<int> CameraType() const;             // 2 = interior (debug 0, behind 1, bumper 3, window 4, cabin 5 ...)
    std::optional<int> WiperMode() const;              // 0 = off, >0 = stalk position

    static constexpr int kCameraInterior = 2;

    // Where the game keeps the pointer to its game object (the environment's signature gives it; 0: not found or not scanned
    // yet), and the game's image in memory. For readers of other objects of the game (telemetry/engine_glass.h).
    std::uintptr_t CoreGlobal() const { return ready_.load() ? coreGlobal_ : 0; }
    std::uintptr_t ImageBegin() const { return imageBegin_; }
    std::uintptr_t ImageEnd() const { return imageEnd_; }
    // Where the game keeps the pointer to its traffic manager (0: not found), and its code and read-only data (a traffic actor's virtual table
    // lies in .rdata, its get_type function in .text: telemetry/engine_traffic.h).
    std::uintptr_t TrafficGlobal() const { return ready_.load() ? trafficGlobal_ : 0; }
    std::uintptr_t TextBegin() const { return textBegin_; }
    std::uintptr_t TextEnd() const { return textEnd_; }
    std::uintptr_t RdataBegin() const { return rdataBegin_; }
    std::uintptr_t RdataEnd() const { return rdataEnd_; }

private:
    bool FindConsole();
    bool FindEnvironment();
    bool FindRainAtVehicle();
    bool FindCamera();
    bool FindWiperProbe();
    bool FindRainProfiles();
    bool FindTraffic();
    std::optional<std::uintptr_t> Env() const;

    std::uintptr_t textBegin_ = 0, textEnd_ = 0, rdataBegin_ = 0, rdataEnd_ = 0, dataBegin_ = 0, dataEnd_ = 0, imageBegin_ = 0, imageEnd_ = 0;

    using CmdRunFn = int (*)(void* stringView, int queue);
    CmdRunFn cmdRun_ = nullptr;
    std::uintptr_t coreGlobal_ = 0;
    std::uintptr_t trafficGlobal_ = 0;
    std::int32_t envOffset_ = 0, rainIntensityOffset_ = 0, wetnessOffset_ = 0, currentWeatherOffset_ = 0;
    std::uintptr_t vehicleRainGlobal_ = 0;
    std::int32_t vehicleRainOffset_ = 0;
    std::uintptr_t cameraGlobal_ = 0;
    std::int32_t cameraTypeOffset_ = 0;
    std::int32_t wiperOffset_ = 0;
    // HoldBadWeatherRain: where the environment keeps its climate, the climate its nice and bad weather sets, a set its array of
    // profile indices, a profile its rain_intensity array; and what was written (address, the game's value, the value written).
    std::int32_t climateOffset_ = 0, niceSetOffset_ = 0, badSetOffset_ = 0, setIndexOffset_ = 0, rainArrayOffset_ = 0;
    struct HeldValue {
        std::uintptr_t address = 0;
        float original = 0.0f, written = 0.0f;
        bool seen = false;
    };
    std::vector<HeldValue> heldRain_;
    bool rainProfilesBroken_ = false; // values that cannot be intensities were found there once: nothing is written again

    mutable std::mutex statusMutex_;
    GameMemoryStatus status_;
    std::atomic<bool> ready_{false};
};

// Set by the wiper getter detour (the getter receives the player's truck actor).
extern std::atomic<void*> g_playerTruckActor;

} // namespace rr
