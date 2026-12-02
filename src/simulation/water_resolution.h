#pragma once
// The resolution the reference water is drawn at, by the quality preset (2026-11-17).
//
// The user: "Pq da configuração gráfica low para experimental não tem diferença praticamente nenhuma no fps?" (plugin off 72 fps,
// Low 60, Experimental 60, at a 4K output). Measured on the bench at 3840x2160 (the test notes, presetcost): the composite cost the
// same on every preset - 2.15 ms on Low, 2.28 on Experimental - and no single part of it, nor all the optional ones together
// (-0.22 ms), moved it: it costs per pixel of glass at the OUTPUT resolution, and the presets changed the water's maps, not its
// pixels. So on Low, Medium and High the water is worked out on a smaller picture and only the change it makes is brought up to
// the output (RainSystem::Impl::LowResolve, shaders/composite.hlsl PSLowResolve); the scene behind the glass keeps every pixel.
//
// By a budget of pixels rather than a fraction: the composite's cost follows the pixels it shades, so a preset then costs about the
// same at any output - a 4K player saves the most, a 1080p one keeps the water at full size on every preset. Never under 0.5 of the
// output on a side, and full from 0.95 on (a resize that buys almost nothing). Ultra and Experimental are always full: the
// user's rule - visuals above performance only there. No game state here: tests/test_water_resolution.cpp.

#include <algorithm>
#include <cmath>

namespace rr::sim {

// Pixels of the water's own picture by preset (Low, Medium, High): the water as sharp as at 1920x1080, at 2560x1440 and at three
// quarters of 3840x2160 on a side. A first version (1.0, 1.6 and 2.5 MP; 0.4 to 0.55 at 4K) turned the drops' lenses into pale
// blobs on the bench: no preset now draws the water less sharp than a 1080p player sees it at full size.
inline constexpr double kWaterPixelBudget[3] = {1920.0 * 1080.0, 2560.0 * 1440.0, 2880.0 * 1620.0};
inline constexpr double kWaterScaleMin = 0.5;
inline constexpr double kWaterScaleFull = 0.95;

// The scale on each side of the output (0.5 .. 1) for quality `q` (0 Low .. 4 Experimental) and an output of w x h pixels.
// `forced` > 0: a test's own (override waterscale), clamped the same way.
inline double WaterScale(int q, int w, int h, double forced = 0.0) {
    if (w <= 0 || h <= 0) return 1.0;
    double s = 1.0;
    if (forced > 0.0) {
        s = forced;
    } else if (q >= 0 && q <= 2) {
        s = std::sqrt(kWaterPixelBudget[q] / (static_cast<double>(w) * static_cast<double>(h)));
    }
    s = std::clamp(s, kWaterScaleMin, 1.0);
    return s >= kWaterScaleFull ? 1.0 : s;
}

// The water picture's size for a scale (at least 16 pixels a side).
inline int WaterSide(int outSide, double scale) {
    return std::max(16, static_cast<int>(std::lround(static_cast<double>(outSide) * scale)));
}

} // namespace rr::sim
