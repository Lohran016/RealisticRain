#pragma once
// The head aimed at a heading and pitch with mouse counts (the test harness's look_to): one burst of counts, then a wait for
// the game to have taken them and the head to stand still, then the next burst from where the head got to. The counts per
// degree are learnt from each burst's effect (the game's mouse sensitivity is the player's setting), so the second burst
// already lands within a degree or so. An axis that does not move for a burst sent toward it is at the game's limit there
// (the interior camera's pitch stops short of straight up): that axis is done, and the aim ends as "limit".
// The scripts turned the head with the look keys, 1.3 s a step and up to 30 steps, and with mouse counts whose effect they
// read back from the status file twice a second: a view took 3 to 9 s to aim (session s124, 2026-11-05).
// No game state here: tests/test_look_controller.cpp drives it with a modelled head.

#include <algorithm>
#include <cmath>

namespace rr::dev {

class LookController {
public:
    enum class State { Idle, Moving, Done, Limit, Timeout };
    struct Counts {
        long dx = 0, dy = 0; // mouse counts to give the game: +dx turns right, +dy looks down
    };

    static constexpr double kGain = 0.9;         // of the counts the error asks for, per burst (a little short: no overshoot)
    static constexpr double kStillRate = 4.0;    // deg/s: the head turning slower than this stands still
    static constexpr double kStillDeg = 0.05;    // ... or moving less than this in a frame (high frame rates)
    static constexpr int kStillFrames = 3;       // still this many frames in a row (and kStillTime) ...
    static constexpr double kStillTime = 0.06;   // ... and this long: the head has stopped
    static constexpr int kSettleFrames = 3;      // stopped and within the tolerance this many frames in a row: done
    // The game takes a burst's counts and the telemetry shows the head move a few frames later (session s125: the aim ended
    // as "limit" 3 frames after its first burst, before the head had moved, and the head then went the whole way): a burst
    // is read once the head has moved and stopped again, or after kStartWait without any movement (an axis at its limit).
    static constexpr double kStartWait = 0.35;   // s
    static constexpr double kMaxWait = 1.2;      // s: a burst's effect is read after at most this long
    static constexpr double kTimeout = 6.0;      // s
    static constexpr long kMaxBurst = 3000;      // counts per axis and burst
    // The game stops the head short of the back on either side (the Ford Bronco of American Truck Simulator: 159.7 deg to the left,
    // 149.7 to the right; trucks sooner), so the way from one side to the other is through the front. Taken the short way round, the
    // aim from the left window (91 deg) to the right one (-106) ran into the limit behind the driver; that burst's shortfall was
    // learnt as the counts per degree, the next burst overshot through a whole turn and taught the other sign, and every aim after
    // it went the wrong way (session 146n, 2026-11-10: the dashboard's pictures taken looking back). Across the back only for a
    // hop this short, where the head evidently can be on both sides of it.
    static constexpr double kBackHop = 60.0;     // deg

    void Start(double headingDeg, double pitchDeg, double toleranceDeg) {
        state_ = State::Moving;
        targetH_ = Wrap(headingDeg);
        targetP_ = pitchDeg;
        tol_ = std::clamp(toleranceDeg, 0.2, 10.0);
        elapsed_ = 0.0;
        settled_ = 0;
        wait_ = 0;
        bursts_ = 0;
        limitH_ = limitP_ = false;
        haveLast_ = false;
        started_ = false;
        stillFrames_ = 0;
        stillTime_ = 0.0;
        sentX_ = sentY_ = 0;
    }
    void Stop() {
        if (state_ == State::Moving) state_ = State::Idle;
    }

    // One frame: the head now (degrees: heading positive to the left, pitch positive up) and whether the counts sent are all
    // given to the game. Returns the counts to send now (zero while waiting).
    Counts Step(double dt, double headingDeg, double pitchDeg, bool countsPending) {
        Counts out;
        if (state_ != State::Moving) return out;
        elapsed_ += dt;
        heading_ = headingDeg;
        pitch_ = pitchDeg;
        const double step = haveLast_ ? std::max(std::fabs(Wrap(headingDeg - lastH_)), std::fabs(pitchDeg - lastP_)) : 0.0;
        const bool moving = haveLast_ && step > kStillDeg && step > kStillRate * std::max(dt, 1e-4);
        lastH_ = headingDeg;
        lastP_ = pitchDeg;
        haveLast_ = true;
        if (moving) {
            stillFrames_ = 0;
            stillTime_ = 0.0;
        } else {
            ++stillFrames_;
            stillTime_ += dt;
        }
        const bool stopped = stillFrames_ >= kStillFrames && stillTime_ >= kStillTime;
        const double direct = targetH_ - headingDeg, round = Wrap(direct);
        const bool acrossBack = std::fabs(round) <= kBackHop && round != direct;
        const double errH = acrossBack ? round : direct, errP = targetP_ - pitchDeg;
        if (countsPending) return out; // the last burst is still being given to the game
        if (wait_ > 0) {
            waitTime_ += dt;
            if (moving) started_ = true;
            const bool read = (started_ && stopped) || (!started_ && waitTime_ >= kStartWait) || waitTime_ >= kMaxWait;
            if (!read) return out;
            wait_ = 0;
            Learn(headingDeg, pitchDeg, errH, errP);
        }
        const bool okH = std::fabs(errH) <= tol_ || limitH_, okP = std::fabs(errP) <= tol_ || limitP_;
        if (okH && okP) {
            if (stopped && ++settled_ >= kSettleFrames) state_ = limitH_ || limitP_ ? State::Limit : State::Done;
            return out;
        }
        settled_ = 0;
        if (elapsed_ > kTimeout) {
            state_ = State::Timeout;
            return out;
        }
        if (!stopped) return out; // the head still eases toward the last burst's end
        out.dx = okH ? 0 : std::clamp(std::lround(signH_ * cpdH_ * errH * kGain), -kMaxBurst, kMaxBurst);
        out.dy = okP ? 0 : std::clamp(std::lround(signP_ * cpdP_ * errP * kGain), -kMaxBurst, kMaxBurst);
        if (out.dx == 0 && out.dy == 0) return out;
        fromH_ = headingDeg;
        fromP_ = pitchDeg;
        sentX_ = out.dx;
        sentY_ = out.dy;
        errBeforeH_ = errH;
        errBeforeP_ = errP;
        burstAcrossBack_ = acrossBack;
        wait_ = 1;
        waitTime_ = 0.0;
        started_ = false;
        ++bursts_;
        return out;
    }

