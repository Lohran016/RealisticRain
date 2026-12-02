#include "test_framework.h"

#include <algorithm>
#include <cmath>

#include "simulation/window_reading.h"

using namespace rr::sim;

namespace {

constexpr double kPaneH = 0.78;
constexpr double kBandH = kPaneH / kWindowBands;

// What the composite counts in a side window whose glass top is `edge` above the seal: per band, the covered share of its
// height as glass, the rest as opening; `strip` bands at the top of the frame stay glass (a wind deflector); only bands
// [from, to] are in view.
WindowProfile Window(double edge, int strip = 0, int from = 0, int to = kWindowBands - 1, std::uint32_t perBand = 120) {
    WindowProfile p;
    for (int b = from; b <= to; ++b) {
        const double covered = std::clamp((edge - b * kBandH) / kBandH, 0.0, 1.0);
        p.glass[b] = b >= kWindowBands - strip ? perBand : static_cast<std::uint32_t>(std::lround(covered * perBand));
        p.open[b] = perBand - p.glass[b];
    }
    return p;
}

} // namespace

RR_TEST(Window_ClosedReadsThePaneHeight) {
    const auto top = WindowGlassTop(Window(kPaneH), kPaneH);
    RR_CHECK(top.has_value());
    RR_CHECK_NEAR(*top, kPaneH, 1e-9);
    RR_CHECK(WindowProfileText(Window(kPaneH)) == std::string(kWindowBands, 'G'));
}

RR_TEST(Window_LoweredReadsItsEdge) {
    for (double edge : {0.62, 0.48, 0.3001, 0.17}) {
        const auto top = WindowGlassTop(Window(edge), kPaneH);
        RR_CHECK(top.has_value());
        if (top) RR_CHECK_NEAR(*top, edge, 0.25 * kBandH);
    }
}

RR_TEST(Window_TopStripDoesNotHoldTheReadingUp) {
    // A deflector two bands tall stays at the top while the glass goes down: closed and lowered read as without it.
    const auto closed = WindowGlassTop(Window(kPaneH, 2), kPaneH);
    RR_CHECK(closed.has_value() && std::fabs(*closed - kPaneH) < 1e-9);
    const auto lowered = WindowGlassTop(Window(0.40, 2), kPaneH);
    RR_CHECK(lowered.has_value());
    if (lowered) RR_CHECK_NEAR(*lowered, 0.40, 0.25 * kBandH);
}

RR_TEST(Window_NearlyAndFullyDown) {
    const auto nearly = WindowGlassTop(Window(0.045, 2), kPaneH); // under two bands of glass left above the seal
    RR_CHECK(nearly.has_value());
    if (nearly) RR_CHECK_NEAR(*nearly, 0.045, 0.25 * kBandH);
    const auto down = WindowGlassTop(Window(0.0, 2), kPaneH);
    RR_CHECK(down.has_value() && *down == 0.0);
}

RR_TEST(Window_EdgeOutOfViewGivesNoReading) {
    // Looking down at the door: glass up to the top of the picture, the pane's top unseen - closed or lowered alike.
    RR_CHECK(!WindowGlassTop(Window(kPaneH, 0, 0, 20), kPaneH).has_value());
    RR_CHECK(!WindowGlassTop(Window(0.70, 0, 0, 20), kPaneH).has_value());
    // Only the top of the pane in view, all open: the glass could be anywhere below.
    RR_CHECK(!WindowGlassTop(Window(0.20, 0, 24, kWindowBands - 1), kPaneH).has_value());
    RR_CHECK(!WindowGlassTop(WindowProfile{}, kPaneH).has_value());
}
