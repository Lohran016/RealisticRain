#include "test_framework.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <utility>

#include "dev/look_controller.h"

using rr::dev::LookController;

namespace {

// The game's interior head, modelled: mouse counts move the target of the head (countsPerDeg, the player's sensitivity;
// +dx turns right, +dy looks down, or up with the Y axis inverted), the head eases after it (first order, 60 ms), within
// its limits; the counts are given 400 per read, one read a frame. The counts taken reach the head lagFrames later (in the
// game the telemetry showed the head move only a few frames after the counts were taken: session s125).
struct Head {
    double heading = 0.0, pitch = 0.0, wantH = 0.0, wantP = 0.0;
    double countsPerDeg = 7.0, maxPitch = 55.0, minPitch = -60.0;
    double maxHeading = 1e9, minHeading = -1e9; // a car's head stops short of the back on either side
    bool invertY = false;
    int lagFrames = 0;
    long pendingX = 0, pendingY = 0;
    std::deque<std::pair<long, long>> taken;
    void Frame(double dt) {
        auto take = [](long& p) {
            const long t = std::clamp(p, -400L, 400L);
            p -= t;
            return t;
        };
        taken.emplace_back(take(pendingX), take(pendingY));
        if (static_cast<int>(taken.size()) <= lagFrames) return Ease(dt);
        const auto [dx, dy] = taken.front();
        taken.pop_front();
        wantH = std::clamp(wantH - dx / countsPerDeg, minHeading, maxHeading);
        wantP += (invertY ? 1.0 : -1.0) * dy / countsPerDeg;
        wantP = std::clamp(wantP, minPitch, maxPitch);
        Ease(dt);
    }
    void Ease(double dt) {
        const double k = 1.0 - std::exp(-dt / 0.06);
        heading += (wantH - heading) * k;
        pitch += (wantP - pitch) * k;
    }
    double Heading() const { return LookController::Wrap(heading); }
};

// Runs an aim until it ends (at most 10 s): the frames it took.
int Aim(LookController& c, Head& head, double h, double p, double tol = 1.0, double fps = 60.0) {
    c.Start(h, p, tol);
    const double dt = 1.0 / fps;
    int frames = 0;
    while (c.GetState() == LookController::State::Moving && frames < static_cast<int>(10.0 * fps)) {
        head.Frame(dt);
        const auto out = c.Step(dt, head.Heading(), head.pitch, head.pendingX != 0 || head.pendingY != 0);
        head.pendingX += out.dx;
        head.pendingY += out.dy;
        ++frames;
    }
    return frames;
}

} // namespace

RR_TEST(LookController_AimsWithAnUnknownSensitivity) {
    // 68 deg to the right, the player's sensitivity 7 counts a degree against the 11 assumed: within a degree in about a
    // second (the key-driven turns of the scripts took 3 to 9 s a view).
    Head head;
    LookController c;
    const int frames = Aim(c, head, -68.0, -3.0);
    std::printf("    68 deg right: %d frames (%.2f s), %d bursts, heading %.2f pitch %.2f, %.1f counts/deg\n", frames, frames / 60.0, c.Bursts(),
                head.Heading(), head.pitch, c.CountsPerDegreeH());
    RR_CHECK(c.GetState() == LookController::State::Done);
    RR_CHECK_NEAR(head.Heading(), -68.0, 1.0);
    RR_CHECK_NEAR(head.pitch, -3.0, 1.0);
    RR_CHECK(frames < 90); // 1.5 s: each burst waits until the head has stopped for 60 ms
    // The next aim starts from the learnt sensitivity: fewer bursts.
    const int bursts = c.Bursts();
    const int frames2 = Aim(c, head, 70.0, -3.0);
    std::printf("    then 70 deg left: %d frames, %d bursts\n", frames2, c.Bursts());
    RR_CHECK(c.GetState() == LookController::State::Done);
    RR_CHECK_NEAR(head.Heading(), 70.0, 1.0);
    RR_CHECK(c.Bursts() <= bursts);
}

