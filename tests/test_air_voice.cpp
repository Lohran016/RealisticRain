#include "test_framework.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "audio/air_voice.h"
#include "simulation/cabin_fog.h"

using rr::AirVoice;

namespace {

// `seconds` of the voice at a level and a volume, in the blocks the player uses.
std::vector<std::int16_t> Render(AirVoice& v, double seconds, float level, float volume) {
    const int frames = static_cast<int>(seconds * AirVoice::kRate);
    std::vector<std::int16_t> out(static_cast<size_t>(frames) * 2);
    for (int at = 0; at < frames; at += 1920) v.Fill(out.data() + 2 * static_cast<size_t>(at), std::min(1920, frames - at), level, volume);
    return out;
}

double Rms(const std::vector<std::int16_t>& s) {
    double sum = 0.0;
    for (std::int16_t x : s) sum += static_cast<double>(x) * x;
    return std::sqrt(sum / std::max<size_t>(s.size(), 1)) / 32767.0;
}

int Peak(const std::vector<std::int16_t>& s) {
    int p = 0;
    for (std::int16_t x : s) p = std::max(p, std::abs(static_cast<int>(x)));
    return p;
}

// The power of the two ears' mean in a 10 Hz band at `hz` (Goertzel over windows of a tenth of a second), as the square of the
// amplitude of the sine that would give it, of full scale.
double Band(const std::vector<std::int16_t>& s, double hz) {
    const int window = AirVoice::kRate / 10, frames = static_cast<int>(s.size() / 2);
    const double coeff = 2.0 * std::cos(2.0 * 3.14159265358979323846 * hz / AirVoice::kRate);
    double sum = 0.0;
    int count = 0;
    for (int at = 0; at + window <= frames; at += window, ++count) {
        double s1 = 0.0, s2 = 0.0;
        for (int i = 0; i < window; ++i) {
            const double x = 0.5 * (s[2 * static_cast<size_t>(at + i)] + s[2 * static_cast<size_t>(at + i) + 1]) / 32767.0;
            const double s0 = x + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        sum += (s1 * s1 + s2 * s2 - coeff * s1 * s2) / (0.25 * window * window);
    }
    return sum / std::max(count, 1);
}

double MeanBand(const std::vector<std::int16_t>& s, double from, double to, double step) {
    double sum = 0.0;
    int n = 0;
    for (double hz = from; hz <= to + 1e-6; hz += step, ++n) sum += Band(s, hz);
    return sum / std::max(n, 1);
}

double Db(double ratio) { return 10.0 * std::log10(std::max(ratio, 1e-30)); }

} // namespace

// The fan standing, or the volume down: nothing but the dither's one step.
RR_TEST(AirVoice_SilentWhenOff) {
    AirVoice off;
    RR_CHECK(Peak(Render(off, 0.5, 0.0f, 1.0f)) <= 1 && off.Silent());
    AirVoice muted;
    RR_CHECK(Peak(Render(muted, 0.5, 1.0f, 0.0f)) <= 1 && muted.Silent());
    // Switched off, it runs down to silence and says so (the device is closed on that).
    AirVoice v;
    Render(v, 3.0, 1.0f, 1.0f);
    RR_CHECK(!v.Silent());
    Render(v, 3.0, 0.0f, 1.0f);
    RR_CHECK(v.Silent() && Peak(Render(v, 0.2, 0.0f, 1.0f)) <= 2);
}

// At full speed: the level it was scaled to, no clipping, most of it low, two ears that share little, and the blades' whirr
// standing out of the rush around it - what tells a fan from a noise.
RR_TEST(AirVoice_SoundsLikeAFanAtFullSpeed) {
    AirVoice v;
    Render(v, 3.0, 1.0f, 1.0f); // spun up
    const auto s = Render(v, 4.0, 1.0f, 1.0f);
    const double rms = Rms(s);
    const int peak = Peak(s);
    double ll = 0.0, rr2 = 0.0, lr = 0.0;
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        ll += static_cast<double>(s[i]) * s[i];
        rr2 += static_cast<double>(s[i + 1]) * s[i + 1];
        lr += static_cast<double>(s[i]) * s[i + 1];
    }
    const double together = lr / std::sqrt(std::max(ll * rr2, 1e-30));
    const double low = MeanBand(s, 100.0, 400.0, 20.0), mid = MeanBand(s, 500.0, 1000.0, 50.0), high = MeanBand(s, 4000.0, 9000.0, 250.0);
    const double blade = AirVoice::BladeHz(1.0);
    const double whirr = Band(s, blade), around = 0.5 * (MeanBand(s, blade - 320.0, blade - 200.0, 40.0) + MeanBand(s, blade + 200.0, blade + 320.0, 40.0));
    const double hum = Band(s, 4.0 * AirVoice::TurnHz(1.0)), humAround = 0.5 * (Band(s, 4.0 * AirVoice::TurnHz(1.0) - 30.0) + Band(s, 4.0 * AirVoice::TurnHz(1.0) + 30.0));
    std::printf("    full speed, volume 1: RMS %.4f (%.1f dBFS), peak %.3f (%.1f dBFS), the ears' correlation %.2f\n", rms, 20.0 * std::log10(rms),
                peak / 32767.0, 20.0 * std::log10(peak / 32767.0), together);
    std::printf("    per 10 Hz: 100-400 Hz %.1f dB, 500-1000 Hz %.1f dB, 4-9 kHz %.1f dB (of full scale); the blades' whirr at %.0f Hz stands %.1f dB "
                "over the rush around it, the motor's hum at %.0f Hz %.1f dB\n",
                Db(low), Db(mid), Db(high), blade, Db(whirr / around), 4.0 * AirVoice::TurnHz(1.0), Db(hum / humAround));
    RR_CHECK(std::fabs(rms / AirVoice::kFullRms - 1.0) < 0.2);
    RR_CHECK(peak < 0.5 * 32767);
    RR_CHECK(together > -0.2 && together < 0.6);
    RR_CHECK(Db(low / high) > 24.0 && Db(low / high) < 36.0 && Db(mid / high) > 18.0 && std::fabs(Db(low / mid)) < 7.0); // the air: broad below 1 kHz, falling away above - neither a hiss nor a rumble
    RR_CHECK(Db(whirr / around) > 4.0 && Db(whirr / around) < 12.0);      // heard, not a whistle
    RR_CHECK(Db(hum / humAround) > 3.0);                                  // the motor under the air
}

