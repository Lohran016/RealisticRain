#pragma once

#include <cmath>

namespace rr::sim {

// The reference water's ride with a door window's glass that a picture follower moves (2026-11-17, the user: "essa chuva nova não está
// sendo limpada quando abaixa o vidro"; RainSystem moves the maps by gfx::FxWater::Remap). Every copy of a map must be exact - a move
// by a fraction of a texel is a linear read that blurs a little at each step, and a window going down and up is hundreds of steps - so the
// glass's move is taken in whole steps: the drops, the trail and the micro map by `step` (two of the water map's texels, one of the micro
// map's), the thick water by `thickStep` (one of its own, coarser map's texels). What waits is drawn by reading the maps that much
// higher (composite.hlsl FxLook: CompositeConstants::fxWindow), so the water rides with the glass smoothly.
struct FxWindowRide {
    // m: `moved` is kept within this. The micro droplets' cells ride with it (composite.hlsl FxMicroDots, FxMicro) and their places are
    // hashed from the cell's index, so a wrap deals them anew: a window's travel goes down and comes back, and only what a follower's
    // reset loses adds up - 26 m of that is never reached in a session. (Float precision at 26 m: a few micrometres.)
    static constexpr double kWrap = 26.0;
    double carry = 0.0; // m, + down the glass: its move the water has not made yet
    double moved = 0.0; // m, + down: the water's whole move made (within +-kWrap)
    double thick = 0.0; // m, + down: the thick water's move not made yet past the rest's

    struct Moves {
        double rest = 0.0;  // m, + down: the drops, the trail, the traces and the micro map, now
        double thick = 0.0; // m, + down: the thick water, now
    };

    // The glass moved `move` m (+ down) this frame.
    Moves Take(double move, double step, double thickStep) {
        Moves m;
        if (std::isfinite(move)) carry += move;
        if (step > 0.0 && std::isfinite(step)) {
            const double steps = std::trunc(carry / step);
            if (steps != 0.0) {
                m.rest = steps * step;
                carry -= m.rest;
                moved = std::fmod(moved + m.rest, kWrap);
                thick += m.rest;
            }
        }
        if (thickStep > 0.0 && std::isfinite(thickStep)) {
            const double steps = std::trunc(thick / thickStep);
            if (steps != 0.0) {
                m.thick = steps * thickStep;
                thick -= m.thick;
            }
        }
        return m;
    }

    void Reset() { *this = FxWindowRide{}; }
};

} // namespace rr::sim
