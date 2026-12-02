// entries: cs:CSWindowTop=window_top
// A door window's glass top edge, read on the GPU from the counts the composite made of the pane in the frame before (glass, opening
// and frame per band of the pane's height: shaders/composite.hlsl g_window) - the reading of src/simulation/window_reading.cpp
// WindowGlassEdge, one frame old instead of the three or so the CPU's read-back takes, and with no run to confirm. The composite
// draws the water and the condensation where the glass is now (2026-11-12, the user: "fazer a condensação e a chuva seguirem o vidro
// quando abaixa, pq eles ainda ficam com um atraso na hora de abaixar e subir").

cbuffer WindowTopCB : register(b0) {
    float4 g_pane; // x the pane's height as the composite drew it (m), y, z, w 0
};
RWByteAddressBuffer g_counts : register(u0);     // glass[32], open[32], frame[32], then the cells (not read here)
RWStructuredBuffer<float4> g_now : register(u1); // [0]: x the glass's top (m above the pane's bottom), y 1: read, z the kind (1 an
                                                 // edge, 2 closed, 3 all the way down), w the samples seen

static const uint kBands = 32u;       // sim::kWindowBands
static const uint kMinSamples = 8u;   // per band (window_reading.cpp)
static const float kOpenShare = 0.08f;

uint Glass(uint b) { return g_counts.Load(b * 4u); }
uint Open(uint b) { return g_counts.Load((kBands + b) * 4u); }
uint Frame(uint b) { return g_counts.Load((2u * kBands + b) * 4u); }
uint Samples(uint b) { return Glass(b) + Open(b) + Frame(b); }
// 0 unknown, 1 glass, 2 open, 3 frame
uint Classify(uint b) {
    uint n = Samples(b);
    if (n < kMinSamples) return 0u;
    if (Glass(b) * 2u >= n) return 1u;
    return Open(b) >= Frame(b) ? 2u : 3u;
}
float GlassFraction(int b) {
    if (b < 0 || b >= (int)kBands) return 0.0f;
    uint n = Samples((uint)b);
    return n >= kMinSamples ? (float)Glass((uint)b) / (float)n : 0.0f;
}

// The glass run under band `top`: how many bands down from it are glass, and whether it reaches below `lowest` (the lowest band seen).
// (No local array of the bands, and no index past its ends: fxc 10.0.26100 crashed on the first version.)
uint GlassRunBelow(int top, int lowest, out bool toBottom) {
    uint run = 0u;
    int b = top;
    toBottom = false;
    [loop] for (uint k = 0u; k < kBands; ++k) {
        if (b < 0) {
            toBottom = true;
            break;
        }
        if (Classify((uint)b) != 1u) {
            toBottom = b < lowest;
            break;
        }
        ++run;
        --b;
    }
    return run;
}

[numthreads(1, 1, 1)]
void CSWindowTop(uint3 id : SV_DispatchThreadID) {
    int lowest = -1, highest = -1;
    uint seen = 0u;
    [loop] for (uint b = 0u; b < kBands; ++b) {
        seen += Samples(b);
        if (Classify(b) == 0u) continue;
        if (lowest < 0) lowest = (int)b;
        highest = (int)b;
    }
    float4 result = float4(0.0f, 0.0f, 0.0f, (float)seen);
    float bandH = g_pane.x / (float)kBands;
    bool done = lowest < 0 || g_pane.x <= 0.0f;
    bool toBottom;
    // The edge: the highest glass band with an opening right above it, on a glass run at least three bands tall or reaching down to
    // the lowest band seen.
    [loop] for (int e = (int)kBands - 2; e >= 0; --e) {
        if (done) break;
        if (Classify((uint)e) != 1u || Classify((uint)e + 1u) != 2u) continue;
        uint run = GlassRunBelow(e, lowest, toBottom);
        if (run < 3u && !toBottom) continue;
        float top = clamp(bandH * ((float)e + GlassFraction(e) + GlassFraction(e + 1)), bandH * (float)e, bandH * (float)(e + 2));
        result = float4(top, 1.0f, 1.0f, (float)seen);
        done = true;
    }
    // Glass up to the frame: closed where the frame begins, unless an opening shows between them (lowered by less than a band).
    [loop] for (int f = (int)kBands - 2; f >= 0; --f) {
        if (done) break;
        if (Classify((uint)f) != 1u || Classify((uint)f + 1u) != 3u) continue;
        if (GlassRunBelow(f, lowest, toBottom) < 3u) continue;
        float open = (float)(Open((uint)f) + Open((uint)f + 1u));
        bool opening = open >= max((float)kMinSamples, kOpenShare * (float)Samples((uint)f));
        float top = clamp(bandH * ((float)f + GlassFraction(f) + GlassFraction(f + 1)), bandH * (float)f, bandH * (float)(f + 2));
        result = float4(top, 1.0f, opening ? 1.0f : 2.0f, (float)seen);
        done = true;
    }
    // No edge in view: closed when glass runs up to the pane's top...
    if (!done && highest >= (int)kBands - 2 && Classify((uint)max(highest, 0)) == 1u && GlassRunBelow(highest, lowest, toBottom) >= 3u) {
        result = float4(bandH * ((float)highest + GlassFraction(highest)), 1.0f, 2.0f, (float)seen);
        done = true;
    }
    // ...all the way down when the lower half is seen open with no glass below the top strip.
    if (!done) {
        uint openLow = 0u;
        bool glassLow = false;
        [loop] for (uint b2 = 0u; b2 < kBands - 3u; ++b2) {
            uint c = Classify(b2);
            if (c == 1u) glassLow = true;
            if (c == 2u && b2 < kBands / 2u) ++openLow;
        }
        if (!glassLow && openLow >= 4u) result = float4(bandH * (float)lowest, 1.0f, 3.0f, (float)seen);
    }
    g_now[0] = result;
}
