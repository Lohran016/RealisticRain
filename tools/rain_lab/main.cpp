// rain_lab: offline test bench for the GPU rain system.
//
// Runs the exact RainSystem the plugin uses on a real D3D11 device, compositing onto a background screenshot with
// synthetic telemetry and scripted scenarios (parked, highway, crosswind, braking, wipers, tunnel, rain stopping...).
// Writes PNG snapshots, a per-frame statistics CSV, drop dumps and measured GPU timings, so the look and the physics
// can be inspected and tuned without restarting the game. The game itself is not involved: whatever needs the game
// (depth buffer, projection, telemetry, weather) is synthesised here and still has to be validated in game.
//
//   rain_lab --bg <image> --out <dir> [--mask <png>] [--scenario <name>|all] [--size WxH] [--quality <name>]
//            [--seed <n>] [--pitch <deg>] [--vfov <deg>] [--fps <sim rate>] [--debug-views[-all]] [--dump-shots] [--dump-wipe] [--dump-sheet]
//            [--dump-surface <t1,t2,...>] [--shots <a,b,start:end:step,...>]
//            [--no-streaks] [--sheet-shed <mm>] [--road-mm <mm>] [--wipe-hold] [--wipe-no-spill]
//            [--wear-modes <bits>] [--wear-veil <0..1>] [--dump-traces] [--dump-micro] [--dump-fx]
//            [--set Section.Key=value]... [--record start,end,fps]...
//            [--list]
//   rain_lab --calib <dump_calib file>
//   rain_lab --wiper-samples <dump_wiper file> [--stability-report [--apply-gap <samples>]]
//
// --mask: white where the scene is seen THROUGH the windshield, black for cabin parts in front of it (dashboard,
// pillars, mirrors, HUD). It becomes a synthetic reversed-Z depth buffer, which exercises the depth test of the composite.
// Without it the synthetic depth is the scene at --world-depth everywhere (the composite needs a depth to draw).

#include <DirectXPackedVector.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <deque>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <sstream>
#include <vector>

#include "common/sheet_surface.hlsli"
#include "config/config.h"
#include "core/runtime_stats.h"
#include "game/game_state.h"
#include "graphics/rain_system.h"
#include "audio/air_voice.h"
#include "simulation/glass_calibration.h"
#include "simulation/rain_model.h"
#include "simulation/spray_model.h"
#include "simulation/wiper_tracking.h"
#include "telemetry/game_memory.h"
#include "utils/log.h"

using Microsoft::WRL::ComPtr;
using namespace rr;

namespace {

struct Image {
    UINT width = 0, height = 0;
    std::vector<std::uint8_t> bgra;
};

// Decodes any WIC-supported image, resized to width x height (0 = keep), as BGRA8.
bool LoadImageFile(const std::filesystem::path& file, UINT width, UINT height, Image& out) {
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) ||
        FAILED(f->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)))
        return false;
    UINT w0 = 0, h0 = 0;
    frame->GetSize(&w0, &h0);
    if (width == 0 || height == 0) {
        width = w0;
        height = h0;
    }
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(f->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(frame.Get(), width, height, WICBitmapInterpolationModeFant)) ||
        FAILED(f->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;
    out.width = width;
    out.height = height;
    out.bgra.resize(static_cast<size_t>(width) * height * 4);
    return SUCCEEDED(conv->CopyPixels(nullptr, width * 4, static_cast<UINT>(out.bgra.size()), out.bgra.data()));
}

struct Recording {
    double start, end, fps;
};

struct Scenario {
    const char* name;
    const char* description;
    double duration;
    std::vector<double> shots;
    std::vector<Recording> recordings;
    std::function<void(double t, SimOverrides& o)> control;
    double rake = 0.0; // the windshield's rake from vertical (deg) for this scenario; 0: the configuration's
};

// Speed profile of a stop: v0 until t0, then constant deceleration `decel` (m/s^2) down to zero.
double Braking(double t, double v0Kmh, double t0, double decel) {
    if (t < t0) return v0Kmh;
    return std::max(0.0, v0Kmh - decel * 3.6 * (t - t0));
}

