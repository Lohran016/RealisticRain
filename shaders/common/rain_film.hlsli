#ifndef RR_RAIN_FILM_HLSLI
#define RR_RAIN_FILM_HLSLI
// The rain's new film on the glass: the water the drops the simulation does not follow one by one bring (the rain's arrival over the
// particle budget, its mist, the water of its impact sheets; src/simulation/spawner.cpp filmDepositUmPerSec), laid patchily so that the
// glass never looks uniformly wet. shaders/fields.hlsl lays it in the film; where the water sheet is drawn, the sheet's events pass
// (shaders/sheet.hlsl CSSheetEvents) takes it instead, with the same patchiness, and the film does not get it there.
#include "common/random.hlsli"

// Smooth value noise in [0, 1) at p (lattice units): hashed lattice values, smoothstep-interpolated.
float RainValueNoise(float2 p, uint salt) {
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    int2 ii = int2(i) + int2(8192, 8192);
    float a = rr_unorm(rr_hash3((uint)ii.x, (uint)ii.y, salt));
    float b = rr_unorm(rr_hash3((uint)ii.x + 1u, (uint)ii.y, salt));
    float c = rr_unorm(rr_hash3((uint)ii.x, (uint)ii.y + 1u, salt));
    float d = rr_unorm(rr_hash3((uint)ii.x + 1u, (uint)ii.y + 1u, salt));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// The rain's film at glass point p (m: x from the pane's centre line, y up from its bottom edge) at time t (s): its deposit times this
// (0.55 .. 1.45, patches some 14 cm across that drift slowly).
float RainFilmPatch(float2 p, float t) { return 0.55f + 0.9f * RainValueNoise(p * 7.0f + float2(t * 0.15f, -t * 0.11f), 17u); }

// The value the sheet's events pass writes into its hand-over (shaders/sheet.hlsl g_handOut, mm handed to the film) over a cell where it
// took the rain this frame: the film adds no rain there and makes no drop in a block that touches it.
static const float kSheetHandRain = -1.0f;

#endif
