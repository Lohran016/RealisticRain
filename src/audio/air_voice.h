#pragma once
// The air conditioning's blower as samples: what a cabin's fan sounds like from the driver's seat, made on the spot (no sound
// file, no loop to hear). Nothing of Windows here: src/audio/air_sound.cpp plays it, the unit tests and rain_lab (--air-wav)
// run it as it is.
//
// A plain filtered noise reads as static (the first version, 2026-11-09: "parecendo um ruído qualquer"): the same at every moment
// and with no shape. A blower is three things at once, and all three follow the fan's speed:
//   - the air itself: a broad rush, strongest between 300 Hz and 2 kHz and falling away above, with the hollow colour of the
//     ducts (resonances near 1.1 and 2.3 kHz), a little of the cabin's rumble below and a little hiss at the grilles. It is never
//     still: each of its bands swells and sinks by itself a few times a second, as turbulent air does. Two rushes, one per ear,
//     that share nothing: air around the head, not a sound from one point;
//   - the fan: its wheel's blades pass the housing's tongue 34 times a turn - a narrow band of noise, the whirr that climbs when
//     the blower spins up and falls when it is switched off -, the motor hums at a few multiples of its turning, and the whole
//     rush flutters a little with each turn;
//   - the unevenness of the whole: a slow wander of its level.
// The fan turns 8 times a second at its slowest and 38 at full speed; every band's place and every part's level are set from that
// speed, so switching it on is heard as a fan starting, not as a noise fading in - and a lower intensity of the air conditioning
// (Climate AcIntensity: the speed sim::CabinFog's blower settles at) as a slower fan, quieter and lower.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rr {

class AirVoice {
public:
    static constexpr int kRate = 48000;
    // The level of the whole at full speed and volume 1 (RMS of full scale, -25 dBFS): its peaks then lie near -12 dBFS. The
    // setting's default (Climate AcVolume 0.25) plays it 12 dB lower.
    static constexpr double kFullRms = 0.056;

    AirVoice() { Calibrate(); }

    // `frames` stereo frames into `out` (left, right, left, ...). level 0..1: how hard the blower runs now - the fan's speed, so
    // its pitch as well as how much air; volume 0..1: the setting, 0 while the sound must not be heard (it fades in 0.1 s).
    void Fill(std::int16_t* out, int frames, float level, float volume) {
        const double lv = std::clamp(static_cast<double>(level), 0.0, 1.0), vol = std::clamp(static_cast<double>(volume), 0.0, 1.0);
        for (int i = 0; i < frames; ++i) {
            speed_ += (lv - speed_) * kSpeedStep;
            gain_ += (vol - gain_) * kGainStep;
            if ((count_++ & 31u) == 0u) Tune(speed_);
            double l = 0.0, r = 0.0;
            Frame(l, r);
            const double g = norm_ * gain_ * 32767.0;
            // A triangular dither of one step: the quiet settings would be rough with rounding.
            out[2 * i] = Quantize(l * g + 0.5 * (White(seedC_) + White(seedC_)));
            out[2 * i + 1] = Quantize(r * g + 0.5 * (White(seedC_) + White(seedC_)));
        }
    }

    // Nothing to hear now: the fan stands or the volume is down.
    bool Silent() const { return speed_ < 0.004 || gain_ < 0.0003; }
    double Speed() const { return speed_; } // the fan's speed as the sound has it (it lags the level by a third of a second)
    // The fan's turning (Hz) and its blades' passing (Hz) at a speed of 0..1.
    static double TurnHz(double speed) { return 8.0 + 30.0 * speed; }
    static double BladeHz(double speed) { return 34.0 * TurnHz(speed); }

private:
    // A state-variable filter (Chamberlin): low-pass and band-pass of the same input; f = 2 sin(pi fc / rate), damp = 1 / Q.
    struct Svf {
        double low = 0.0, band = 0.0;
        void Step(double in, double f, double damp) {
            low += f * band;
            band += f * (in - low - damp * band);
        }
    };
    // One ear's rush of air.
    struct Rush {
        std::uint32_t seed = 1;
        double b0 = 0.0, b1 = 0.0, b2 = 0.0; // the pink noise's poles
        double hpIn = 0.0, hpOut = 0.0;      // nothing under 80 Hz (no speaker moves air for it)
        Svf body, hump, duct, air, hiss;
        double swell[3] = {0.0, 0.0, 0.0};   // how each band swells and sinks now (the hump's, the ducts', the air's)
        double soft = 0.0;                   // the rush past its last low-pass: the cabin's trim takes the highs
    };

    static constexpr double kPi = 3.14159265358979323846;
    static constexpr double kSpeedStep = 1.0 / (0.30 * kRate); // the sound's own lag behind the level
    static constexpr double kGainStep = 1.0 / (0.10 * kRate);

    static double White(std::uint32_t& seed) { // xorshift32, -1..1
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<double>(seed) / 2147483648.0 - 1.0;
    }
    static double Coef(double hz) { return 2.0 * std::sin(kPi * std::min(hz, 7000.0) / kRate); }
    static double Pole(double hz) { return 1.0 - std::exp(-2.0 * kPi * hz / kRate); } // a one-pole low-pass's step
    // A low-passed white noise's deviation is 0.577 sqrt(a / (2 - a)): the scale that makes it 1.
    static double Unit(double pole) { return 1.0 / (0.57735 * std::sqrt(pole / (2.0 - pole))); }
    static std::int16_t Quantize(double v) { return static_cast<std::int16_t>(std::lround(std::clamp(v, -32767.0, 32767.0))); }