std::vector<Scenario> Scenarios() {
    std::vector<Scenario> s;
    // The synthetic truck faces north. Parked scenarios set a light breeze explicitly: with the default wind (from the
    // south-west) the windshield would be on the sheltered side, which "parked_lee" shows on purpose.
    s.push_back({"parked", "Parked, moderate rain (0.5), light breeze toward the windshield, wipers off", 60.0, {3, 8, 15, 30, 60}, {},
                 [](double, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                     o.windSpeed = 1.0;
                     o.windFromDeg = 0.0;
                 }});
    s.push_back({"parked_lee", "Parked, moderate rain (0.5), 4 m/s wind from behind (sheltered windshield)", 40.0, {15, 40}, {},
                 [](double, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                     o.windSpeed = 4.0;
                     o.windFromDeg = 180.0;
                 }});
    s.push_back({"drizzle", "Drizzle (0.12) at 40 km/h", 45.0, {10, 25, 45}, {}, [](double, SimOverrides& o) {
                     o.speedKmh = 40.0;
                     o.rainIntensity = 0.12;
                     o.wiperMode = 0;
                 }});
    s.push_back({"city50", "50 km/h, moderate rain (0.5)", 40.0, {10, 20, 40}, {}, [](double, SimOverrides& o) {
                     o.speedKmh = 50.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                 }});
    s.push_back({"road90", "90 km/h, moderate rain (0.5)", 40.0, {10, 20, 40}, {{36.0, 38.0, 15.0}}, [](double, SimOverrides& o) {
                     o.speedKmh = 90.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                 }});
    s.push_back({"highway120", "120 km/h, heavy rain (0.75)", 30.0, {10, 20, 30}, {}, [](double, SimOverrides& o) {
                     o.speedKmh = 120.0;
                     o.rainIntensity = 0.75;
                     o.wiperMode = 0;
                 }});
    s.push_back({"crosswind", "60 km/h, 14 m/s wind from the left (west, truck heading north)", 30.0, {10, 20, 30}, {},
                 [](double, SimOverrides& o) {
                     o.speedKmh = 60.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                     o.windSpeed = 14.0;
                     o.windFromDeg = 270.0;
                 }});
    s.push_back({"curve", "60 km/h, then a right-hand curve (3 m/s2 lateral) from 15 s", 30.0, {15, 22, 30}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 60.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                     o.lateralAccel = t >= 15.0 ? 3.0 : 0.0;
                 }});
    s.push_back({"braking", "80 km/h, hard braking (6 m/s2) from 20 s to a stop", 30.0, {19.9, 21, 23, 24, 30}, {{19.5, 24.5, 10.0}},
                 [](double t, SimOverrides& o) {
                     const double v = Braking(t, 80.0, 20.0, 6.0);
                     o.speedKmh = v;
                     o.longitudinalAccel = (t >= 20.0 && v > 0.0) ? -6.0 : 0.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                 }});
    s.push_back({"accel", "Parked 20 s, then hard acceleration (2 m/s2) to 90 km/h", 40.0, {20, 25, 30, 40}, {}, [](double t, SimOverrides& o) {
                     const double v = t < 20.0 ? 0.0 : std::min(90.0, 2.0 * 3.6 * (t - 20.0));
                     o.speedKmh = v;
                     o.longitudinalAccel = (t >= 20.0 && v < 90.0) ? 2.0 : 0.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                 }});
    s.push_back({"wipers", "60 km/h heavy rain (0.7): wipers off, slow from 12 s, fast from 26 s", 36.0, {11.9, 12.6, 13.3, 16, 25.9, 27, 36},
                 {{12.0, 16.0, 20.0}, {30.0, 33.0, 20.0}}, [](double t, SimOverrides& o) {
                     o.speedKmh = 60.0;
                     o.rainIntensity = 0.7;
                     o.wiperMode = t < 12.0 ? 0 : (t < 26.0 ? 2 : 3);
                 }});
    s.push_back({"wipers_storm", "120 km/h storm (1.0), 14 m/s crosswind; wipers fast from 4 s (the blades must hold the water)", 12.0,
                 {8.0, 8.1, 8.2, 8.3, 8.4, 8.5, 8.6, 8.7, 8.8, 8.9, 9.0, 9.1, 9.2, 9.3, 9.4, 9.5}, {{8.0, 10.0, 20.0}},
                 [](double t, SimOverrides& o) {
                     o.speedKmh = 120.0;
                     o.rainIntensity = 1.0;
                     o.windSpeed = 14.0;
                     o.windFromDeg = 270.0;
                     o.wiperMode = t < 4.0 ? 0 : 3;
                 }});
    // The water a slow blade lays at the top of its stroke in light rain (the player's case, 2026-10-29: game rain 0.23,
    // slow wipers): tops at 7, 9, 11, 13, 15 s; shots 0.3 and 0.6 s after each, while that line is out in the open.
    s.push_back({"wipers_light", "40 km/h light rain (0.25), wipers slow from 6 s: the line laid at the top of each stroke", 16.0,
                 {7.3, 7.6, 9.3, 9.6, 11.3, 11.6, 13.3, 13.6, 15.3, 15.6}, {{10.8, 13.0, 20.0}}, [](double t, SimOverrides& o) {
                     o.speedKmh = 40.0;
                     o.rainIntensity = 0.25;
                     o.wiperMode = t < 6.0 ? 0 : 2;
                 }});
    // What the blades leave at the ends of their stroke in moderate rain while driving (2026-10-29: "quando o parabrisa
    // coleta muita água, elas formam esse blob que vai descendo", and water the air holds at the corners "do nada cai de
    // uma vez"): slow wipers from 4 s, the drops dumped every 0.1 s from 12 to 18 s to follow each body of water.
    s.push_back({"wipers_blobs", "60 km/h moderate rain (0.6), wipers slow from 4 s: what the stroke ends leave and how it runs", 18.0,
                 [] {
                     std::vector<double> v;
                     for (int k = 0; k <= 60; ++k) v.push_back(12.0 + 0.1 * k);
                     return v;
                 }(),
                 {{12.0, 18.0, 20.0}}, [](double t, SimOverrides& o) {
                     o.speedKmh = 60.0;
                     o.rainIntensity = 0.6;
                     o.wiperMode = t < 4.0 ? 0 : 2;
                 }});
    // The lines the blades' rubber leaves (the design notes): drizzle parked with intermittent wipers (2 s
    // strokes, 2 s rest: parked again at 8, 12, 16, 20, 24 and 28 s), moderate rain in town with slow wipers (parked at every
    // even second, at the top at every odd one) and a storm on the road with fast wipers (parked at every second). Shots right
    // after a pass and later, every 0.1 s over a stretch for the Wipe view.
    s.push_back({"streaks_drizzle_0_int", "Parked, drizzle (0.12), wipers intermittent from 6 s: the lines and lace between strokes", 30.0,
                 {16.0, 16.3, 17.0, 18.0, 19.9, 20.0, 20.3, 21.0, 22.0, 23.9, 24.0}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 0.12;
                     o.windSpeed = 1.0;
                     o.windFromDeg = 0.0;
                     o.wiperMode = t < 6.0 ? 0 : 1;
                 }});
    s.push_back({"streaks_moderate_50_slow", "50 km/h moderate rain (0.5), wipers slow from 6 s", 22.0,
                 {16.0, 16.3, 16.6, 17.0, 17.5, 18.0, 18.3, 19.0, 20.0}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 50.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = t < 6.0 ? 0 : 2;
                 }});
    s.push_back({"streaks_storm_90_fast", "90 km/h heavy rain (0.9), wipers fast from 4 s", 16.0,
                 {12.0, 12.1, 12.2, 12.3, 12.5, 12.8, 13.0, 14.0, 15.0}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 90.0;
                     o.rainIntensity = 0.9;
                     o.wiperMode = t < 4.0 ? 0 : 3;
                 }});
    // A worn cabin's blades (src/simulation/blade_wear.h): the same rain at five wears of the cabin (0 repaired .. 1), the
    // rain and its seed alike, so only the blades differ. Drizzle parked with intermittent wipers (near-dry glass: the hops) and a
    // storm at 90 km/h with fast wipers (the film, the lines, the tip lifting off).
    struct WearCase {
        const char *drizzle, *storm;
        double wear;
    };
    static constexpr WearCase kWear[] = {{"wear_drizzle_000", "wear_storm_000", 0.0},  {"wear_drizzle_010", "wear_storm_010", 0.1},
                                         {"wear_drizzle_025", "wear_storm_025", 0.25}, {"wear_drizzle_050", "wear_storm_050", 0.5},
                                         {"wear_drizzle_075", "wear_storm_075", 0.75}, {"wear_drizzle_100", "wear_storm_100", 1.0}};
    for (const WearCase& wc : kWear) {
        const double wear = wc.wear;
        s.push_back({wc.drizzle, "Parked, drizzle (0.12), wipers intermittent from 6 s, cabin wear as named (0 .. 1)", 24.0,
                     {16.0, 16.3, 17.0, 18.0, 19.9, 20.0, 20.3, 21.0, 23.9}, {}, [wear](double t, SimOverrides& o) {
                         o.speedKmh = 0.0;
                         o.rainIntensity = 0.12;
                         o.windSpeed = 1.0;
                         o.windFromDeg = 0.0;
                         o.wiperMode = t < 6.0 ? 0 : 1;
                         o.cabinWear = wear;
                     }});
        s.push_back({wc.storm, "90 km/h heavy rain (0.85), wipers fast from 4 s, cabin wear as named (0 .. 1)", 16.0,
                     {12.0, 12.1, 12.2, 12.3, 12.5, 12.8, 13.0, 14.0, 15.0}, {}, [wear](double t, SimOverrides& o) {
                         o.speedKmh = 90.0;
                         o.rainIntensity = 0.85;
                         o.wiperMode = t < 4.0 ? 0 : 3;
                         o.cabinWear = wear;
                     }});
    }
    // The reference water's worn blades (round 10, shaders/common/fxw_wear.hlsli) at three wears of the cabin: drizzle at 60 km/h
    // with slow wipers (2 s a cycle from 4 s: at the top at every odd second) shot every 0.1 s over one up stroke and after it (the
    // chatter ladder on near-dry glass, the film clearing, the rivulets beading; --shots a:b:0.05 for finer); moderate rain at 90 km/h with slow wipers for the
    // night picture (rain_lab --bg ...cab_bg_night.png: the film's glare and the droplets' halo around the lamps), shot 0.2 to 2 s after
    // the top at 11 s; heavy-ish rain at 120 km/h with fast wipers (the tip lifting off over the upper sweep).
    struct WearCase2 {
        const char *drizzle60, *night, *ats120;
        double wear;
    };
    static constexpr WearCase2 kWear2[] = {{"wear_drizzle60_000", "wear_night_000", "wear_ats120_000", 0.0},
                                           {"wear_drizzle60_050", "wear_night_050", "wear_ats120_050", 0.5},
                                           {"wear_drizzle60_100", "wear_night_100", "wear_ats120_100", 1.0}};
    for (const WearCase2& wc : kWear2) {
        const double wear = wc.wear;
        s.push_back({wc.drizzle60, "60 km/h drizzle (0.12), wipers slow from 4 s, cabin wear as named: one up stroke every 0.1 s and after", 14.0,
                     [] {
                         std::vector<double> v;
                         for (int k = 0; k <= 10; ++k) v.push_back(10.0 + 0.1 * k);
                         for (double x : {11.3, 11.5, 12.0, 12.5, 13.0, 13.9}) v.push_back(x);
                         return v;
                     }(),
                     {}, [wear](double t, SimOverrides& o) {
                         o.speedKmh = 60.0;
                         o.rainIntensity = 0.12;
                         o.wiperMode = t < 4.0 ? 0 : 2;
                         o.cabinWear = wear;
                     }});
        s.push_back({wc.night, "90 km/h moderate rain (0.5), wipers slow from 4 s, cabin wear as named (for the night picture)", 14.0,
                     {10.8, 11.0, 11.2, 11.5, 12.0, 12.5, 13.0, 13.9}, {}, [wear](double t, SimOverrides& o) {
                         o.speedKmh = 90.0;
                         o.rainIntensity = 0.5;
                         o.wiperMode = t < 4.0 ? 0 : 2;
                         o.cabinWear = wear;
                     }});
        s.push_back({wc.ats120, "120 km/h rain (0.5), wipers fast from 4 s, cabin wear as named (the tip lifting off at speed)", 12.0,
                     {8.0, 8.2, 8.4, 8.6, 8.8, 9.0, 10.0, 11.9}, {}, [wear](double t, SimOverrides& o) {
                         o.speedKmh = 120.0;
                         o.rainIntensity = 0.5;
                         o.wiperMode = t < 4.0 ? 0 : 3;
                         o.cabinWear = wear;
                     }});
    }
    // A vehicle coming the other way in heavy rain (src/simulation/spray_model.h): sent 150 m ahead at 8 s on the left lane,
    // 3.7 m across, so its front meets the windshield at 8 + 150 / closing speed; the same rain without it as the control.
    // Wipers off: the water it throws stays to be seen (spray_truck_80_wipers: with the fast wipers).
    // The road holds the water its rain leaves on it after a while (sim::RoadWater's steady state: 0.55 mm in the wheel tracks at
    // 0.85, the texture's 0.07 mm at 0.5 and below), not the road of the run's first seconds: the plugin's rain fades in over some
    // 25 s and the road follows it, so at the pass the tracks held 0.07 mm in every case and a heavy-rain pass threw a fraction of
    // its water. roadMm > 0: that much instead (a deep road).
    struct SprayCase {
        const char* name;
        const char* description;
        double mySpeed, theirSpeed, rain;
        int kind; // sim::VehicleKind, -1 none
        int wipers;
        double duration;
        double lateral = -3.7; // m across (negative: on the left); the gap between the bodies is 1.15 m at -3.7 m, 0.45 m at -3.0 m
        double roadMm = 0.0;
    };
    static constexpr SprayCase kSpray[] = {
        {"spray_none_80", "80 km/h heavy rain (0.85), wipers off, no vehicle: the control for spray_*", 80.0, 0.0, 0.85, -1, 0, 16.0},
        {"spray_none_80_wipers", "80 km/h heavy rain (0.85), fast wipers, no vehicle: the control for spray_truck_80_wipers", 80.0, 0.0, 0.85, -1, 3, 16.0},
        {"spray_truck_80", "80 km/h heavy rain (0.85), wipers off, a truck the other way at 80 km/h passes at 11.4 s", 80.0, 80.0, 0.85, 3, 0, 16.0},
        {"spray_car_80", "80 km/h heavy rain (0.85), wipers off, a car the other way at 80 km/h passes at 11.4 s", 80.0, 80.0, 0.85, 0, 0, 16.0},
        {"spray_truck_80_wipers", "80 km/h heavy rain (0.85), fast wipers, a truck the other way at 80 km/h passes at 11.4 s", 80.0, 80.0, 0.85, 3, 3, 16.0},
        // The blades' bow wave at the other speed (the sheet plan's section 7): slow wipers, and the control without the vehicle.
        {"spray_truck_80_wipers_slow", "80 km/h heavy rain (0.85), slow wipers, a truck the other way at 80 km/h passes at 11.4 s", 80.0, 80.0, 0.85, 3, 2,
         16.0},
        {"spray_none_80_wipers_slow", "80 km/h heavy rain (0.85), slow wipers, no vehicle: the control for spray_truck_80_wipers_slow", 80.0, 0.0, 0.85, -1, 2,
         16.0},
        {"spray_truck_parked", "Parked, heavy rain (0.85), wipers off, a truck the other way at 80 km/h passes at 14.75 s", 0.0, 80.0, 0.85, 3, 0, 20.0},
        {"spray_truck_moderate", "80 km/h moderate rain (0.5), wipers off, a truck the other way at 80 km/h passes at 11.4 s", 80.0, 80.0, 0.5, 3, 0, 16.0},
        // Light rain: little water on the road, little thrown (s140: a sheet a few micrometres thin all over broke into tens of
        // thousands of drops; it must stay a film).
        {"spray_truck_light", "80 km/h light rain (0.3), wipers off, a truck the other way at 80 km/h passes at 11.4 s", 80.0, 80.0, 0.3, 3, 0, 16.0},
        // Ends 0.6 s after the pass: --debug-views shows the water sheet just after the hit.
        {"spray_truck_80_hit", "80 km/h heavy rain (0.85), wipers off, a truck the other way at 80 km/h passes at 11.4 s; ends at 12.0 s", 80.0, 80.0, 0.85, 3, 0, 12.0},
        // The sheet plan's scenarios (docs: the water sheet v2 plan, section 2.3): the truck at 130 km/h, and the same pass as
        // spray_truck_80 with the vehicle 3.0 m across (a 0.45 m gap) on a deep road (1.5 mm in the wheel tracks: ruts holding
        // water): the slaps.
        {"spray_truck_130", "130 km/h heavy rain (0.85), wipers off, a truck the other way at 80 km/h passes at 10.6 s", 130.0, 80.0, 0.85, 3, 0, 16.0},
        {"spray_truck_close", "80 km/h heavy rain (0.85), wipers off, a truck 3.0 m across the other way at 80 km/h (0.45 m gap) passes at 11.4 s, "
         "1.5 mm of water in the wheel tracks", 80.0, 80.0, 0.85, 3, 0, 16.0, -3.0, 1.5},
        // The light-rain pass run 30 s past the pass, and its control without the vehicle: does the sheet drain to nothing and
        // stay a film, or break into drops (s140: 76k drops)?
        {"spray_truck_light_30", "80 km/h light rain (0.3), wipers off, a truck the other way at 80 km/h passes at 11.4 s; runs to pass + 30 s", 80.0, 80.0,
         0.3, 3, 0, 41.4},
        {"spray_none_light_30", "80 km/h light rain (0.3), wipers off, no vehicle: the control for spray_truck_light_30", 80.0, 0.0, 0.3, -1, 0, 41.4},
        // The heavy-rain pass run 30 s past the pass, and its control: with the rain's drops joining the sheet they land on, does the
        // sheet still drain back to the rain's own drops, and does the solver stop?
        {"spray_truck_80_30", "80 km/h heavy rain (0.85), wipers off, a truck the other way at 80 km/h passes at 11.4 s; runs to pass + 30 s", 80.0, 80.0,
         0.85, 3, 0, 41.4},
        {"spray_none_80_30", "80 km/h heavy rain (0.85), wipers off, no vehicle: the control for spray_truck_80_30", 80.0, 0.0, 0.85, -1, 0, 41.4},
    };
    for (const SprayCase& sc : kSpray) {
        const double pass = 8.0 + 150.0 / ((sc.mySpeed + sc.theirSpeed) / 3.6);
        // pass + 0.55: half a second after the first axle (the hit's wet share, plan 6.7); pass + 5: the parked pass's drained sheet.
        std::vector<double> shots{7.9,        pass - 1.0, pass - 0.3, pass, pass + 0.15, pass + 0.4, pass + 0.55, pass + 0.8, pass + 1.5, pass + 3.0,
                                  std::min(pass + 4.5, sc.duration), pass + 5.0};
        if (sc.kind < 0) shots = {7.9, 10.4, 11.1, 11.4, 11.55, 11.8, 11.925, 12.2, 12.9, 14.4, 15.9};
        if (sc.duration > 30.0) { // the long runs: the sheet's afterlife, 10, 20 and 30 s past the pass (the control at the same times)
            const double after = sc.kind < 0 ? 11.4 : pass;
            shots.insert(shots.end(), {after + 10.0, after + 20.0, sc.duration - 0.1});
        }
        std::erase_if(shots, [&](double v) { return v > sc.duration - 0.05; }); // the last shot carries --debug-views
        sim::RoadWater road;
        road.Reset(sim::RainRateFromIntensity(sc.rain));
        const double roadMm = sc.roadMm > 0.0 ? sc.roadMm : road.TrackDepthMm();
        s.push_back({sc.name, sc.description, sc.duration, shots, {}, [sc, roadMm, sent = false](double t, SimOverrides& o) mutable {
                         o.speedKmh = sc.mySpeed;
                         o.rainIntensity = sc.rain;
                         o.wiperMode = sc.wipers;
                         o.roadDepthMm = roadMm;
                         if (sc.kind >= 0 && !sent && t >= 8.0) {
                             TestVehicle v;
                             v.kind = sc.kind;
                             v.speedKmh = sc.theirSpeed;
                             v.ahead = 150.0;
                             v.lateral = sc.lateral;
                             o.testVehicle = v;
                             sent = true;
                         }
                     }});
    }
    // The spray of the vehicle AHEAD (2026-11-17; src/simulation/follow_spray.h; SimOverrides::lead) on the new water - run them with
    // --set Visual.VehicleSpray=1 (the setting is off by default) and the new look (--look 2). The lead comes at 4 s (the glass before it is the
    // rain's alone), at a time gap of my speed, as fast as me unless stated; wipers off unless stated (the water it throws stays to be seen).
    // Moderate rain leaves the road's texture full and no film (0.18 mm the tyres can lift: 7.6 um/s on the windshield 1 s behind a semi at
    // 90 km/h), heavy rain a film as well; "dry" is the road still wet after the rain (the texture's water, no rain at all).
    struct FollowCase {
        const char* name;
        const char* description;
        int kind;          // sim::LeadKind, -1 none
        double gap;        // s
        double mySpeed, rain;
        int wipers = 0;
        double lateral = 0.0, wind = 0.0, roadMm = -1.0;
    };
    static constexpr FollowCase kFollow[] = {
        {"follow_none_90", "90 km/h moderate rain (0.5), no vehicle ahead: the control for follow_*", -1, 1.0, 90.0, 0.5},
        {"follow_semi_0.5s_90", "90 km/h moderate rain (0.5), a semi 0.5 s ahead from 4 s", 3, 0.5, 90.0, 0.5},
        {"follow_semi_1s_90", "90 km/h moderate rain (0.5), a semi 1 s ahead from 4 s", 3, 1.0, 90.0, 0.5},
        {"follow_semi_2s_90", "90 km/h moderate rain (0.5), a semi 2 s ahead from 4 s", 3, 2.0, 90.0, 0.5},
        {"follow_semi_4s_90", "90 km/h moderate rain (0.5), a semi 4 s ahead from 4 s", 3, 4.0, 90.0, 0.5},
        {"follow_bus_1s_90", "90 km/h moderate rain (0.5), a bus 1 s ahead from 4 s", 2, 1.0, 90.0, 0.5},
        {"follow_van_1s_90", "90 km/h moderate rain (0.5), a van 1 s ahead from 4 s", 1, 1.0, 90.0, 0.5},
        {"follow_car_1s_90", "90 km/h moderate rain (0.5), a car 1 s ahead from 4 s", 0, 1.0, 90.0, 0.5},
        {"follow_semi_1s_heavy", "90 km/h heavy rain (0.85), a semi 1 s ahead from 4 s", 3, 1.0, 90.0, 0.85},
        {"follow_none_heavy", "90 km/h heavy rain (0.85), no vehicle ahead: the control for follow_semi_1s_heavy", -1, 1.0, 90.0, 0.85},
        {"follow_semi_1s_dry", "90 km/h, no rain, the road still wet (0.18 mm in the tracks): a semi 1 s ahead from 4 s", 3, 1.0, 90.0, 0.0, 0, 0.0, 0.0, 0.175},
        {"follow_semi_1s_wipers", "90 km/h moderate rain (0.5), a semi 1 s ahead from 4 s, fast wipers", 3, 1.0, 90.0, 0.5, 3},
        {"follow_semi_1s_crosswind4", "90 km/h moderate rain (0.5), a semi 1 s ahead from 4 s, 4 m/s of wind from the left", 3, 1.0, 90.0, 0.5, 0, 0.0, 4.0},
        {"follow_semi_overtake", "90 km/h moderate rain (0.5), a semi 0.5 s ahead in the next lane on the right (3.6 m) from 4 s", 3, 0.5, 90.0, 0.5, 0, 3.6},
        {"follow_semi_1s_50", "50 km/h moderate rain (0.5), a semi 1 s ahead from 4 s", 3, 1.0, 50.0, 0.5},
    };
    for (const FollowCase& fc : kFollow) {
        s.push_back({fc.name, fc.description, 20.0, {3.9, 4.5, 5.0, 6.0, 8.0, 12.0, 19.9}, {}, [fc](double t, SimOverrides& o) {
                         o.speedKmh = fc.mySpeed;
                         o.rainIntensity = fc.rain;
                         o.wiperMode = fc.wipers;
                         if (fc.roadMm >= 0.0) o.roadDepthMm = fc.roadMm;
                         if (fc.wind > 0.0) {
                             o.windSpeed = fc.wind;
                             o.windFromDeg = 270.0; // (from the west: the synthetic truck faces north - from my left)
                         }
                         if (fc.kind >= 0 && t >= 4.0) {
                             TestLead l;
                             l.kind = fc.kind;
                             l.gap = fc.gap;
                             l.gapSeconds = true;
                             l.lateral = fc.lateral;
                             o.lead = l;
                         } else {
                             o.lead.reset();
                         }
                     }});
    }
    // Water laid straight into the windshield's sheet (SimOverrides::sheetInject), the solver's tests apart from the spray model:
    // parked or at speed, no rain, no wind, no wipers. Glass space metres: u across from the centre, v up from the bottom; the
    // lab's glass is 2.3 x 1.05 m, so v 1.00 .. 1.05 is the top 5 cm. The rake is 20 degrees, as the prototype's.
    struct InjectCase {
        const char* name;
        const char* description;
        double speedKmh, duration;
        SheetInject inject;
        std::vector<double> shots;
    };
    static const InjectCase kInject[] = {
        {"sheet_band_parked", "Parked, rake 20 deg: 0.30 mm laid over the top 5 cm at 0.5 s; the front's run and the rivulets (no rain)", 0.0, 8.0,
         {-5.0, 1.0, 5.0, 2.0, 0.30, false, true}, {0.4, 0.6, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 7.9}},
        {"sheet_patch_thin", "Parked, rake 20 deg: a 60 um disc of 3 cm radius laid at 0.5 s; does it retract into beads (no rain)", 0.0, 8.0,
         {-0.03, 0.57, 0.03, 0.63, 0.06, true, true}, {0.4, 0.6, 1.0, 2.0, 4.0, 6.0, 7.9}},
        {"sheet_uniform_130", "130 km/h, rake 20 deg: 0.10 mm laid over the whole glass at 0.5 s; it creeps up, thicker water runs down (no rain)", 130.0,
         6.0, {-5.0, -5.0, 5.0, 5.0, 0.10, false, true}, {0.4, 0.6, 1.0, 2.0, 3.0, 4.0, 5.9}},
    };
    for (const InjectCase& ic : kInject) {
        s.push_back({ic.name, ic.description, ic.duration, ic.shots, {}, [ic, sent = false](double t, SimOverrides& o) mutable {
                         o.speedKmh = ic.speedKmh;
                         o.rainIntensity = 0.0;
                         o.wiperMode = 0;
                         o.windSpeed = 0.0;
                         o.windFromDeg = 0.0;
                         if (!sent && t >= 0.5) {
                             o.sheetInject = ic.inject;
                             sent = true;
                         }
                     }, 20.0});
    }
    // Water that runs off the windshield's side edge (src/simulation/edge_runoff.h): a curve's inertia pulls the sheet sideways, over the
    // glass's left or right edge, and onto the door window on that side (run with --windows). 0.3 mm laid over the upper half of the
    // glass at 0.5 s; the sign of the lateral acceleration picks the side (positive = turning right).
    for (const double lateral : {6.0, -6.0}) {
        s.push_back({lateral > 0.0 ? "sheet_edge_a" : "sheet_edge_b",
                     "30 km/h in a curve, rake 20 deg: 0.30 mm laid over the glass's upper half at 0.5 s; the sheet runs off a side edge (no rain)", 8.0,
                     {0.4, 1.0, 2.0, 3.0, 4.0, 6.0, 7.9}, {}, [lateral, sent = false](double t, SimOverrides& o) mutable {
                         o.speedKmh = 30.0;
                         o.lateralAccel = lateral;
                         o.rainIntensity = 0.0;
                         o.wiperMode = 0;
                         o.windSpeed = 0.0;
                         o.windFromDeg = 0.0;
                         if (!sent && t >= 0.5) {
                             o.sheetInject = SheetInject{-5.0, 0.5, 5.0, 1.0, 0.30, false, true};
                             sent = true;
                         }
                     }, 20.0});
    }
    // The same at 90 km/h, where the air holds water at the corners and pushes it up the glass.
    s.push_back({"wipers_blobs90", "90 km/h moderate rain (0.6), wipers slow from 4 s: water the air holds at the stroke ends", 18.0,
                 [] {
                     std::vector<double> v;
                     for (int k = 0; k <= 60; ++k) v.push_back(12.0 + 0.1 * k);
                     return v;
                 }(),
                 {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 90.0;
                     o.rainIntensity = 0.6;
                     o.wiperMode = t < 4.0 ? 0 : 2;
                 }});
    s.push_back({"tunnel", "70 km/h rain (0.6); tunnel (full cover) from 15 s to 35 s", 50.0, {14.9, 16, 20, 34.9, 37, 50}, {},
                 [](double t, SimOverrides& o) {
                     o.speedKmh = 70.0;
                     o.rainIntensity = 0.6;
                     o.wiperMode = 0;
                     o.cover = (t >= 15.0 && t < 35.0) ? 1.0 : 0.0;
                 }});
    s.push_back({"bridge", "50 km/h rain (0.6); 2 s under a bridge at 15 s", 25.0, {14.9, 16, 17.5, 25}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 50.0;
                     o.rainIntensity = 0.6;
                     o.wiperMode = 0;
                     o.cover = (t >= 15.0 && t < 17.0) ? 1.0 : 0.0;
                 }});
    s.push_back({"rainstop", "Parked: rain (0.6) stops at 20 s, glass dries", 240.0, {20, 40, 80, 140, 240}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = t < 20.0 ? 0.6 : 0.0;
                     o.wiperMode = 0;
                     o.windSpeed = 1.0;
                     o.windFromDeg = 0.0;
                 }});
    // Light rain standing (round 12, 2026-11-17: the drops that run leave droplets behind them - the user's "gotinhas que vão deixando
    // rastros para trás enquanto caem quando a chuva é mais leve e o veículo está com menos movimento")
    s.push_back({"light_parked", "Parked, light rain (0.25), still air, wipers off: running drops leave droplets behind", 120.0, {30, 60, 90, 120}, {},
                 [](double, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 0.25;
                     o.wiperMode = 0;
                     o.windSpeed = 0.5;
                     o.windFromDeg = 0.0;
                 }});
    // The rain stopping while driving (round 10b, 2026-11-16: in game the film went in ~3 s at 90 km/h): the sheets and the film
    // the wind leaves, and how long they read.
    s.push_back({"rainstop90", "90 km/h: rain (0.5) stops at 20 s, the film dries in the wind", 80.0, {20, 22, 24, 27, 30, 40, 60, 80}, {},
                 [](double t, SimOverrides& o) {
                     o.speedKmh = 90.0;
                     o.rainIntensity = t < 20.0 ? 0.5 : 0.0;
                     o.wiperMode = 0;
                 }});
    // The reference water's micro droplets (round 11, shaders/common/fxw_micro.hlsli): drizzle parked for five minutes (they build up
    // where little rain lands and no water runs), drizzle at 90 km/h (a fine speckle between the tracks), and light rain parked with the
    // wipers slow from 10 to 30 s and then off (the wiped arcs refill in new places).
    s.push_back({"drizzle_parked", "Parked, drizzle (0.10), light breeze toward the windshield, wipers off for 5 min", 300.0, {30, 60, 120, 300}, {},
                 [](double, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 0.10;
                     o.wiperMode = 0;
                     o.windSpeed = 1.0;
                     o.windFromDeg = 0.0;
                 }});
    s.push_back({"drizzle90", "Drizzle (0.10) at 90 km/h, wipers off for 2 min", 120.0, {30, 60, 90, 120}, {}, [](double, SimOverrides& o) {
                     o.speedKmh = 90.0;
                     o.rainIntensity = 0.10;
                     o.wiperMode = 0;
                 }});
    s.push_back({"wipers_parked_light", "Parked, light rain (0.30), wipers slow from 10 s to 30 s, then off: the arcs refill", 180.0,
                 {9.9, 30.5, 40.0, 60.0, 90.0, 120.0, 180.0}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 0.30;
                     o.wiperMode = (t >= 10.0 && t < 30.0) ? 2 : 0;
                     o.windSpeed = 1.0;
                     o.windFromDeg = 0.0;
                 }});
    s.push_back({"storm", "Storm (1.0) at 80 km/h, wipers fast", 30.0, {10, 20, 30}, {{26.0, 28.0, 20.0}}, [](double, SimOverrides& o) {
                     o.speedKmh = 80.0;
                     o.rainIntensity = 1.0;
                     o.wiperMode = 3;
                 }});
    // How much of the view survives: glass recorded for 4 s once the water has settled, for each rain, speed and wiper setting.
    // Names: vis_<rain x 100>_<km/h>_<off|fast>.
    static std::deque<std::string> visibilityNames;
    for (double rain : {0.3, 0.5, 0.75, 1.0}) {
        for (double kmh : {0.0, 50.0, 90.0}) {
            for (int wiper : {0, 3}) {
                visibilityNames.push_back(std::format("vis_{:.0f}_{:.0f}_{}", rain * 100.0, kmh, wiper ? "fast" : "off"));
                s.push_back({visibilityNames.back().c_str(), "Visibility: rain, speed and wipers as in the name (rain transition 0 expected)", 18.0, {18.0},
                             {{14.0, 18.0, 15.0}}, [rain, kmh, wiper](double t, SimOverrides& o) {
                                 o.speedKmh = kmh;
                                 o.rainIntensity = rain;
                                 o.wiperMode = t < 4.0 ? 0 : wiper;
                             }});
            }
        }
    }
    // Long rain without a break (a tester's report, 2026-11-04: after hours "a completely white haze" on the windshield): how far
    // the mist and the film build up over five minutes, at speed and parked, wipers off and on.
    s.push_back({"mist_90_off", "90 km/h moderate rain (0.5), wipers off for 5 min: how far the mist builds", 300.0, {30, 60, 120, 200, 300}, {},
                 [](double, SimOverrides& o) {
                     o.speedKmh = 90.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                 }});
    s.push_back({"mist_90_fast", "90 km/h heavy rain (0.8), wipers fast for 5 min", 300.0, {30, 60, 120, 200, 300}, {}, [](double, SimOverrides& o) {
                     o.speedKmh = 90.0;
                     o.rainIntensity = 0.8;
                     o.wiperMode = 3;
                 }});
    s.push_back({"mist_parked", "Parked, moderate rain (0.5), wipers off for 5 min", 300.0, {30, 60, 120, 200, 300}, {}, [](double, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 0.5;
                     o.wiperMode = 0;
                     o.windSpeed = 1.0;
                     o.windFromDeg = 0.0;
                 }});
    // A tester's 6-hour session (2026-11-04, GTX 1650): parked in a storm with intermittent wipers, the frame rate fell from
    // about 58 to 40 fps over 3-5 minutes and came back. Ten minutes of that, the wind from the configuration; the GPU time
    // per 0.1 s is in timeline.csv.
    s.push_back({"storm_parked_int", "Parked, storm (1.0), wipers intermittent from 5 s for 10 min (wind from the config)", 600.0,
                 {60, 180, 300, 450, 600}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 1.0;
                     o.wiperMode = t < 5.0 ? 0 : 1;
                 }});
    // (2026-11-16, round 8 of the reference water: a storm's wind in lulls and gust fronts - sim::WindModel::Episode - acting on a
    // standing vehicle's glass; the wind of the config, the truck heading north)
    s.push_back({"storm_parked_wind", "Parked, storm (1.0), wipers off, 3 min, wind from the config (its lulls and gust fronts)", 180.0, {30, 60, 90, 120, 150, 180}, {},
                 [](double, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 1.0;
                     o.wiperMode = 0;
                 }});
    s.push_back({"extreme", "Extreme rain (1.0) parked, wipers off (worst case for drop count)", 40.0, {10, 20, 40}, {}, [](double, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 1.0;
                     o.wiperMode = 0;
                     o.windSpeed = 1.0;
                     o.windFromDeg = 0.0;
                 }});
    // The condensation inside the glass (src/simulation/cabin_fog.h) and the air conditioning that clears it: the cabin's air damp
    // and the glass fogged from the start (no minutes of waiting), the wipers slow - they and the rain's drops, outside, must leave
    // the fog alone; the air conditioning on from 6 s - the fans above the two outlets at the windshield's base clear first, from
    // the bottom up, the corners and the top last. With --windows the door windows show theirs.
    s.push_back({"fog_ac", "40 km/h rain (0.6), wipers slow, the glass fogged inside; air conditioning on from 6 s", 62.0,
                 {2.0, 5.5, 6.8, 7.5, 9.0, 12.0, 18.0, 30.0, 45.0, 62.0}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 40.0;
                     o.rainIntensity = 0.6;
                     o.wiperMode = 2;
                     o.airConditioning = t >= 6.0;
                     if (t < 6.0) o.cabinDampness = 1.0;
                 }});
    // The same from dry air, as a player meets it: the air conditioning off for three minutes of rain, then on.
    s.push_back({"fog_form", "Parked, rain (0.6), air conditioning off: the glass fogs up by itself; on from 180 s", 240.0,
                 {20.0, 40.0, 60.0, 90.0, 120.0, 180.0, 184.0, 190.0, 200.0, 240.0}, {}, [](double t, SimOverrides& o) {
                     o.speedKmh = 0.0;
                     o.rainIntensity = 0.6;
                     o.wiperMode = 0;
                     o.windSpeed = 1.0;
                     o.windFromDeg = 0.0;
                     o.airConditioning = t >= 180.0;
                 }});
    return s;
}