RR_TEST(LookController_StopsAtThePitchLimit) {
    // Up at a roof hatch beyond the head's limit (55 deg): the pitch stops there and the aim ends as "limit", the heading on
    // its target.
    Head head;
    LookController c;
    const int frames = Aim(c, head, -40.0, 80.0);
    std::printf("    up 80 deg (limit 55): %s after %d frames, heading %.2f pitch %.2f\n", c.StateName(), frames, head.Heading(), head.pitch);
    RR_CHECK(c.GetState() == LookController::State::Limit);
    RR_CHECK(c.LimitP() && !c.LimitH());
    RR_CHECK_NEAR(head.pitch, 55.0, 1.0);
    RR_CHECK_NEAR(head.Heading(), -40.0, 1.0);
    RR_CHECK(frames < 120);
}

RR_TEST(LookController_TheShortWayRoundAndAnInvertedAxis) {
    // From 170 deg left to 170 deg right is 20 deg across the back, not 340; the Y axis inverted in the game's options is
    // learnt from the first burst.
    Head head;
    head.heading = head.wantH = 170.0;
    head.invertY = true;
    LookController c;
    const int frames = Aim(c, head, -170.0, 20.0);
    std::printf("    170 -> -170 deg, Y inverted: %s after %d frames, heading %.2f pitch %.2f\n", c.StateName(), frames, head.Heading(), head.pitch);
    RR_CHECK(c.GetState() == LookController::State::Done);
    RR_CHECK_NEAR(LookController::Wrap(head.Heading() - (-170.0)), 0.0, 1.0);
    RR_CHECK_NEAR(head.pitch, 20.0, 1.0);
    RR_CHECK(std::fabs(head.heading - 170.0) < 30.0); // it went 20 deg, not round the front
}

RR_TEST(LookController_FromOneSideToTheOtherThroughTheFront) {
    // The Ford Bronco's head stops at 159.7 deg to the left and 149.7 to the right. From its left window (91 deg) to its right
    // one (-106) the short way round is 163 deg across the back: the aim ran into the left limit, learnt 21.7 counts a degree
    // from the burst cut short, then +47.6 from a burst that overshot through a whole turn, and every aim after it went the
    // wrong way (session 146n). Through the front it is 197 deg; the counts per degree stay what they are.
    Head head;
    head.lagFrames = 3;
    head.countsPerDeg = 10.1;
    head.maxHeading = 159.7;
    head.minHeading = -149.7;
    LookController c;
    Aim(c, head, -23.8, 1.3, 2.0);
    Aim(c, head, 92.5, -16.8, 2.0);
    const int frames = Aim(c, head, -105.9, -2.7, 2.0);
    std::printf("    left window -> right window: %s after %d frames (%.2f s), %d bursts, heading %.2f, %.1f counts/deg\n", c.StateName(), frames,
                frames / 60.0, c.Bursts(), head.Heading(), c.CountsPerDegreeH());
    RR_CHECK(c.GetState() == LookController::State::Done);
    RR_CHECK_NEAR(head.Heading(), -105.9, 2.0);
    RR_CHECK_NEAR(c.CountsPerDegreeH(), -10.1, 1.0);
    // The rear window's centre lies past the right limit: found at the limit, and the counts per degree are not learnt from the
    // burst the limit cut short. Then ahead again.
    Aim(c, head, 0.0, -8.0, 2.0);
    RR_CHECK_NEAR(head.Heading(), 0.0, 2.0);
    const int frames2 = Aim(c, head, -165.7, -0.1, 2.0);
    std::printf("    ahead -> the rear window (past the limit): %s after %d frames, heading %.2f, %.1f counts/deg\n", c.StateName(), frames2, head.Heading(),
                c.CountsPerDegreeH());
    RR_CHECK(c.GetState() == LookController::State::Limit);
    RR_CHECK_NEAR(head.Heading(), -149.7, 1.0);
    RR_CHECK_NEAR(c.CountsPerDegreeH(), -10.1, 1.0);
    const int frames3 = Aim(c, head, 0.0, -24.0, 2.0);
    std::printf("    the rear window -> the dashboard: %s after %d frames, heading %.2f pitch %.2f\n", c.StateName(), frames3, head.Heading(), head.pitch);
    RR_CHECK(c.GetState() == LookController::State::Done);
    RR_CHECK_NEAR(head.Heading(), 0.0, 2.0);
    RR_CHECK_NEAR(head.pitch, -24.0, 2.0);
    // A setting that really changed (the player's sensitivity halved) is learnt again from two bursts that agree.
    head.countsPerDeg = 20.2;
    Aim(c, head, 60.0, -5.0, 2.0);
    const int frames4 = Aim(c, head, -60.0, -5.0, 2.0);
    std::printf("    sensitivity halved: %s after %d frames, heading %.2f, %.1f counts/deg\n", c.StateName(), frames4, head.Heading(), c.CountsPerDegreeH());
    RR_CHECK(c.GetState() == LookController::State::Done);
    RR_CHECK_NEAR(head.Heading(), -60.0, 2.0);
    RR_CHECK_NEAR(c.CountsPerDegreeH(), -20.2, 2.0);
}