    // Every band's place and every part's level at fan speed s.
    void Tune(double s) {
        const double k = 0.62 + 0.38 * s; // the air's bands rise a little with its speed
        fBody_ = Coef(260.0 * k);
        fHump_ = Coef(520.0 * k);
        fDuct_ = Coef(1150.0 * k);
        fAir_ = Coef(2300.0 * k);
        fHiss_ = Coef(4200.0 * (0.7 + 0.3 * s));
        soft_ = Pole(2200.0 * k);
        fBlade_ = Coef(BladeHz(s));
        turnStep_ = 2.0 * kPi * TurnHz(s) / kRate;
        aRush_ = std::pow(s, 1.6);          // a fan's air noise grows faster than its speed
        aHiss_ = s;                         // the grilles hiss only when the air is fast
        aHum_ = 0.45 * std::pow(s, 1.2);
        aBlade_ = 0.40 * std::pow(s, 1.4);
    }

    double RushOf(Rush& c) {
        const double w = White(c.seed);
        c.b0 = 0.99765 * c.b0 + w * 0.0990460;
        c.b1 = 0.96300 * c.b1 + w * 0.2965164;
        c.b2 = 0.57000 * c.b2 + w * 1.0526913;
        const double pink = c.b0 + c.b1 + c.b2 + w * 0.1848;
        c.hpOut = kHp * (c.hpOut + pink - c.hpIn);
        c.hpIn = pink;
        c.body.Step(c.hpOut, fBody_, 1.25);
        c.hump.Step(c.hpOut, fHump_, 1.1);
        c.duct.Step(c.hpOut, fDuct_, 0.45);
        c.air.Step(c.hpOut, fAir_, 1.2);
        c.hiss.Step(w, fHiss_, 1.3);
        // Turbulence: each band's own slow swell (a deviation of about 1.5 dB, a few times a second), different in each ear.
        for (double& sw : c.swell) sw += kSwell * (White(c.seed) - sw);
        const double hump = 1.0 + 0.17 * std::clamp(c.swell[0] * kSwellNorm, -2.5, 2.5);
        const double duct = 1.0 + 0.20 * std::clamp(c.swell[1] * kSwellNorm, -2.5, 2.5);
        const double air = 1.0 + 0.22 * std::clamp(c.swell[2] * kSwellNorm, -2.5, 2.5);
        const double sum = 0.9 * c.body.low + 0.85 * hump * c.hump.band + 0.30 * duct * c.duct.band + 0.16 * air * c.air.band;
        c.soft += soft_ * (sum - c.soft);
        return c.soft + 0.02 * aHiss_ * air * c.hiss.band;
    }

    // One stereo frame, not yet scaled.
    void Frame(double& l, double& r) {
        turn_ += turnStep_;
        if (turn_ > 2.0 * kPi) turn_ -= 2.0 * kPi;
        // The motor's hum and the blades' whirr: the same in both ears (they come from behind the dashboard).
        const double hum = 0.50 * std::sin(2.0 * turn_) + 0.40 * std::sin(3.0 * turn_ + 0.6) + 0.30 * std::sin(4.0 * turn_ + 1.7) +
                           0.15 * std::sin(6.0 * turn_ + 0.3);
        blade_.Step(White(seedC_), fBlade_, 1.0 / 12.0);
        // The unevenness of the whole: a wander under 1 Hz, and the flutter of each turn of the wheel.
        slow_ += kWander * (White(seedC_) - slow_);
        const double flutter = 1.0 + 0.07 * std::sin(turn_) + 0.04 * std::sin(2.0 * turn_ + 1.1) + 0.06 * std::clamp(slow_ * kWanderNorm, -2.5, 2.5);
        const double common = aHum_ * hum + aBlade_ * blade_.band;
        l = aRush_ * flutter * RushOf(left_) + common;
        r = aRush_ * flutter * RushOf(right_) + 0.9 * common;
    }

    // The scale that puts the whole at kFullRms at full speed, measured on the voice itself (one second of it, once).
    void Calibrate() {
        left_.seed = 2463534242u;
        right_.seed = 88172645u;
        Tune(1.0);
        double sum = 0.0;
        const int warm = kRate / 2, n = kRate;
        for (int i = 0; i < warm + n; ++i) {
            double l = 0.0, r = 0.0;
            Frame(l, r);
            if (i >= warm) sum += l * l + r * r;
        }
        norm_ = kFullRms / std::max(std::sqrt(sum / (2.0 * n)), 1e-9);
        // Start from rest: no filter rings, the fan stands.
        const std::uint32_t sl = left_.seed, sr = right_.seed;
        left_ = Rush{};
        right_ = Rush{};
        left_.seed = sl;
        right_.seed = sr;
        blade_ = Svf{};
        slow_ = turn_ = 0.0;
        Tune(0.0);
    }

    // One-pole high-pass at 80 Hz; the bands' swell: a low-pass at 2.5 Hz of white noise; the whole's wander: one at 0.7 Hz; both
    // scaled to a deviation of 1.
    static inline const double kHp = std::exp(-2.0 * kPi * 80.0 / kRate);
    static inline const double kSwell = Pole(2.5);
    static inline const double kSwellNorm = Unit(Pole(2.5));
    static inline const double kWander = Pole(0.7);
    static inline const double kWanderNorm = Unit(Pole(0.7));

    Rush left_, right_;
    Svf blade_;
    std::uint32_t seedC_ = 521288629u, count_ = 0;
    double fBody_ = 0.0, fHump_ = 0.0, fDuct_ = 0.0, fAir_ = 0.0, fHiss_ = 0.0, fBlade_ = 0.0, turnStep_ = 0.0, soft_ = 0.0;
    double aRush_ = 0.0, aHiss_ = 0.0, aHum_ = 0.0, aBlade_ = 0.0;
    double turn_ = 0.0, slow_ = 0.0;
    double speed_ = 0.0, gain_ = 0.0, norm_ = 1.0;
};

} // namespace rr