// The game's frame in another format than the usual BGRA8: RGBA8 on some drivers, 10-bit or HDR (scRGB) output.
enum class SceneFormat { Bgra8, Bgra8Typed, Rgba8, Rgb10a2, Rgba16f };

struct Lab {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11InfoQueue> info; // with --debug-layer
    ComPtr<ID3D11Texture2D> source, backBuffer, depth;
    ComPtr<ID3D11Query> fences[3];
    int fence = 0;
    UINT width = 0, height = 0;
    std::string adapter;

    // Compatibility without other hardware: `warp` is Microsoft's software rasteriser, another implementation of D3D11 than the
    // GPU's driver; `only` the single feature level a weaker GPU would give (0: the best of 11_1 and 11_0); `debug` the runtime's
    // validation of every call (needs the Windows Graphics Tools).
    bool CreateDevice(bool warp, D3D_FEATURE_LEVEL only, bool debug) {
        const D3D_FEATURE_LEVEL all[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | (debug ? D3D11_CREATE_DEVICE_DEBUG : 0u);
        if (FAILED(D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, only ? &only : all,
                                     only ? 1u : 2u, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
            return false;
        if (debug && SUCCEEDED(dev.As(&info))) info->SetMessageCountLimit(200000);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> a;
        DXGI_ADAPTER_DESC d{};
        if (SUCCEEDED(dev.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&a)) && SUCCEEDED(a->GetDesc(&d))) {
            char name[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
            adapter = name;
        }
        D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0};
        for (auto& f : fences)
            if (FAILED(dev->CreateQuery(&q, &f))) return false;
        return true;
    }

    bool CreateFrame(const Image& bg, const Image* mask, double nearPlane, double worldDepth, SceneFormat format, double depthScale = 1.0) {
        width = bg.width;
        height = bg.height;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width;
        d.Height = height;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS; // like a flip-model back buffer: sRGB and UNORM views are both legal
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<std::uint8_t> pixels = bg.bgra;
        UINT pitch = width * 4;
        const size_t count = static_cast<size_t>(width) * height;
        auto linear = [&](size_t i, int c) { // the image's sRGB channel c (0 r, 1 g, 2 b) in linear light
            const double v = bg.bgra[i * 4 + 2 - c] / 255.0;
            return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        if (format == SceneFormat::Bgra8Typed) {
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; // a typed copy of the back buffer, as a graphics mod keeps one: no sRGB view
        } else if (format == SceneFormat::Rgba8) {
            d.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
            for (size_t i = 0; i < count; ++i) std::swap(pixels[i * 4], pixels[i * 4 + 2]);
        } else if (format == SceneFormat::Rgb10a2) {
            d.Format = DXGI_FORMAT_R10G10B10A2_TYPELESS; // UNORM, sRGB-encoded values as the game writes them
            auto* out = reinterpret_cast<std::uint32_t*>(pixels.data());
            for (size_t i = 0; i < count; ++i) {
                auto q = [&](int c) { return static_cast<std::uint32_t>(bg.bgra[i * 4 + 2 - c] / 255.0 * 1023.0 + 0.5); };
                out[i] = q(0) | (q(1) << 10) | (q(2) << 20) | (3u << 30);
            }
        } else if (format == SceneFormat::Rgba16f) {
            d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; // scRGB: linear, 1.0 = 80 nits; the sky reaches past 1
            pixels.assign(count * 8, 0);
            pitch = width * 8;
            auto* out = reinterpret_cast<std::uint16_t*>(pixels.data());
            for (size_t i = 0; i < count; ++i) {
                for (int c = 0; c < 3; ++c) out[i * 4 + c] = DirectX::PackedVector::XMConvertFloatToHalf(static_cast<float>(2.5 * linear(i, c)));
                out[i * 4 + 3] = DirectX::PackedVector::XMConvertFloatToHalf(1.0f);
            }
        }
        D3D11_SUBRESOURCE_DATA init{pixels.data(), pitch, 0};
        if (FAILED(dev->CreateTexture2D(&d, &init, &source))) return false;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&d, nullptr, &backBuffer))) return false;
        // Reversed infinite-far depth (d = near / z): the scene through the glass at worldDepth (40 m: open road; a few
        // metres: a tunnel ceiling or a bridge deck in front), cabin parts (black in the mask) at 0.6 m. Without a mask the
        // whole frame is scene: the composite draws nothing without a scene depth, as in the game. depthScale < 1: the depth
        // (and so the game glass buffer) that much smaller than the picture, as the game renders at a render scale or with an
        // upscaler (the mask read at each depth texel's centre).
        const UINT dw = std::max(1u, static_cast<UINT>(std::lround(width * depthScale)));
        const UINT dh = std::max(1u, static_cast<UINT>(std::lround(height * depthScale)));
        std::vector<float> z(static_cast<size_t>(dw) * dh);
        for (UINT y = 0; y < dh; ++y)
            for (UINT x = 0; x < dw; ++x) {
                const size_t i = std::min<size_t>(static_cast<size_t>((y + 0.5) * height / dh), height - 1) * width +
                                 std::min<size_t>(static_cast<size_t>((x + 0.5) * width / dw), width - 1);
                z[static_cast<size_t>(y) * dw + x] = static_cast<float>(nearPlane / (!mask || mask->bgra[i * 4 + 2] > 127 ? worldDepth : 0.6));
            }
        D3D11_TEXTURE2D_DESC dd = d;
        dd.Width = dw;
        dd.Height = dh;
        dd.Format = DXGI_FORMAT_R32_TYPELESS;
        dd.Usage = D3D11_USAGE_IMMUTABLE;
        dd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA di{z.data(), dw * 4, 0};
        if (FAILED(dev->CreateTexture2D(&dd, &di, &depth))) return false;
        return true;
    }