// The fan's speed is the level: slower, the whirr sits lower and there is far less air; switched on, it spins up.
RR_TEST(AirVoice_FollowsTheFansSpeed) {
    AirVoice full, slow;
    Render(full, 3.0, 1.0f, 1.0f);
    Render(slow, 3.0, 0.4f, 1.0f);
    const auto f = Render(full, 3.0, 1.0f, 1.0f), s = Render(slow, 3.0, 0.4f, 1.0f);
    const double bladeSlow = AirVoice::BladeHz(0.4), bladeFull = AirVoice::BladeHz(1.0);
    const double atSlow = Db(Band(s, bladeSlow) / (0.5 * (MeanBand(s, bladeSlow - 200.0, bladeSlow - 120.0, 40.0) + MeanBand(s, bladeSlow + 120.0, bladeSlow + 200.0, 40.0))));
    const double atFullInSlow = Db(Band(s, bladeFull) / (0.5 * (MeanBand(s, bladeFull - 320.0, bladeFull - 200.0, 40.0) + MeanBand(s, bladeFull + 200.0, bladeFull + 320.0, 40.0))));
    std::printf("    level 0.4: RMS %.4f against %.4f at full speed; its whirr at %.0f Hz stands %.1f dB over the rush, nothing at the full speed's %.0f Hz "
                "(%.1f dB)\n",
                Rms(s), Rms(f), bladeSlow, atSlow, bladeFull, atFullInSlow);
    RR_CHECK(Rms(s) < 0.4 * Rms(f) && Rms(s) > 0.05 * Rms(f));
    RR_CHECK(atSlow > 4.0 && atSlow < 12.0 && atFullInSlow < 3.0);
    // Switched on from rest: a tenth of a second later the fan turns at about a quarter of its speed, three seconds later at all of it.
    AirVoice v;
    Render(v, 0.1, 1.0f, 1.0f);
    const double early = v.Speed();
    Render(v, 3.0, 1.0f, 1.0f);
    std::printf("    switched on: speed %.2f after 0.1 s, %.3f after 3.1 s\n", early, v.Speed());
    RR_CHECK(early > 0.15 && early < 0.45 && v.Speed() > 0.99);
}