RR_TEST(LookController_ATargetJustPastTheLimit) {
    // A roof's centre 1.9 deg above the head's limit (Renault T, session s126: 19 bursts and the 6 s timeout, the error
    // never twice the tolerance): found at the limit within a second, after an aim that learnt the counts per degree, and
    // on a first aim.
    for (const bool warm : {true, false}) {
        Head head;
        head.lagFrames = 3;
        head.countsPerDeg = 10.1;
        head.maxPitch = 44.4;
        LookController c;
        if (warm) Aim(c, head, -30.0, 20.0);
        const int frames = Aim(c, head, -77.9, 46.33);
        std::printf("    %s: up 46.33 (limit 44.4): %s after %d frames (%.2f s), %d bursts, pitch %.2f\n", warm ? "learnt" : "first aim", c.StateName(), frames,
                    frames / 60.0, c.Bursts(), head.pitch);
        RR_CHECK(c.GetState() == LookController::State::Limit);
        RR_CHECK(c.LimitP() && !c.LimitH());
        RR_CHECK_NEAR(head.pitch, 44.4, 0.5);
        RR_CHECK_NEAR(head.Heading(), -77.9, 1.0);
        RR_CHECK(frames < 90);
    }
}

RR_TEST(LookController_WaitsForTheHeadToStartMoving) {
    // The telemetry shows the head move a few frames after the game took the counts (session s125: the aim ended as
    // "limit" before the head moved). At 400 fps (a paused game) with 6 frames of lag and at 60 fps with 3: the aim waits
    // for the movement, lands within the tolerance and takes no axis for one at its limit.
    for (const auto [fps, lag] : {std::pair{400.0, 6}, std::pair{60.0, 3}}) {
        Head head;
        head.lagFrames = lag;
        head.countsPerDeg = 10.1; // the game's, measured in s125
        LookController c;
        const int frames = Aim(c, head, -68.0, -3.0, 1.0, fps);
        std::printf("    68 deg right at %.0f fps, %d frames lag: %s after %d frames (%.2f s), %d bursts, heading %.2f, limit %d %d\n", fps, lag,
                    c.StateName(), frames, frames / fps, c.Bursts(), head.Heading(), c.LimitH(), c.LimitP());
        RR_CHECK(c.GetState() == LookController::State::Done);
        RR_CHECK(!c.LimitH() && !c.LimitP());
        RR_CHECK_NEAR(head.Heading(), -68.0, 1.0);
        RR_CHECK(frames / fps < 1.5);
        // Up past the pitch limit: still found, the heading kept.
        const int frames2 = Aim(c, head, -60.0, 80.0, 1.0, fps);
        std::printf("    then up 80 (limit 55): %s after %d frames (%.2f s), heading %.2f pitch %.2f\n", c.StateName(), frames2, frames2 / fps,
                    head.Heading(), head.pitch);
        RR_CHECK(c.GetState() == LookController::State::Limit);
        RR_CHECK(c.LimitP() && !c.LimitH());
        RR_CHECK_NEAR(head.pitch, 55.0, 1.0);
        RR_CHECK_NEAR(head.Heading(), -60.0, 1.0);
    }
}
