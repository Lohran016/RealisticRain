// The games' glass masks made smooth for drawing with (game::SmoothGlassMask, game/glass_maps.h): the stairs of a binary mask
// become the line they were cut from, a straight edge stays where it was, glass that fills its pane to the edge stays whole.

#include <cmath>

#include "game/glass_maps.h"
#include "test_framework.h"

using namespace rr::game;

namespace {

GameImage Blank(int w, int h, unsigned char v) {
    GameImage m;
    m.width = w;
    m.height = h;
    m.pixels.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), static_cast<char>(v));
    return m;
}

// Glass below the line y = slope x + at (in texels, a texel set when its centre lies below it): the way a slanted edge of a
// door glass comes in a game's mask.
GameImage Stairs(int w, int h, double slope, double at) {
    GameImage m = Blank(w, h, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (y + 0.5 > slope * (x + 0.5) + at) m.pixels[static_cast<std::size_t>(y) * w + x] = static_cast<char>(static_cast<unsigned char>(255));
    return m;
}

unsigned char At(const GameImage& m, int x, int y) { return static_cast<unsigned char>(m.pixels[static_cast<std::size_t>(y) * m.width + x]); }

// Where column x of the picture crosses its half level going down, in texels of the original from its top (-1: nowhere).
double CrossingDown(const GameImage& m, int x, int scale) {
    for (int y = 0; y + 1 < m.height; ++y) {
        const double a = At(m, x, y), b = At(m, x, y + 1);
        if (a < 127.5 && b >= 127.5) return (y + 0.5 + (127.5 - a) / (b - a)) / scale;
    }
    return -1.0;
}

// The half level against the line, over the columns away from the picture's sides (texels of the original): how far it lies
// from it at most, and the largest step it makes from one column of the picture to the next.
struct OffLine {
    double worst = 0.0, step = 0.0;
};
OffLine AgainstLine(const GameImage& m, int scale, double slope, double at) {
    OffLine o;
    double before = 0.0;
    for (int x = 16 * scale; x < m.width - 16 * scale; ++x) {
        const double y = CrossingDown(m, x, scale);
        if (y < 0.0) return OffLine{1e9, 1e9};
        const double off = y - (slope * ((x + 0.5) / scale) + at);
        o.worst = std::max(o.worst, std::fabs(off));
        if (x > 16 * scale) o.step = std::max(o.step, std::fabs(off - before));
        before = off;
    }
    return o;
}

} // namespace

RR_TEST(GlassMask_AStairBecomesASmoothLine) {
    const int scale = 4;
    for (const double slope : {0.3137, 0.45, 0.127}) {
        const GameImage raw = Stairs(128, 128, slope, 40.3);
        const GameImage smooth = SmoothGlassMask(raw, scale, 1.25);
        RR_CHECK_EQ(smooth.width, 128 * scale);
        RR_CHECK_EQ(smooth.height, 128 * scale);
        // The same picture hardly blurred is the stairs as they are: over half a texel off the line, in steps of a whole texel.
        const OffLine stairs = AgainstLine(SmoothGlassMask(raw, scale, 0.05), scale, slope, 40.3);
        RR_CHECK(stairs.worst > 0.45);
        RR_CHECK(stairs.step > 0.8);
        // Smooth, no step is left (under 0.06 of a texel from a column to the next: 0.2 mm on a 128 texel mask of a 0.45 m glass),
        // and the line lies within 0.3 of a texel of the one the stairs were cut from (measured: 0.15 to 0.26 - what stays is the
        // slow wave a binary mask of a slanted edge carries, not stairs).
        const OffLine line = AgainstLine(smooth, scale, slope, 40.3);
        RR_CHECK(line.step < 0.06);
        RR_CHECK(line.worst < 0.3);
    }
}

RR_TEST(GlassMask_AStraightEdgeStaysWhereItWas) {
    const int scale = 4;
    GameImage raw = Blank(64, 64, 0);
    for (int y = 20; y < 64; ++y)
        for (int x = 0; x < 64; ++x) raw.pixels[static_cast<std::size_t>(y) * 64 + x] = static_cast<char>(static_cast<unsigned char>(255));
    const GameImage smooth = SmoothGlassMask(raw, scale, 1.25);
    for (int x = 0; x < smooth.width; x += 17) RR_CHECK_NEAR(CrossingDown(smooth, x, scale), 20.0, 0.02);
    // ...and the glass goes on to the picture's border whole: nothing fades in from outside it.
    RR_CHECK_EQ(static_cast<int>(At(smooth, 5, smooth.height - 1)), 255);
    RR_CHECK_EQ(static_cast<int>(At(smooth, smooth.width - 1, smooth.height - 1)), 255);
    RR_CHECK_EQ(static_cast<int>(At(smooth, 5, 0)), 0);
}

RR_TEST(GlassMask_AFullMaskStaysFullAndNoMaskGivesNone) {
    const GameImage full = SmoothGlassMask(Blank(64, 128, 255), 4, 1.25);
    RR_CHECK_EQ(full.width, 256);
    RR_CHECK_EQ(full.height, 512);
    bool whole = true;
    for (const char c : full.pixels) whole = whole && static_cast<unsigned char>(c) == 255;
    RR_CHECK(whole);
    RR_CHECK_EQ(SmoothGlassMask(GameImage{}, 4, 1.25).width, 0);
    GameImage torn = Blank(8, 8, 255);
    torn.pixels.resize(10); // (fewer bytes than its size says)
    RR_CHECK_EQ(SmoothGlassMask(torn, 4, 1.25).width, 0);
}