    // Keeps the CPU at most two frames ahead of the GPU, like a game's frame latency.
    void Pace() {
        ctx->End(fences[fence].Get());
        fence = (fence + 1) % 3;
        BOOL done = FALSE;
        while (ctx->GetData(fences[fence].Get(), &done, sizeof(done), 0) == S_FALSE) SwitchToThread();
    }

    // The debug layer's verdict: messages by severity, and the first of each kind with how often it came. Returns the number of
    // errors and corruptions.
    int ReportDebugMessages(const std::filesystem::path& file) {
        if (!info) return 0;
        const char* names[] = {"CORRUPTION", "ERROR", "WARNING", "INFO", "MESSAGE"};
        int bySeverity[5] = {};
        std::map<int, std::pair<int, std::string>> kinds;
        const UINT64 n = info->GetNumStoredMessages();
// GetMessage is windows.h's macro: the interface was declared through it, so it names the same method.
        for (UINT64 i = 0; i < n; ++i) {
            SIZE_T len = 0;
            if (FAILED(info->GetMessage(i, nullptr, &len)) || len == 0) continue;
            std::vector<std::uint8_t> buf(len);
            auto* m = reinterpret_cast<D3D11_MESSAGE*>(buf.data());
            if (FAILED(info->GetMessage(i, m, &len))) continue;
            const int sev = std::clamp(static_cast<int>(m->Severity), 0, 4);
            ++bySeverity[sev];
            auto& k = kinds[static_cast<int>(m->ID)];
            if (k.first++ == 0) k.second = std::format("{} #{}: {}", names[sev], static_cast<int>(m->ID), std::string(m->pDescription, strnlen(m->pDescription, m->DescriptionByteLength)));
        }
        std::ofstream out(file);
        out << std::format("{} messages: {} corruption, {} error, {} warning, {} info\n", n, bySeverity[0], bySeverity[1], bySeverity[2], bySeverity[3] + bySeverity[4]);
        for (const auto& [id, k] : kinds) out << std::format("{} x{}\n", k.second, k.first);
        std::printf("Debug layer: %llu messages, %d corruption, %d error, %d warning (%s)\n", static_cast<unsigned long long>(n), bySeverity[0],
                    bySeverity[1], bySeverity[2], file.string().c_str());
        return bySeverity[0] + bySeverity[1];
    }
};

struct Options {
    std::filesystem::path bg, mask, out = "rain_lab_out";
    std::string scenario = "all";
    UINT width = 1920, height = 1080;
    Quality quality = Quality::Ultra;
    std::uint32_t seed = 1337;
    double pitchDeg = -4.0;
    int perfMask = 0; // --perf-mask: parts of the composite left out, to time them (SimOverrides::perfMask)
    double waterScale = 0.0; // --water-scale: the reference water's picture against the output (SimOverrides::waterScale; 0: by the preset)
    std::optional<double> filmRelief; // --film-relief x: the rain's film drawn as water (SimOverrides::filmRelief)
    double filmTune[10] = {1.0, 1.0, 1.0, 1.0, 1.0, 64.0, 1.0, 1.0, 1.0, 1.0}; // --film-tune a,b,... (SimOverrides::filmTune)
    std::optional<bool> pillar; // --pillar 0|1: the water leaving the windshield's side edges (SimOverrides::pillarGutter; with --windows)
    std::optional<bool> oneWater; // --one-water 0|1: the impacts' sheets are water like the rest (SimOverrides::oneWater)
    std::optional<int> look;      // --look N: the water's look (SimOverrides::look)
    std::optional<int> wearModes;   // --wear-modes N: the reference water's worn blades' modes (SimOverrides::wearModes; bits 1..16)
    std::optional<double> hour;     // --hour h: the game's time of day (default 13, or 22 with a background whose name holds "night")
    std::optional<double> wearVeil; // --wear-veil x: the softening behind their film (SimOverrides::wearVeil; A/B only)
    std::optional<double> wearHaze; // --wear-haze x: the light their smear scatters (SimOverrides::wearHaze; unset: kFxSmearHaze)
    // --look-tune a,b,... (SimOverrides::lookTune)
    double lookTune[32] = {-1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0,
                           -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0};
    double vfovDeg = 50.0;
    double fps = 60.0;
    bool debugViews = false;
    bool debugViewsAll = false; // the debug views at every shot, not only the last
    bool dumpShots = false;
    bool dumpWipe = false;   // --dump-wipe: the wipe record's last strokes at every shot (<shot>_wipe.txt)
    bool dumpTraces = false; // --dump-traces: the reference water's worn-blade traces at every shot (<shot>_traces.raw / .json)
    bool dumpMicro = false;  // --dump-micro: the reference water's micro map at every shot (<shot>_micro.raw / .json; round 11)
    bool dumpFx = false;     // --dump-fx: the reference water's live drops at every shot (<shot>_fx.csv; round 11)
    bool noStreaks = false;  // --no-streaks: the blades leave no lines (A/B of the streaks' look and cost)
    // --no-part-timings: the plugin's play path - no part timings, the reference water's drop counters one step in eight
    // (SimOverrides::partTimings, FxStep::everyStats); the timeline's sim_*/comp_* parts then stay 0
    bool noPartTimings = false;
    std::optional<double> sheetShedMm; // --sheet-shed mm: the water sheet's ridge depth over which a head sheds a drop, 0 none (A/B)
    std::optional<double> roadMm;      // --road-mm mm: the water in the wheel tracks the spray scenarios' vehicles throw (A/B)
    bool wipeHold = false;   // --wipe-hold: what the blades' load makes no drop of waits in its bins instead of riding on in the sheet (A/B)
    bool wipeNoSpill = false; // --wipe-no-spill: the blades' load rides on without taking back their carried drops' spill (A/B)
    // --sync-ledger: the sheet's ledger read back exactly two frames late, waiting for the GPU (SimOverrides::sheetLedgerSync): the step
    // rule then runs the same substeps on every run and build, so two builds' sheets can be compared cell by cell. Not for timing runs.
    bool syncLedger = false;
    // --windows: the left and right door windows exist (SimOverrides::testWindows), so that the water that leaves the windshield's side
    // edges lands on their sheets; --window-drop m lowers their glass by that much. --dump-sheet then also dumps their sheets.
    bool windows = false;
    double windowDrop = 0.0;
    // --window-path from:speed:travel,...: with --windows, their glass moves instead (SimOverrides::testWindowPath): from s, at speed m/s
    // (+ down), until travel m below the closed top; each run until the next one starts. The plugin logs each frame of the move.
    std::vector<SimOverrides::WindowRun> windowPath;
    // --glass-wrap bend[,band[,step,stepAt]]: the windshield drawn as the game's glass, its ends curving back toward the eye by bend m over
    // the outer band m (0.3) of its half-width, and step m nearer the eye beyond glass x = stepAt (SimOverrides::testGlass): the
    // composite's game-glass path on a glass of known shape (0 for a flat glass on the plane).
    std::optional<SimOverrides::TestGlass> testGlass;
    double headingDeg = 0.0; // --heading deg: the head turned (positive to the left), e.g. toward the windshield's right end
    double depthScale = 1.0; // --depth-scale s (0.25..1): the scene depth and the game glass buffer at s x the picture's size (a render scale)
    // --shots a,b,start:end:step,...: more shots (s) for the scenario, its own kept (a sequence of a blade's stroke, with the dumps)
    std::vector<double> extraShots;
    bool dumpSheet = false;  // --dump-sheet: the windshield sheet's depth (mm, float32) at every shot (<shot>_sheet.raw and .json)
    // --dump-surface t1,t2,...: at these shots and on the frame after each, the windshield's water surface as the resolve drew it and
    // the sheet's whole state (<shot>_surf.raw / _sheet4.raw / _surf.json; the next frame's with "_next" after the shot's name)
    std::vector<double> dumpSurfaceAt;
    bool list = false;
    std::vector<std::string> sets;
    std::vector<Recording> records;  // --record start,end,fps: frame sequences for tools/analyze_rain.py
    double worldDepth = 40.0;        // --world-depth m: distance of the scene seen through the glass (cover tests)
    bool warp = false;               // --driver warp: the software rasteriser instead of the GPU
    D3D_FEATURE_LEVEL featureLevel{}; // --feature-level 11_0|10_1|10_0: only that level (0: 11_1 or 11_0)
    bool debugLayer = false;         // --debug-layer: D3D11 validation, report in <out>/d3d11_debug.txt
    bool debugSelfTest = false;      // --debug-selftest: one invalid call first, to show the debug layer reports it
    SceneFormat sceneFormat = SceneFormat::Bgra8; // --scene-format bgra8|rgba8|rgb10a2|rgba16f
    std::filesystem::path calibFile; // --calib: rerun the windshield calibration on a dump_calib file
    std::filesystem::path wiperFile; // --wiper-samples: rerun the wiper arm measurement on a dump_wiper file
    std::filesystem::path airWav;    // --air-wav file: the air conditioning's blower as a sound file (WriteAirWav)
    double airVolume = 1.0;          // --air-volume v: its volume (Climate AcVolume; 1: full)
    double airIntensity = 1.0;       // --air-intensity v: the speed the fan settles at (Climate AcIntensity, 0.25..1; 1: full)
    bool stabilityReport = false;    // --stability-report: with --wiper-samples, how steady the measured arms are
    int applyGap = 0;                // --apply-gap n: samples between two applies in that report (the plugin waits 2 s)
};