// The air conditioning's intensity (Climate AcIntensity) is the speed the fan settles at, so its sound is a slower fan's: quieter and
// lower at each step down - the whirr where that speed puts it - under the volume setting, which stays the master. At the default, full
// speed, the voice gets exactly the level it got before the setting (the blower of sim::CabinFog, sample for sample).
RR_TEST(AirVoice_FollowsTheAcIntensity) {
    const double levels[4] = {0.25, 0.5, 0.75, 1.0};
    double rms[4] = {}, whirr[4] = {};
    for (int i = 0; i < 4; ++i) {
        // The level the plugin gives the voice: the cabin's blower, spun up with the air conditioning on at that intensity.
        rr::sim::CabinFog fog;
        fog.SetFanLevel(levels[i]);
        for (int k = 0; k < 600; ++k) fog.Step(1.0 / 60.0, 0.5, true);
        AirVoice v;
        const float level = static_cast<float>(fog.Blower());
        Render(v, 3.0, level, 1.0f);
        const auto s = Render(v, 3.0, level, 1.0f);
        const double blade = AirVoice::BladeHz(fog.Blower());
        rms[i] = Rms(s);
        whirr[i] = Db(Band(s, blade) / (0.5 * (MeanBand(s, blade - 200.0, blade - 120.0, 40.0) + MeanBand(s, blade + 120.0, blade + 200.0, 40.0))));
        std::printf("    intensity %.2f: blower %.3f, RMS %.4f (%.1f dB against full speed's kFullRms), the whirr at %.0f Hz %.1f dB over the rush\n",
                    levels[i], fog.Blower(), rms[i], 20.0 * std::log10(rms[i] / AirVoice::kFullRms), blade, whirr[i]);
        RR_CHECK_NEAR(fog.Blower(), levels[i], 1e-3);
        RR_CHECK(whirr[i] > 2.0 && whirr[i] < 12.0); // a fan at every speed, not a noise
        if (i > 0) RR_CHECK(rms[i] > 1.2 * rms[i - 1] && AirVoice::BladeHz(levels[i]) > AirVoice::BladeHz(levels[i - 1]) + 200.0);
    }
    // As a fan's noise goes with its speed: at the lowest intensity some 19 dB under full speed, at 0.75 some 4 dB.
    const double lowDb = 20.0 * std::log10(rms[0] / rms[3]), mostDb = 20.0 * std::log10(rms[2] / rms[3]);
    RR_CHECK(lowDb < -12.0 && lowDb > -30.0 && mostDb > -6.0 && mostDb < -2.0);
    // The volume setting still scales it all: half the volume, half the amplitude at the same intensity.
    {
        AirVoice a, b;
        Render(a, 3.0, 0.5f, 1.0f);
        Render(b, 3.0, 0.5f, 0.5f);
        RR_CHECK_NEAR(Rms(Render(b, 2.0, 0.5f, 0.5f)) / Rms(Render(a, 2.0, 0.5f, 1.0f)), 0.5, 0.03);
    }
    // At the default: the cabin's blower switched on and off, block by block as the player feeds it, against the old formula of it.
    rr::sim::CabinFog fog;
    AirVoice now, before;
    double old = 0.0;
    std::vector<std::int16_t> a(1920 * 2), b(1920 * 2);
    bool same = true;
    for (int k = 0; k < 200; ++k) {
        const bool on = k >= 10 && k < 120;
        fog.Step(0.04, 0.5, on);
        const double target = on ? 1.0 : 0.0;
        old = target + (old - target) * std::exp(-0.04 / (1.5 / 2.3));
        now.Fill(a.data(), 1920, static_cast<float>(fog.Blower()), 0.25f);
        before.Fill(b.data(), 1920, static_cast<float>(old), 0.25f);
        same = same && a == b;
    }
    RR_CHECK(same);
}

// A second of sound costs a few milliseconds of one thread.
RR_TEST(AirVoice_Cost) {
    AirVoice v;
    const auto t0 = std::chrono::steady_clock::now();
    Render(v, 5.0, 1.0f, 1.0f);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 5.0;
    std::printf("    one second of sound: %.2f ms\n", ms);
    RR_CHECK(ms < 60.0); // a generous bound for a loaded machine; a quiet one reads a few
}