    State GetState() const { return state_; }
    const char* StateName() const {
        switch (state_) {
        case State::Idle: return "idle";
        case State::Moving: return "moving";
        case State::Done: return "done";
        case State::Limit: return "limit";
        case State::Timeout: return "timeout";
        }
        return "?";
    }
    double TargetHeading() const { return targetH_; }
    double TargetPitch() const { return targetP_; }
    double Heading() const { return heading_; }
    double Pitch() const { return pitch_; }
    double Elapsed() const { return elapsed_; }
    int Bursts() const { return bursts_; }
    double CountsPerDegreeH() const { return signH_ * cpdH_; }
    double CountsPerDegreeP() const { return signP_ * cpdP_; }
    bool LimitH() const { return limitH_; }
    bool LimitP() const { return limitP_; }

    static double Wrap(double deg) { return deg - 360.0 * std::floor((deg + 180.0) / 360.0); }

private:
    // What the last burst did: counts per degree (with their sign) on each axis it was sent on. An axis still outside the
    // tolerance that stood still is at its limit, and so is one that moved less than a quarter of what its counts per degree,
    // once learnt, promised (the limit reached part of the way). Session s126: three roof aims a degree or two past the
    // limit never ended (19 bursts, 6 s timeout) - the old rule wanted an error of twice the tolerance before it.
    // Once learnt, the counts per degree are the player's setting and stay: a burst that moved the head much less or much more
    // than they promised, or the other way (a limit reached part of the way; a move read across the back), teaches nothing by
    // itself - short of its promise with the error still there, it found the limit. Only a second burst in a row that says the
    // same new thing is believed (the setting changed, or the first value was learnt from a burst cut short).
    void Learn(double h, double p, double errH, double errP) {
        const double dH = burstAcrossBack_ ? Wrap(h - fromH_) : h - fromH_, dP = p - fromP_;
        LearnAxis(sentX_, dH, errBeforeH_, errH, cpdH_, signH_, learntH_, limitH_, otherH_);
        LearnAxis(sentY_, dP, errBeforeP_, errP, cpdP_, signP_, learntP_, limitP_, otherP_);
        sentX_ = sentY_ = 0;
    }
    void LearnAxis(long sent, double moved, double errBefore, double errAfter, double& cpd, double& sign, bool& learnt, bool& limit, double& other) const {
        if (sent == 0) return;
        const double promised = std::fabs(static_cast<double>(sent)) / cpd;
        const bool stalled = std::fabs(moved) <= 0.3 || (learnt && std::fabs(moved) < 0.25 * promised);
        if (stalled) {
            if (std::fabs(errBefore) > tol_ && std::fabs(errAfter) > tol_) limit = true;
            return;
        }
        const double c = static_cast<double>(sent) / moved;
        const bool agrees = !learnt || (c * sign > 0.0 && std::fabs(moved) >= 0.6 * promised && std::fabs(moved) <= 1.6 * promised);
        const bool repeated = other != 0.0 && c * other > 0.0 && std::fabs(c) >= 0.8 * std::fabs(other) && std::fabs(c) <= 1.25 * std::fabs(other);
        if (agrees || repeated) {
            sign = c < 0.0 ? -1.0 : 1.0;
            cpd = std::clamp(std::fabs(c), 0.2, 500.0);
            learnt = true;
            other = 0.0;
        } else {
            other = c;
            if (c * sign > 0.0 && std::fabs(moved) < 0.6 * promised && std::fabs(errAfter) > tol_) limit = true;
        }
    }

    State state_ = State::Idle;
    double targetH_ = 0.0, targetP_ = 0.0, tol_ = 1.0;
    // Counts per degree and their sign, kept from one aim to the next: +dx turns right (the heading falls), +dy looks down.
    double cpdH_ = 11.0, cpdP_ = 11.0, signH_ = -1.0, signP_ = -1.0;
    bool learntH_ = false, learntP_ = false; // the counts per degree measured on a burst that moved the head
    double otherH_ = 0.0, otherP_ = 0.0;     // what the last burst said instead, when it did not agree with them (0: nothing)
    bool burstAcrossBack_ = false;           // the last burst was sent the short way across the back
    double elapsed_ = 0.0, heading_ = 0.0, pitch_ = 0.0, lastH_ = 0.0, lastP_ = 0.0, fromH_ = 0.0, fromP_ = 0.0;
    double errBeforeH_ = 0.0, errBeforeP_ = 0.0, waitTime_ = 0.0, stillTime_ = 0.0;
    long sentX_ = 0, sentY_ = 0;
    int settled_ = 0, wait_ = 0, bursts_ = 0, stillFrames_ = 0;
    bool limitH_ = false, limitP_ = false, haveLast_ = false, started_ = false;
};

} // namespace rr::dev