bool ParseArgs(int argc, wchar_t** argv, Options& o) {
    auto narrow = [](const wchar_t* w) {
        char buf[1024] = {};
        WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof(buf) - 1, nullptr, nullptr);
        return std::string(buf);
    };
    for (int i = 1; i < argc; ++i) {
        const std::string a = narrow(argv[i]);
        auto next = [&]() -> std::wstring { return i + 1 < argc ? argv[++i] : L""; };
        if (a == "--bg") o.bg = next();
        else if (a == "--mask") o.mask = next();
        else if (a == "--out") o.out = next();
        else if (a == "--scenario") o.scenario = narrow(next().c_str());
        else if (a == "--size") {
            const std::string v = narrow(next().c_str());
            if (std::sscanf(v.c_str(), "%ux%u", &o.width, &o.height) != 2) return false;
        } else if (a == "--quality") {
            const std::string v = narrow(next().c_str());
            const char* names[] = {"Low", "Medium", "High", "Ultra", "Experimental"};
            bool found = false;
            for (int q = 0; q < 5; ++q)
                if (_stricmp(v.c_str(), names[q]) == 0) {
                    o.quality = static_cast<Quality>(q);
                    found = true;
                }
            if (!found) return false;
        } else if (a == "--seed") o.seed = static_cast<std::uint32_t>(std::stoul(narrow(next().c_str())));
        else if (a == "--pitch") o.pitchDeg = std::stod(narrow(next().c_str()));
        else if (a == "--perf-mask") o.perfMask = std::stoi(narrow(next().c_str()));
        else if (a == "--water-scale") o.waterScale = std::stod(narrow(next().c_str()));
        else if (a == "--pillar") o.pillar = std::stoi(narrow(next().c_str())) != 0;
        else if (a == "--one-water") o.oneWater = std::stoi(narrow(next().c_str())) != 0;
        else if (a == "--look") o.look = std::stoi(narrow(next().c_str()));
        else if (a == "--wear-modes") o.wearModes = std::stoi(narrow(next().c_str())) & 31;
        else if (a == "--hour") o.hour = std::stod(narrow(next().c_str()));
        else if (a == "--wear-veil") o.wearVeil = std::clamp(std::stod(narrow(next().c_str())), 0.0, 1.0);
        else if (a == "--wear-haze") o.wearHaze = std::clamp(std::stod(narrow(next().c_str())), 0.0, 1.0);
        else if (a == "--look-tune") {
            // (up to 19 numbers, ',' apart, in the order of composite.hlsl's LookNumbers; an empty or negative one keeps the built-in value)
            std::stringstream list(narrow(next().c_str()));
            std::string item;
            for (size_t n = 0; n < std::size(o.lookTune) && std::getline(list, item, ','); ++n)
                if (!item.empty()) o.lookTune[n] = std::stod(item);
        }
        else if (a == "--film-relief") o.filmRelief = std::stod(narrow(next().c_str()));
        else if (a == "--film-tune") {
            // (up to ten numbers, ',' apart, an empty one keeps its value: the ripples' slope, their spacing, the craters' depth, the
            // squeeze, the film's depth taken, the most a pixel is squeezed, the impacts, the trains' turns, the crests' length, the
            // groups' speed)
            std::stringstream list(narrow(next().c_str()));
            std::string item;
            for (size_t n = 0; n < 10 && std::getline(list, item, ','); ++n)
                if (!item.empty()) o.filmTune[n] = std::stod(item);
        }
        else if (a == "--vfov") o.vfovDeg = std::stod(narrow(next().c_str()));
        else if (a == "--fps") o.fps = std::clamp(std::stod(narrow(next().c_str())), 10.0, 500.0);
        else if (a == "--debug-views") o.debugViews = true;
        else if (a == "--debug-views-all") o.debugViews = o.debugViewsAll = true;
        else if (a == "--dump-shots") o.dumpShots = true;
        else if (a == "--dump-wipe") o.dumpWipe = true;
        else if (a == "--dump-traces") o.dumpTraces = true;
        else if (a == "--dump-micro") o.dumpMicro = true;
        else if (a == "--dump-fx") o.dumpFx = true;
        else if (a == "--no-streaks") o.noStreaks = true;
        else if (a == "--no-part-timings") o.noPartTimings = true;
        else if (a == "--sheet-shed") o.sheetShedMm = std::max(0.0, std::stod(narrow(next().c_str())));
        else if (a == "--road-mm") o.roadMm = std::max(0.0, std::stod(narrow(next().c_str())));
        else if (a == "--wipe-hold") o.wipeHold = true;
        else if (a == "--wipe-no-spill") o.wipeNoSpill = true;
        else if (a == "--sync-ledger") o.syncLedger = true;
        else if (a == "--shots") {
            std::stringstream ss(narrow(next().c_str()));
            for (std::string v; std::getline(ss, v, ',');) {
                double from = 0.0, to = 0.0, step = 0.0;
                if (std::sscanf(v.c_str(), "%lf:%lf:%lf", &from, &to, &step) == 3 && step > 0.0) {
                    for (double s = from; s <= to + 1e-9; s += step) o.extraShots.push_back(s);
                } else if (!v.empty()) {
                    o.extraShots.push_back(std::stod(v));
                }
            }
            if (o.extraShots.empty()) return false;
        }
        else if (a == "--dump-sheet") o.dumpSheet = true;
        else if (a == "--windows") o.windows = true;
        else if (a == "--window-drop") o.windowDrop = std::max(0.0, std::stod(narrow(next().c_str())));
        else if (a == "--window-path") {
            std::stringstream ss(narrow(next().c_str()));
            for (std::string run; std::getline(ss, run, ',');) {
                SimOverrides::WindowRun w;
                if (std::sscanf(run.c_str(), "%lf:%lf:%lf", &w.from, &w.speed, &w.travel) != 3) return false;
                o.windowPath.push_back(w);
            }
            if (o.windowPath.empty()) return false;
        }
        else if (a == "--glass-wrap") {
            SimOverrides::TestGlass g;
            const int got = std::sscanf(narrow(next().c_str()).c_str(), "%lf,%lf,%lf,%lf", &g.bend, &g.band, &g.step, &g.stepAt);
            if (got < 1 || got == 3 || g.band <= 0.0 || g.bend < 0.0 || g.step < 0.0) return false; // the glass toward the eye only
            o.testGlass = g;
        }
        else if (a == "--heading") o.headingDeg = std::stod(narrow(next().c_str()));
        else if (a == "--depth-scale") o.depthScale = std::clamp(std::stod(narrow(next().c_str())), 0.25, 1.0);
        else if (a == "--dump-surface") {
            std::stringstream ss(narrow(next().c_str()));
            for (std::string v; std::getline(ss, v, ',');)
                if (!v.empty()) o.dumpSurfaceAt.push_back(std::stod(v));
            if (o.dumpSurfaceAt.empty()) return false;
        }
        else if (a == "--set") o.sets.push_back(narrow(next().c_str()));
        else if (a == "--world-depth") o.worldDepth = std::clamp(std::stod(narrow(next().c_str())), 1.0, 1000.0);
        else if (a == "--record") {
            Recording r{};
            if (std::sscanf(narrow(next().c_str()).c_str(), "%lf,%lf,%lf", &r.start, &r.end, &r.fps) == 3 && r.fps > 0.0) o.records.push_back(r);
            else return false;
        }
        else if (a == "--list") o.list = true;
        else if (a == "--driver") {
            const std::string v = narrow(next().c_str());
            if (v != "warp" && v != "hardware") return false;
            o.warp = v == "warp";
        } else if (a == "--feature-level") {
            const std::string v = narrow(next().c_str());
            if (v == "11_1") o.featureLevel = D3D_FEATURE_LEVEL_11_1;
            else if (v == "11_0") o.featureLevel = D3D_FEATURE_LEVEL_11_0;
            else if (v == "10_1") o.featureLevel = D3D_FEATURE_LEVEL_10_1;
            else if (v == "10_0") o.featureLevel = D3D_FEATURE_LEVEL_10_0;
            else return false;
        } else if (a == "--debug-layer") o.debugLayer = true;
        else if (a == "--debug-selftest") o.debugSelfTest = o.debugLayer = true;
        else if (a == "--scene-format") {
            const std::string v = narrow(next().c_str());
            if (v == "bgra8") o.sceneFormat = SceneFormat::Bgra8;
            else if (v == "bgra8-typed") o.sceneFormat = SceneFormat::Bgra8Typed;
            else if (v == "rgba8") o.sceneFormat = SceneFormat::Rgba8;
            else if (v == "rgb10a2") o.sceneFormat = SceneFormat::Rgb10a2;
            else if (v == "rgba16f") o.sceneFormat = SceneFormat::Rgba16f;
            else return false;
        }
        else if (a == "--calib") o.calibFile = next();
        else if (a == "--wiper-samples") o.wiperFile = next();
        else if (a == "--air-wav") o.airWav = next();
        else if (a == "--air-volume") o.airVolume = std::clamp(std::stod(narrow(next().c_str())), 0.0, 1.0);
        else if (a == "--air-intensity") o.airIntensity = std::clamp(std::stod(narrow(next().c_str())), 0.25, 1.0);
        else if (a == "--stability-report") o.stabilityReport = true;
        else if (a == "--apply-gap") o.applyGap = std::max(0, std::stoi(narrow(next().c_str())));
        else return false;
    }
    return o.list || !o.bg.empty() || !o.calibFile.empty() || !o.wiperFile.empty() || !o.airWav.empty();
}

struct Accum {
    double sum = 0.0, max = 0.0;
    int n = 0;
    void Add(double v) {
        sum += v;
        max = std::max(max, v);
        ++n;
    }
    double Mean() const { return n ? sum / n : 0.0; }
};

// Reruns the windshield calibration on an input captured in game (harness command dump_calib) and prints the result
// with a coarse map of the grid: '.' outside (farther than the cabin depth), '#' cabin.
int RunCalibrationFile(const std::filesystem::path& file) {
    std::ifstream in(file);
    std::string line;
    std::vector<double> head;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        for (double v; ss >> v;) head.push_back(v);
        break;
    }
    int w = 0, h = 0;
    in >> w >> h;
    if (head.size() < 18 || w <= 0 || h <= 0) {
        std::fprintf(stderr, "not a calibration dump: %ls\n", file.c_str());
        return 1;
    }
    std::vector<float> grid(static_cast<size_t>(w) * h);
    for (auto& g : grid) in >> g;
    sim::CameraModel cam;
    cam.eye = {head[0], head[1], head[2]};
    cam.right = {head[3], head[4], head[5]};
    cam.up = {head[6], head[7], head[8]};
    cam.forward = {head[9], head[10], head[11]};
    cam.tanHalfFovX = head[12];
    cam.tanHalfFovY = head[13];
    sim::CalibrationInput ci;
    ci.depth = grid.data();
    ci.width = w;
    ci.height = h;
    ci.camera = cam;
    ci.defaultEye = {head[14], head[15], head[16]};
    ci.cabinDepth = head[17];
    const sim::CalibrationResult r = sim::CalibrateWindshield(ci);
    std::printf("valid %d (%s)\ndistance %.3f m  rake %.1f deg  width %.3f m  height %.3f m  bottom %+.3f m  centre %+.3f m\n"
                "spread %.3f m  opening %d cells  frame %d cells  seen L%d R%d T%d B%d\n",
                r.valid ? 1 : 0, r.reason, r.distance, r.rakeDeg, r.width, r.height, r.bottomRelEye, r.centreX, r.spread, r.openingCells, r.frameCells,
                r.seenLeft ? 1 : 0, r.seenRight ? 1 : 0, r.seenTop ? 1 : 0, r.seenBottom ? 1 : 0);
    for (int y = 0; y < h; y += 2) {
        for (int x = 0; x < w; x += 2) std::putchar(grid[static_cast<size_t>(y) * w + x] > ci.cabinDepth ? '.' : '#');
        std::putchar('\n');
    }

    // Game glass grid (dumps since the glass-buffer calibration): panes, windshield fit and side windows.
    std::string tag;
    if (!(in >> tag) || tag != "glass") return r.valid ? 0 : 3;
    const size_t cells = static_cast<size_t>(w) * h;
    std::vector<float> depth(cells), coverage(cells), ndcX(cells), ndcY(cells);
    for (size_t c = 0; c < cells; ++c) {
        std::string cell;
        in >> cell;
        float v[5] = {};
        std::sscanf(cell.c_str(), "%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4]);
        depth[c] = v[0];
        coverage[c] = v[1];
        ndcX[c] = v[2];
        ndcY[c] = v[3];
    }
    sim::GlassFitInput gin;
    gin.depth = depth.data();
    gin.coverage = coverage.data();
    gin.ndcX = ndcX.data();
    gin.ndcY = ndcY.data();
    gin.width = w;
    gin.height = h;
    gin.camera = cam;
    gin.defaultEye = ci.defaultEye;
    const auto panes = sim::FindGlassPanes(gin);
    static const char* kinds[] = {"windshield", "left window", "right window", "roof", "rear", "other"}; // GlassPane::Kind order
    std::vector<char> map(cells, '.');
    for (size_t p = 0; p < panes.size(); ++p) {
        const auto& pane = panes[p];
        std::printf("pane %zu: %-12s %5zu cells  normal (%+.3f %+.3f %+.3f)  offset %+.3f  spread %.4f m\n", p, kinds[static_cast<int>(pane.kind)],
                    pane.cells.size(), pane.normal.x, pane.normal.y, pane.normal.z, pane.offset, pane.spread);
        for (int c : pane.cells) map[static_cast<size_t>(c)] = static_cast<char>('0' + p);
        // Along the cab (z, backward): where the pane's glass lies about the default eye, and its longest stretch without glass.
        std::vector<double> zs;
        for (const auto& x : pane.points) zs.push_back(x.z - ci.defaultEye.z);
        std::sort(zs.begin(), zs.end());
        double gap = 0.0, gapAt = 0.0;
        for (size_t i = 0; i + 1 < zs.size(); ++i)
            if (zs[i + 1] - zs[i] > gap) gap = zs[i + 1] - zs[i], gapAt = zs[i];
        if (!zs.empty()) std::printf("        along the cab %+.2f..%+.2f m behind the default eye; longest stretch without glass %.2f m from %+.2f\n", zs.front(), zs.back(), gap, gapAt);
    }
    const sim::CalibrationResult wr = sim::FitWindshield(gin, panes);
    std::printf("windshield: valid %d (%s) distance %.3f m  rake %.1f deg  width %.3f m  height %.3f m  bottom %+.3f m  centre %+.3f m  "
                "%d / %d cells  seen L%d R%d T%d B%d\n",
                wr.valid ? 1 : 0, wr.reason, wr.distance, wr.rakeDeg, wr.width, wr.height, wr.bottomRelEye, wr.centreX, wr.frameCells, wr.openingCells,
                wr.seenLeft ? 1 : 0, wr.seenRight ? 1 : 0, wr.seenTop ? 1 : 0, wr.seenBottom ? 1 : 0);
    static const char* slots[sim::kPaneSlots] = {"windshield",        "left window",        "right window", "roof window",
                                                 "lower left window", "lower right window", "rear window",
                                                 "left sleeper window", "right sleeper window"};
    for (int slot = sim::kLeftWindow; slot < sim::kPaneSlots; ++slot) {
        const sim::SidePaneResult s = sim::MeasurePane(gin, panes, slot);
        if (!s.valid && s.cells == 0) continue;
        std::printf("%s: valid %d (%s) %.3f m from the default eye  u %+.3f..%+.3f  v %+.3f..%+.3f  %d cells  cut %s%s%s%s\n",
                    slots[slot], s.valid ? 1 : 0, s.reason, std::fabs(s.offset - Dot(s.normal, ci.defaultEye)), s.uMin, s.uMax, s.vMin,
                    s.vMax, s.cells, s.cutUMin ? "u-" : "", s.cutUMax ? "u+" : "", s.cutVMin ? "v-" : "", s.cutVMax ? "v+" : "");
    }
    for (int y = 0; y < h; y += 2) {
        for (int x = 0; x < w; x += 2) std::putchar(map[static_cast<size_t>(y) * w + x]);
        std::putchar('\n');
    }
    // What one calibration poll costs the render thread in game (PollCalibration runs the same three steps on this grid).
    std::vector<double> ms;
    for (int rep = 0; rep < 20; ++rep) {
        const auto t0 = std::chrono::steady_clock::now();
        const auto p2 = sim::FindGlassPanes(gin);
        (void)sim::FitWindshield(gin, p2);
        for (int slot = sim::kLeftWindow; slot < sim::kPaneSlots; ++slot) (void)sim::MeasurePane(gin, p2, slot);
        ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    std::sort(ms.begin(), ms.end());
    std::printf("calibration poll: median %.2f ms, max %.2f ms (20 runs)\n", ms[ms.size() / 2], ms.back());
    return r.valid || wr.valid ? 0 : 3;
}

// --dump-sheet: the windshield sheet's depth at a shot as <stem>_sheet.raw (float32, mm, row-major, row 0 the top of the glass)
// and <stem>_sheet.json (width, height, texel size in m, pane, time, the scenario's rake is in the run's config).
void DumpSheet(RainSystem& rain, const std::filesystem::path& stem, double time, int pane = 0, const char* suffix = "_sheet") {
    unsigned w = 0, h = 0;
    double tx = 0.0, ty = 0.0;
    std::vector<float> depth;
    if (!rain.ReadSheet(pane, w, h, tx, ty, depth)) return;
    const std::filesystem::path base = stem.string() + suffix;
    std::ofstream raw(base.string() + ".raw", std::ios::binary | std::ios::trunc);
    raw.write(reinterpret_cast<const char*>(depth.data()), static_cast<std::streamsize>(depth.size() * sizeof(float)));
    std::ofstream js(base.string() + ".json", std::ios::trunc);
    js << std::format("{{\"width\": {}, \"height\": {}, \"texel_x_m\": {:.6f}, \"texel_y_m\": {:.6f}, \"pane\": {}, \"time_s\": {:.3f}, "
                      "\"dtype\": \"float32\", \"unit\": \"mm\", \"row0\": \"top of the glass\", \"file\": \"{}\"}}\n",
                      w, h, tx, ty, pane, time, base.filename().string() + ".raw");
}

// --dump-surface: the windshield's water surface at a shot as <stem>_surf.raw (float32, the height in mm of the resolve's mip 0, row-major,
// row 0 the top of the glass), <stem>_drops.raw (uint8 a texel: 1 where a drop's field reaches, the drops' own surface), <stem>_rough.raw
// (float32, the water sheet's sub-texel slope spread the resolve handed the composite in the radius channel, common/sheet_surface.hlsli
// SheetRoughOf; 0 off the sheet), the sheet's state as <stem>_sheet4.raw (float32 x 4 a cell: depth mm, velocity m/s along glass x and y,
// turbidity) and <stem>_surf.json (sizes, the glass in m, the time, the waves' clock: travel of the roll waves and the ripples in mm, their
// speeds in m/s).
void DumpSurface(RainSystem& rain, const std::filesystem::path& stem, double time) {
    unsigned w = 0, h = 0, sw = 0, sh = 0, dw = 0, dh = 0;
    std::vector<float> surface, field, state, depth;
    float waves[4] = {};
    double tx = 0.0, ty = 0.0;
    if (!rain.ReadSurface(0, w, h, surface, field, sw, sh, state, waves) || !rain.ReadSheet(0, dw, dh, tx, ty, depth)) return;
    std::vector<float> heightMm(static_cast<size_t>(w) * h);
    std::vector<std::uint8_t> drops(heightMm.size());
    for (size_t k = 0; k < heightMm.size(); ++k) {
        heightMm[k] = surface[4 * k];
        drops[k] = field[k] > 0.0f ? 1 : 0;
    }
    std::ofstream raw(stem.string() + "_surf.raw", std::ios::binary | std::ios::trunc);
    raw.write(reinterpret_cast<const char*>(heightMm.data()), static_cast<std::streamsize>(heightMm.size() * sizeof(float)));
    std::ofstream draw(stem.string() + "_drops.raw", std::ios::binary | std::ios::trunc);
    draw.write(reinterpret_cast<const char*>(drops.data()), static_cast<std::streamsize>(drops.size()));
    std::vector<float> rough(heightMm.size());
    for (size_t k = 0; k < rough.size(); ++k) rough[k] = rr::hlsl::SheetRoughOf(surface[4 * k + 2] / std::max(surface[4 * k + 1], 1e-3f));
    std::ofstream rraw(stem.string() + "_rough.raw", std::ios::binary | std::ios::trunc);
    rraw.write(reinterpret_cast<const char*>(rough.data()), static_cast<std::streamsize>(rough.size() * sizeof(float)));
    if (!state.empty()) {
        std::ofstream sraw(stem.string() + "_sheet4.raw", std::ios::binary | std::ios::trunc);
        sraw.write(reinterpret_cast<const char*>(state.data()), static_cast<std::streamsize>(state.size() * sizeof(float)));
    }
    std::ofstream js(stem.string() + "_surf.json", std::ios::trunc);
    js << std::format("{{\"width\": {}, \"height\": {}, \"sheet_width\": {}, \"sheet_height\": {}, \"glass_x_m\": {:.6f}, \"glass_y_m\": {:.6f}, "
                      "\"time_s\": {:.5f}, \"waves\": [{:.4f}, {:.4f}, {:.5f}, {:.5f}], \"surface\": \"{}\", \"drops\": \"{}\", \"sheet\": \"{}\", "
                      "\"rough\": \"{}\"}}\n",
                      w, h, sw, sh, tx * dw, ty * dh, time, waves[0], waves[1], waves[2], waves[3], stem.filename().string() + "_surf.raw",
                      stem.filename().string() + "_drops.raw", state.empty() ? "" : stem.filename().string() + "_sheet4.raw",
                      stem.filename().string() + "_rough.raw");
}

int RunScenario(Lab& lab, const Options& opt, const Scenario& sc, const Config& baseCfg, std::ofstream& summary) {
    Config cfg = baseCfg;
    if (sc.rake > 0.0) cfg.glassRake = static_cast<float>(sc.rake);
    RainSystem rain;
    if (!rain.Init(lab.dev.Get(), lab.ctx.Get(), cfg)) {
        std::fprintf(stderr, "RainSystem::Init failed\n");
        return 1;
    }
    GameMemory memory; // never scanned: every game probe reports "unavailable", as in an unknown game version
    RuntimeStats stats;
    stats.backBufferWidth = lab.width;
    stats.backBufferHeight = lab.height;

    game::TelemetrySnapshot t;
    t.sdkActive = true;
    t.paused = false;
    t.hasTruckConfig = true;
    t.hasCabin = true;
    t.headPosition = {-0.55, 1.55, -0.25};
    t.headOffsetOrientation.pitch = opt.pitchDeg / 360.0;
    t.headOffsetOrientation.heading = opt.headingDeg / 360.0;
    // The game's clock (the reference water's halo of fine droplets and the worn blades' glare only in the dark: sim::NightShare): 13:00,
    // or 22:00 with a night background (its file name holds "night"), unless --hour says.
    {
        std::wstring bgName = opt.bg.filename().wstring();
        std::transform(bgName.begin(), bgName.end(), bgName.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
        const double hour = opt.hour ? *opt.hour : (bgName.find(L"night") != std::wstring::npos ? 22.0 : 13.0);
        t.gameTimeMinutes = static_cast<std::uint32_t>(std::lround(std::clamp(hour, 0.0, 23.99) * 60.0));
    }

    FrameInputs frame;
    frame.backBuffer = lab.backBuffer.Get();
    frame.sceneDepth = lab.depth.Get();
    sim::ProjectionInfo proj;
    proj.valid = true;
    proj.tanHalfFovY = std::tan(opt.vfovDeg * kPi / 360.0);
    proj.tanHalfFovX = proj.tanHalfFovY * lab.width / lab.height;
    proj.nearPlane = 0.05;
    proj.farPlane = 0.0;
    proj.reversedZ = true;
    frame.projection = proj;

    const std::filesystem::path dir = opt.out / sc.name;
    std::filesystem::create_directories(dir);
    std::ofstream csv(dir / "timeline.csv", std::ios::trunc);
    // The sheet columns (RuntimeStats, the windshield's ledger): sheet_volume_ml, sheet_max_mm, sheet_wet_share and sheet_steps are
    // the state of the frame read back; the *_ml flows and sheet_beads are cumulative since the start (so that sheet_mass.py can
    // balance them); sheet_flux is the spray's flux onto the glass now (um/s); sheet_rate is the rate the step rule stepped the frame
    // with (1/s), sheet_time_share the sheet time it ran over the frame's (1, under 1 in slow motion past 24 substeps);
    // sheet_deposit_near_ml the part of sheet_deposit_ml laid on the glass's near half (cumulative), sheet_spray_pa the shear of the
    // spray's momentum now (Pa), sheet_slaps the slaps laid (cumulative); sheet_stops how often the solver stopped and handed what
    // was left to the film; gpu_resolve_ms the windshield's water surface resolve on the GPU (the sheet's waves' clock and the resolve).
    // The blades' bow wave: of sheet_wiped_ml and sheet_wipe_spill_in_ml (the carried drops' spill their load took back while the sheet
    // ran), sheet_wipe_emitted_ml became bow-wave drops (cumulative; sheet_wipe_drops of them), sheet_wipe_returned_ml rode on ahead of
    // the blades in the sheet (cumulative; sheet_wipe_riding_ml the reading frame's, on its way to the sheet) and sheet_wipe_held_ml waits
    // in the blades' load (the reading's state); sheet_wipe_refused counts the bins whose drop the spawn budget refused; at the blades,
    // blade_spilled_ml is what the drops' bow-wave load cap spilled (taken back or not) and blade_parked_ml what a parked blade took
    // (cumulative, frames whose statistics were read), bow_wave_ml what the blades carry now. sheet_tile_share: the share of the sheet's
    // 16 x 16-cell tiles the frame read ran its substeps on (shaders/sheet.hlsl CSSheetTiles; 0 without substeps). sheet_wipe_rode_off_ml:
    // of sheet_wipe_returned_ml, what the blades pushed off the glass (cumulative; in sheet_out_ml and its edge's column at once).
    // sheet_wipe_thrown_ml: of sheet_wipe_emitted_ml, what the blades threw off as drops where they turned back (cumulative).
    // sheet_splash_flux: of sheet_flux, the splash's part now (um/s: the impacts that churn the water). sheet_cfl_seen: the Courant
    // number the frame read really met (the greatest rate its substeps moved the water at - held by the Courant cap where it works - times
    // its substep); sheet_cfl_peak the greatest so far. sheet_join_runoff_ml: of sheet_absorbed_ml, the drops that joined once nothing was
    // laid; their water ran off with the sheet (cumulative; in sheet_out_ml, over no edge followed). sheet_cfl_wanted: the Courant number
    // the frame read would have met without the cap (its substeps' greatest characteristic rate times its substep: the step rule's lag),
    // sheet_cfl_wanted_peak the greatest so far; sheet_courant_capped: the cells the cap held after a substep (cumulative).
    // sheet_rain_film_ml: of sheet_absorbed_ml, the rain's film that fell on the drawn sheet (cumulative; run off at once when nothing is
    // laid, then in sheet_join_runoff_ml too). sheet_hole_share: the share of the sheet's cells dewetting holes cover in the frame read;
    // sheet_hole_nuclei: the holes opened (raindrops striking a thin film, the glass's defects; cumulative). sheet_wipe_overflow_ml: what the
    // blades' bow waves could not hold and sent off their ends (cumulative: as runners, past the edge or riding on in the sheet past the end).
    csv << "time_s,active_drops,water_ml,impacts_per_s,rain_intensity,cover,gpu_sim_ms,gpu_composite_ms,wiper,"
           "sheet_volume_ml,sheet_max_mm,sheet_wet_share,sheet_steps,sheet_beads,sheet_bead_ml,sheet_shed_ml,sheet_absorbed_ml,sheet_to_film_ml,"
           "sheet_wiped_ml,sheet_out_ml,sheet_deposit_ml,sheet_clamped_ml,gpu_sheet_ms,sheet_active_panes,sheet_ledger_lost,sheet_flux,sheet_rate,"
           "sheet_time_share,sheet_deposit_near_ml,sheet_spray_pa,sheet_slaps,sheet_stops,gpu_resolve_ms,sheet_wipe_emitted_ml,sheet_wipe_drops,"
           "sheet_wipe_held_ml,sheet_wipe_refused,sheet_wipe_returned_ml,sheet_wipe_riding_ml,sheet_wipe_spill_in_ml,blade_spilled_ml,blade_parked_ml,"
           "bow_wave_ml,sheet_out_left_ml,sheet_out_right_ml,sheet_out_top_ml,sheet_out_bottom_ml,edge_laid_left_ml,edge_laid_right_ml,"
           "edge_lost_left_ml,edge_lost_right_ml,edge_lost_top_ml,edge_lost_bottom_ml,edge_wait_ml,window_deposit_left_ml,window_deposit_right_ml,"
           "window_volume_left_ml,window_volume_right_ml,sheet_tile_share,sheet_remap_out_ml,sheet_wipe_rode_off_ml,sheet_wipe_thrown_ml,"
           "sheet_splash_flux,sheet_cfl_seen,sheet_cfl_peak,sheet_join_runoff_ml,sheet_cfl_wanted,sheet_cfl_wanted_peak,sheet_courant_capped,"
           "sheet_rain_film_ml,sheet_hole_share,sheet_hole_nuclei,sheet_wipe_overflow_ml,"
           // (the windshield's simulation in parts, RuntimeStats::gpuSimPassMs, and the composite's, gpuPassMs)
           "sim_spawn_ms,sim_steps_ms,sim_sheet_ms,sim_film_ms,sim_trail_ms,sim_height_ms,sim_resolve_ms,"
           "comp_copy_ms,comp_setup_ms,comp_windshield_ms,comp_doors_ms,comp_cab_ms,comp_salon_ms,comp_fogrest_ms,"
           // (the windshield's drops that left over a side edge, cumulative: all, laid on the door glass, down the pillar's channel)
           "edge_drops_left_ml,edge_drops_right_ml,door_from_edge_left_ml,door_from_edge_right_ml,pillar_down_left_ml,pillar_down_right_ml,"
           // (the reference water on the windshield - its own drops: cover, standing and running, their mean speed - and its blades'
           // strokes per arm; with it the sim_*_ms parts are its passes: blades, drops, water map, thick water, traces, micro map)
           "fx_drops_cover,fx_trail_cover,fx_standing,fx_running,fx_run_cms,wear_strokes0,wear_strokes1,"
           // (round 11: its micro map - the pane's mean coverage, the droplets' mean radius in mm, the coverage on glass with no water now
           // and that glass's share - and the drops' mean birth size at this rain)
           "fx_micro_cover,fx_micro_r_mm,fx_micro_dry_cover,fx_micro_dry_share,fx_birth_mean\n";

    const double dt = 1.0 / opt.fps;
    const int frames = static_cast<int>(std::ceil(sc.duration / dt));
    // The scenario's shots and the run's own (--shots), in time order; the last still carries --debug-views.
    std::vector<double> shots = sc.shots;
    for (double s : opt.extraShots)
        if (s > 0.0 && s < sc.duration) shots.push_back(s);
    std::sort(shots.begin(), shots.end());
    shots.erase(std::unique(shots.begin(), shots.end(), [](double x, double y) { return std::fabs(x - y) < 1e-6; }), shots.end());
    size_t nextShot = 0;
    std::vector<Recording> recordings = sc.recordings;
    recordings.insert(recordings.end(), opt.records.begin(), opt.records.end());
    std::vector<double> recTimers(recordings.size(), 0.0);
    std::vector<int> recIndex(recordings.size(), 0);
    Accum sim, comp, total;
    std::uint32_t peakDrops = 0;
    LARGE_INTEGER f, c0, c1;
    QueryPerformanceFrequency(&f);
    double cpuMs = 0.0;
    std::string surfaceNext; // a --dump-surface shot's name: the next frame is dumped as well
    for (int i = 1; i <= frames; ++i) {
        const double time = i * dt;
        SimOverrides& o = rain.Overrides();
        o = SimOverrides{};
        sc.control(time, o);
        if (opt.noStreaks) o.wiperStreaks = false;
        if (opt.sheetShedMm) o.sheetShedMm = *opt.sheetShedMm;
        if (opt.roadMm && o.roadDepthMm) o.roadDepthMm = *opt.roadMm;
        o.sheetWipeHold = opt.wipeHold;
        o.testWindows = opt.windows;
        o.testWindowDrop = opt.windowDrop;
        o.testWindowPath = opt.windowPath;
        o.testGlass = opt.testGlass;
        o.partTimings = !opt.noPartTimings; // (the timeline's parts: sim_*_ms, comp_*_ms)
        o.sheetWipeSpill = !opt.wipeNoSpill;
        o.sheetLedgerSync = opt.syncLedger;
        o.perfMask = opt.perfMask;
        if (opt.waterScale > 0.0) o.waterScale = opt.waterScale;
        o.pillarGutter = opt.pillar;
        o.oneWater = opt.oneWater;
        o.look = opt.look;
        o.wearModes = opt.wearModes;
        o.wearVeil = opt.wearVeil;
        o.wearHaze = opt.wearHaze;
        static_assert(std::size(opt.lookTune) == std::size(o.lookTune));
        for (size_t n = 0; n < std::size(opt.lookTune); ++n) o.lookTune[n] = opt.lookTune[n];
        o.filmRelief = opt.filmRelief;
        for (size_t n = 0; n < 10; ++n) o.filmTune[n] = opt.filmTune[n];
        lab.ctx->CopyResource(lab.backBuffer.Get(), lab.source.Get());
        QueryPerformanceCounter(&c0);
        rain.OnPresent(dt, t, memory, frame, cfg, stats);
        QueryPerformanceCounter(&c1);
        cpuMs += static_cast<double>(c1.QuadPart - c0.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
        lab.Pace();
        if (!surfaceNext.empty()) { // the frame after a --dump-surface shot: how far its waves ran in one frame
            DumpSurface(rain, dir / surfaceNext, time);
            surfaceNext.clear();
        }
        if (time > 2.0) {
            sim.Add(stats.gpuSimMs);
            comp.Add(stats.gpuCompositeMs);
            total.Add(stats.gpuTotalMs);
        }
        peakDrops = std::max(peakDrops, stats.activeDrops);
        if (i % static_cast<int>(std::max(1.0, opt.fps / 10.0)) == 0)
            csv << std::format("{:.3f},{},{:.4f},{:.1f},{:.4f},{:.3f},{:.4f},{:.4f},{},{:.6f},{:.4f},{:.5f},{:.0f},{:.0f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},"
                               "{:.6f},{:.6f},{:.6f},{:.4f},{},{},{:.2f},{:.1f},{:.4f},{:.6f},{:.4f},{:.0f},{:.0f},{:.4f},{:.6f},{:.0f},{:.6f},{:.0f},{:.6f},"
                               "{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{:.4f},{:.6f},{:.6f},"
                               "{:.6f},{:.2f},{:.4f},{:.4f},{:.6f},{:.4f},{:.4f},{:.0f},{:.6f},{:.5f},{:.0f},{:.6f},"
                               "{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},"
                               "{:.5f},{:.5f},{:.5f},{:.5f},{:.5f},{:.5f},{:.4f},{:.4f},{},{},{:.2f},{},{},"
                               "{:.5f},{:.3f},{:.5f},{:.4f},{:.3f}\n",
                               time, stats.activeDrops, stats.waterVolumeMl, stats.impactsPerSecond, stats.rainIntensity, stats.coverFactor, stats.gpuSimMs,
                               stats.gpuCompositeMs, stats.wiperState, stats.sheetVolumeMl, stats.sheetMaxMm, stats.sheetWetShare, stats.sheetSteps,
                               stats.sheetBeads, stats.sheetBeadMl, stats.sheetShedMl, stats.sheetAbsorbedMl, stats.sheetToFilmMl, stats.sheetWipedMl, stats.sheetOutMl,
                               stats.sheetDepositMl, stats.sheetClampedMl, stats.gpuSheetMs, stats.sheetActivePanes, stats.sheetLedgerLost, stats.sheetFlux,
                               stats.sheetRate, stats.sheetTimeShare, stats.sheetDepositNearMl, stats.sheetSprayShear, stats.sheetSlaps, stats.sheetStops,
                               stats.gpuResolveMs, stats.sheetWipeEmittedMl, stats.sheetWipeDrops, stats.sheetWipeHeldMl, stats.sheetWipeRefused,
                               stats.sheetWipeReturnedMl, stats.sheetWipeRidingMl, stats.sheetWipeSpillInMl, stats.bladeSpilledMl, stats.bladeParkedMl,
                               stats.bowWaveMl, stats.sheetEdgeOutMl[0], stats.sheetEdgeOutMl[1], stats.sheetEdgeOutMl[2], stats.sheetEdgeOutMl[3],
                               stats.sheetEdgeLaidMl[0], stats.sheetEdgeLaidMl[1], stats.sheetEdgeLostMl[0], stats.sheetEdgeLostMl[1],
                               stats.sheetEdgeLostMl[2], stats.sheetEdgeLostMl[3], stats.sheetEdgeWaitMl, stats.sheetWindowDepositMl[0],
                               stats.sheetWindowDepositMl[1], stats.sheetWindowVolumeMl[0], stats.sheetWindowVolumeMl[1], stats.sheetTileShare,
                               stats.sheetRemapOutMl, stats.sheetWipeRodeOffMl, stats.sheetWipeThrownMl, stats.sheetSplashFlux, stats.sheetCflSeen,
                               stats.sheetCflPeak, stats.sheetJoinRunOffMl, stats.sheetCflWanted, stats.sheetCflWantedPeak, stats.sheetCourantCapped,
                               stats.sheetRainFilmMl, stats.sheetHoleShare, stats.sheetHoleNuclei, stats.sheetWipeOverflowMl, stats.gpuSimPassMs[0],
                               stats.gpuSimPassMs[1], stats.gpuSimPassMs[2], stats.gpuSimPassMs[3], stats.gpuSimPassMs[4], stats.gpuSimPassMs[5],
                               stats.gpuSimPassMs[6], stats.gpuPassMs[0], stats.gpuPassMs[1], stats.gpuPassMs[2], stats.gpuPassMs[3], stats.gpuPassMs[4],
                               stats.gpuPassMs[5], stats.gpuPassMs[6], stats.edgeDropsMl[0], stats.edgeDropsMl[1], stats.edgeDropsToDoorMl[0],
                               stats.edgeDropsToDoorMl[1], stats.edgeDropsDownMl[0], stats.edgeDropsDownMl[1], stats.fxDropsCover, stats.fxTrailCover,
                               stats.fxStanding, stats.fxRunning, stats.fxRunMeanCms, stats.bladeStrokes[0], stats.bladeStrokes[1], stats.fxMicroCover,
                               stats.fxMicroRadiusMm, stats.fxMicroDryCover, stats.fxMicroDryShare, stats.fxBirthSizeMean);
        for (size_t r = 0; r < recordings.size(); ++r) {
            const Recording& rec = recordings[r];
            if (time < rec.start || time > rec.end) continue;
            recTimers[r] -= dt;
            if (recTimers[r] <= 0.0) {
                recTimers[r] += 1.0 / rec.fps;
                rain.SaveScreenshot(lab.backBuffer.Get(), dir / std::format("rec{}_{:04}.png", r, recIndex[r]++));
            }
        }
        while (nextShot < shots.size() && time + 0.5 * dt >= shots[nextShot]) {
            // (a shot of --shots off the tenths is named to the hundredth; the scenario's own keep their names)
            const double shotAt = shots[nextShot];
            const auto sameShot = [shotAt](double v) { return std::fabs(v - shotAt) < 1e-6; };
            const bool fine = std::fabs(shotAt * 10.0 - std::round(shotAt * 10.0)) > 1e-6 && std::none_of(sc.shots.begin(), sc.shots.end(), sameShot);
            const std::string stem = fine ? std::format("t{:06.2f}", shotAt) : std::format("t{:05.1f}", shotAt);
            rain.SaveScreenshot(lab.backBuffer.Get(), dir / (stem + ".png"));
            if (opt.dumpShots) rain.DumpDrops(dir / (stem + "_drops.csv"));
            if (opt.dumpWipe) rain.DumpWipe(dir / (stem + "_wipe.txt"));
            if (opt.dumpTraces) rain.DumpFxTraces(dir / (stem + "_traces.raw"));
            if (opt.dumpMicro) rain.DumpFxMicro(dir / (stem + "_micro.raw"));
            if (opt.dumpFx) rain.DumpFxDrops(dir / (stem + "_fx.csv"));
            if (opt.dumpSheet) DumpSheet(rain, dir / stem, time);
            if (opt.dumpSheet && opt.windows) { // the door windows' sheets (1 left, 2 right; row 0 the top of the glass, u forward on the left)
                DumpSheet(rain, dir / stem, time, 1, "_sheetL");
                DumpSheet(rain, dir / stem, time, 2, "_sheetR");
            }
            if (std::any_of(opt.dumpSurfaceAt.begin(), opt.dumpSurfaceAt.end(), [&](double v) { return std::fabs(v - shotAt) < 1e-3; })) {
                DumpSurface(rain, dir / stem, time);
                surfaceNext = stem + "_next";
            }
            if (opt.debugViews && (opt.debugViewsAll || nextShot + 1 == shots.size())) {
                // Re-composite the same state (dt = 0: no simulation step) with each debug view.
                const std::pair<DebugView, const char*> views[] = {
                    {DebugView::Height, "height"}, {DebugView::Film, "film"}, {DebugView::Micro, "micro"}, {DebugView::Mask, "mask"}, {DebugView::GlassUV, "glassuv"},
                    {DebugView::Sheet, "sheet"}, {DebugView::Offset, "offset"}, {DebugView::Footprint, "footprint"}, {DebugView::Fog, "fog"}};
                for (const auto& [view, label] : views) {
                    Config dbg = cfg;
                    dbg.debugMode = true;
                    dbg.debugView = view;
                    lab.ctx->CopyResource(lab.backBuffer.Get(), lab.source.Get());
                    rain.OnPresent(0.0, t, memory, frame, dbg, stats);
                    rain.SaveScreenshot(lab.backBuffer.Get(), dir / std::format("{}_{}.png", stem, label));
                }
            }
            ++nextShot;
        }
    }
    rain.DumpDrops(dir / "drops_end.csv");
    const std::string line = std::format(
        "| {} | {} | {:.0f} s | {} | {} | {:.3f} / {:.3f} | {:.3f} / {:.3f} | {:.3f} / {:.3f} | {:.3f} |", sc.name, sc.description, sc.duration,
        stats.activeDrops, peakDrops, sim.Mean(), sim.max, comp.Mean(), comp.max, total.Mean(), total.max, cpuMs / frames);
    summary << line << "\n";
    summary.flush();
    std::printf("%s\n", line.c_str());
    return 0;
}

// How steady the measured arms are over a replay (--stability-report): the plugin applies Arms() whenever
// ChangedSinceApply() (at most every `applyGap` samples); what the tracker and the water would see.
struct WiperStability {
    int applyGap = 0;
    int firstLock = -1, lastApply = -1000000;
    int countChanges = 0, countDrops = 0, applies = 0, appliesAfterLock = 0, appliesAfterConverged = 0;
    int reachViolations = 0, accepted = 0;
    size_t count = 0;
    double maxJump = 0.0, maxApplyJump = 0.0; // pivot moves along the blade's mean normal (the weak direction), m
    std::vector<sim::WiperCalibrator::Result> last;
    std::vector<std::pair<int, sim::WiperArm>> applied;
    std::vector<std::pair<int, int>> convergedAt; // id, sample

    static double AlongNormal(const sim::WiperArm& from, const sim::WiperArm& to) {
        const double mid = from.parkAngle + 0.5 * from.sweepAngle;
        return std::fabs(Dot(to.pivot - from.pivot, Vec2{-std::sin(mid), std::cos(mid)}));
    }
    static const sim::WiperArm* Find(const std::vector<std::pair<int, sim::WiperArm>>& v, int id) {
        for (const auto& [k, a] : v)
            if (k == id) return &a;
        return nullptr;
    }

    void Sample(int k, sim::WiperCalibrator& cal) {
        const auto now = cal.Results();
        if (firstLock < 0 && !now.empty()) {
            firstLock = k;
            std::printf("  > sample %d: first arm locked\n", k);
        }
        if (now.size() != count) {
            if (count > 0) ++countChanges; // not the first lock itself
            if (now.size() < count) ++countDrops;
            std::printf("  > sample %d: %zu arms locked (was %zu)\n", k, now.size(), count);
        }
        count = now.size();
        for (const auto& r : now) {
            const sim::WiperCalibrator::Result* was = nullptr;
            for (const auto& l : last)
                if (l.id == r.id) was = &l;
            if (!was) continue;
            const double jump = AlongNormal(was->arm, r.arm);
            maxJump = std::max(maxJump, jump);
            if (r.changes != was->changes) {
                ++accepted;
                std::printf("  > sample %d: arm %d accepted a change, %.1f cm along its normal\n", k, r.id, jump * 100.0);
            }
            // The reach only grows: inner end inward, tip outward, the stroke wider at both ends.
            const double lo = std::min(r.arm.parkAngle, r.arm.parkAngle + r.arm.sweepAngle), hi = std::max(r.arm.parkAngle, r.arm.parkAngle + r.arm.sweepAngle);
            const double wasLo = std::min(was->arm.parkAngle, was->arm.parkAngle + was->arm.sweepAngle);
            const double wasHi = std::max(was->arm.parkAngle, was->arm.parkAngle + was->arm.sweepAngle);
            if (r.arm.inner > was->arm.inner + 1e-9 || r.arm.length < was->arm.length - 1e-9 || lo > wasLo + 1e-9 || hi < wasHi - 1e-9) {
                ++reachViolations;
                std::printf("  > sample %d: arm %d reach shrank (%.3f..%.3f m, %.1f..%.1f deg -> %.3f..%.3f m, %.1f..%.1f deg)\n", k, r.id, was->arm.inner,
                            was->arm.length, wasLo * 180.0 / kPi, wasHi * 180.0 / kPi, r.arm.inner, r.arm.length, lo * 180.0 / kPi, hi * 180.0 / kPi);
            }
            if (r.converged && !was->converged) {
                convergedAt.push_back({r.id, k});
                std::printf("  > sample %d: arm %d converged\n", k, r.id);
            }
        }
        last = now;
        if (cal.ChangedSinceApply() && k - lastApply >= applyGap) {
            ++applies;
            if (applies > 1) ++appliesAfterLock;
            if (cal.AllConverged()) ++appliesAfterConverged;
            double jump = 0.0;
            for (const auto& r : now)
                if (const sim::WiperArm* a = Find(applied, r.id)) jump = std::max(jump, AlongNormal(*a, r.arm));
            maxApplyJump = std::max(maxApplyJump, jump);
            std::printf("  > sample %d: apply %d (%s), %zu arms, largest move along a normal %.1f cm\n", k, applies, cal.ChangeReason().c_str(), now.size(),
                        jump * 100.0);
            cal.MarkApplied();
            applied.clear();
            for (const auto& r : now) applied.push_back({r.id, r.arm});
            lastApply = k;
        }
    }

    void Print(int samples) const {
        std::string conv;
        for (const auto& [id, k] : convergedAt) conv += std::format(" {}@{}", id, k);
        std::printf("stability: %d samples, first lock at %d, %zu arms, count changes after lock %d (drops %d), applies %d (after lock %d, after all "
                    "converged %d), accepted changes %d, largest move along a normal %.1f cm per sample / %.1f cm between applies, reach monotonic %s "
                    "(%d violations), converged:%s\n",
                    samples, firstLock, count, countChanges, countDrops, applies, appliesAfterLock, appliesAfterConverged, accepted, maxJump * 100.0,
                    maxApplyJump * 100.0, reachViolations == 0 ? "yes" : "no", reachViolations, conv.empty() ? " none" : conv.c_str());
    }
};

// --wiper-samples: the moving contact the plugin recorded on the windshield (harness: dump_wiper), one frame per sample:
// "glass,<width>,<height>" then "<sample>,<x>,<y>" lines in glass space (m). Measures the arms as the plugin does and
// prints them with the bands found in each sample; --stability-report adds how steady they are (WiperStability).
int RunWiperSamples(const std::filesystem::path& file, bool stabilityReport, int applyGap) {
    std::ifstream in(file);
    if (!in) {
        std::fprintf(stderr, "cannot open %s\n", file.string().c_str());
        return 2;
    }
    double w = 0.0, h = 0.0;
    std::vector<std::vector<Vec2>> samples;
    std::vector<int> contacts; // texels with contact per sample (moving or not), when the dump has the state bits
    for (std::string line; std::getline(in, line);) {
        if (line.rfind("glass,", 0) == 0) {
            std::sscanf(line.c_str() + 6, "%lf,%lf", &w, &h);
            continue;
        }
        int k = 0, bits = 1;
        double x = 0.0, y = 0.0;
        if (std::sscanf(line.c_str(), "%d,%lf,%lf,%d", &k, &x, &y, &bits) < 3 || k < 0) continue;
        if (static_cast<size_t>(k) >= samples.size()) {
            samples.resize(static_cast<size_t>(k) + 1);
            contacts.resize(static_cast<size_t>(k) + 1);
        }
        if (bits & 2) ++contacts[static_cast<size_t>(k)];
        if (bits & 1) samples[static_cast<size_t>(k)].push_back({x, y}); // moving contact only
    }
    if (w <= 0.0 || samples.empty()) {
        std::fprintf(stderr, "no glass size or no samples in %s\n", file.string().c_str());
        return 2;
    }
    sim::WiperCalibrator cal;
    cal.SetPrior(sim::DefaultTandemLayout(w, h));
    cal.SetGlass(w, h);
    WiperStability report;
    report.applyGap = applyGap;
    double addMax = 0.0, addSum = 0.0; // what each sample costs (in game: every 4th, then every 16th frame, on the render thread)
    for (size_t k = 0; k < samples.size(); ++k) {
        const auto lines = sim::BladeBands(samples[k]);
        std::printf("sample %3zu: %5d contact, %5zu moving, %zu bands", k, k < contacts.size() ? contacts[k] : 0, samples[k].size(), lines.size());
        for (const auto& l : lines)
            std::printf("  [dir %+.0f deg, %d pts, %.2f m long, at (%+.3f, %+.3f)]", std::atan2(l.dir.y, l.dir.x) * 180.0 / kPi, l.inliers, l.tMax - l.tMin,
                        l.point.x, l.point.y);
        std::printf("\n");
        const auto t0 = std::chrono::steady_clock::now();
        cal.AddFrame(samples[k]); // the dumps were taken looking ahead: every sample is a full view
        const double addMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        addMax = std::max(addMax, addMs);
        addSum += addMs;
        if (stabilityReport) report.Sample(static_cast<int>(k), cal);
    }
    std::printf("wiper calibration AddFrame: mean %.2f ms, max %.2f ms over %zu samples\n", addSum / static_cast<double>(samples.size()), addMax,
                samples.size());
    std::printf("glass %.2f x %.2f m, %d samples, ready %d\n%s\n", w, h, cal.Frames(), cal.Ready() ? 1 : 0, cal.Diagnostics().c_str());
    const auto results = cal.Results();
    for (size_t a = 0; a < results.size(); ++a) {
        const auto& r = results[a];
        std::printf("arm %zu (id %d): pivot (%+.3f, %+.3f) m, offset %+.3f m, blade %.2f..%.2f m, stroke %.0f..%.0f deg, %d bands; fit of %d bands, %d tips, "
                    "%.0f deg, rms %.1f mm, sigma %.1f mm%s\n",
                    a, r.id, r.arm.pivot.x, r.arm.pivot.y, r.arm.offset, r.arm.inner, r.arm.length, r.arm.parkAngle * 180.0 / kPi,
                    (r.arm.parkAngle + r.arm.sweepAngle) * 180.0 / kPi, cal.Lines(a), r.quality.bands, r.quality.whole, r.quality.spreadDeg,
                    r.quality.rmsMm, r.quality.sigmaSMm, r.converged ? ", converged" : "");
    }
    if (stabilityReport) report.Print(static_cast<int>(samples.size()));
    return cal.Ready() ? 0 : 3;
}

} // namespace

// --air-wav <file>: the air conditioning's blower as a sound file (48 kHz, 16 bit, stereo), to listen to and to measure without
// the game: a second of silence, the switch on for 7 s, off, and 4 s of the fan running down - the level the plugin gives the voice
// (sim::CabinFog's blower: 90 % of the way in 1.5 s, to `intensity`, Climate AcIntensity), the volume at `volume` (Climate AcVolume;
// 1 for a measurement).
int WriteAirWav(const std::filesystem::path& file, double volume, double intensity) {
    AirVoice voice;
    const int rate = AirVoice::kRate, block = 480;
    const double onAt = 1.0, offAt = 8.0, end = 12.0, tau = 1.5 / 2.3;
    std::vector<std::int16_t> samples;
    samples.reserve(static_cast<size_t>(end * rate) * 2);
    double level = 0.0;
    std::vector<std::int16_t> buf(static_cast<size_t>(block) * 2);
    for (double t = 0.0; t < end; t += static_cast<double>(block) / rate) {
        const double target = t >= onAt && t < offAt ? intensity : 0.0;
        level = target + (level - target) * std::exp(-(static_cast<double>(block) / rate) / tau);
        voice.Fill(buf.data(), block, static_cast<float>(level), static_cast<float>(volume));
        samples.insert(samples.end(), buf.begin(), buf.end());
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::fprintf(stderr, "Cannot write %ls\n", file.c_str());
        return 1;
    }
    const std::uint32_t bytes = static_cast<std::uint32_t>(samples.size() * sizeof(std::int16_t));
    auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("RIFF", 4);
    u32(36 + bytes);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(2);
    u32(static_cast<std::uint32_t>(rate));
    u32(static_cast<std::uint32_t>(rate) * 4);
    u16(4);
    u16(16);
    out.write("data", 4);
    u32(bytes);
    out.write(reinterpret_cast<const char*>(samples.data()), bytes);
    std::printf("%ls: %.0f s, on from %.0f s to %.0f s, intensity %.2f, volume %.2f\n", file.c_str(), end, onAt, offAt, intensity, volume);
    return out ? 0 : 1;
}

int wmain(int argc, wchar_t** argv) {
    Options opt;
    if (!ParseArgs(argc, argv, opt)) {
        std::fprintf(stderr,
                     "usage: rain_lab --bg <image> --out <dir> [--mask <png>] [--scenario <name>|all] [--size WxH] [--quality Low|Medium|High|"
                     "Ultra|Experimental]\n                [--seed n] [--pitch deg] [--vfov deg] [--fps n] [--debug-views] [--dump-sheet] [--dump-surface t1,t2,...]\n"
                     "                [--shots a,b,start:end:step] [--wipe-hold] [--wipe-no-spill] [--sync-ledger] [--set Section.Key=value] [--list]\n"
                     "                [--glass-wrap bend[,band[,step,stepAt]]] [--heading deg] [--depth-scale s] [--no-part-timings]\n"
                     "                [--driver warp] [--feature-level 11_0|10_1|10_0] [--debug-layer] [--scene-format bgra8|bgra8-typed|rgba8|rgb10a2|rgba16f]\n"
                     "       rain_lab --calib <dump_calib file>\n"
                     "       rain_lab --air-wav <file.wav> [--air-volume 0..1] [--air-intensity 0.25..1]\n"
                     "       rain_lab --wiper-samples <dump_wiper file> [--stability-report [--apply-gap samples]]\n");
        return 2;
    }
    const auto scenarios = Scenarios();
    if (!opt.airWav.empty()) return WriteAirWav(opt.airWav, opt.airVolume, opt.airIntensity);
    if (!opt.calibFile.empty()) return RunCalibrationFile(opt.calibFile);
    if (!opt.wiperFile.empty()) return RunWiperSamples(opt.wiperFile, opt.stabilityReport, opt.applyGap);
    if (opt.list) {
        for (const auto& s : scenarios) std::printf("%-12s %5.0f s  %s\n", s.name, s.duration, s.description);
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::filesystem::create_directories(opt.out);
    Log::Init(opt.out / "rain_lab.log", LogLevel::Info);

    Lab lab;
    if (!lab.CreateDevice(opt.warp, opt.featureLevel, opt.debugLayer)) {
        std::fprintf(stderr, "No D3D11 %s device at that feature level%s\n", opt.warp ? "WARP" : "hardware", opt.debugLayer ? " with the debug layer" : "");
        return 1;
    }
    Image bg, mask;
    if (!LoadImageFile(opt.bg, opt.width, opt.height, bg)) {
        std::fprintf(stderr, "Cannot load background %ls\n", opt.bg.c_str());
        return 1;
    }
    const bool haveMask = !opt.mask.empty();
    if (haveMask && !LoadImageFile(opt.mask, bg.width, bg.height, mask)) {
        std::fprintf(stderr, "Cannot load mask %ls\n", opt.mask.c_str());
        return 1;
    }
    if (!lab.CreateFrame(bg, haveMask ? &mask : nullptr, 0.05, opt.worldDepth, opt.sceneFormat, opt.depthScale)) {
        std::fprintf(stderr, "Creating the frame textures failed\n");
        return 1;
    }

    Config cfg;
    cfg.quality = opt.quality;
    cfg.fixedSeed = true;
    cfg.debugSeed = opt.seed;
    // The synthetic mask depth has a flat cabin, which the windshield calibration would misread: use the configured
    // glass unless asked otherwise (--set Glass.AutoCalibrate=true).
    cfg.autoCalibrate = false;
    for (const auto& s : opt.sets) {
        const size_t dot = s.find('.'), eq = s.find('=');
        if (dot == std::string::npos || eq == std::string::npos || eq < dot) {
            std::fprintf(stderr, "malformed --set %s\n", s.c_str());
            return 2;
        }
        const auto r = ParseConfigText(std::format("[{}]\n{}={}\n", s.substr(0, dot), s.substr(dot + 1, eq - dot - 1), s.substr(eq + 1)), cfg);
        for (const auto& w : r.warnings) std::fprintf(stderr, "--set %s: %s\n", s.c_str(), w.c_str());
    }

    std::ofstream summary(opt.out / "summary.md", std::ios::app);
    summary << std::format("\n### {} {}x{} quality {} seed {} sim {:.0f} Hz, GPU: {}{}\n\n", opt.bg.filename().string(), lab.width, lab.height,
                           ToString(opt.quality), opt.seed, opt.fps, lab.adapter, haveMask ? ", depth mask" : "");
    summary << "| scenario | description | length | drops (end) | drops (peak) | GPU sim ms (mean / max) | GPU composite ms (mean / max) | "
               "GPU total ms (mean / max) | CPU ms/frame |\n|---|---|---|---|---|---|---|---|---|\n";
    std::printf("GPU: %s, frame %ux%u\n", lab.adapter.c_str(), lab.width, lab.height);
    if (opt.debugSelfTest) lab.ctx->CopyResource(lab.source.Get(), lab.backBuffer.Get()); // into an immutable texture: an error
    int rc = 0;
    for (const auto& sc : scenarios) {
        if (opt.scenario != "all" && opt.scenario != sc.name) continue;
        rc |= RunScenario(lab, opt, sc, cfg, summary);
    }
    if (lab.ReportDebugMessages(opt.out / "d3d11_debug.txt") > 0) rc |= 4;
    Log::Shutdown();
    CoUninitialize();
    return rc;
}
