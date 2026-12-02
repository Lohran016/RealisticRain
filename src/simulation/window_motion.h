#pragma once
// A door window's glass followed from the composite's readings (sim::WindowGlassEdge), so that the water on it rides down and
// up with the glass smoothly. The game moves a window's glass at a steady speed while its key is held (0.15 m/s on the Volvo
// FH16 2012, session s141) and stops it at once; the readings come a few frames late, one per drawn frame, each quantised to
// the composite's sample rows (about 5 mm) and carrying the modelled camera's error (up to 20 mm while driving, the user's log).
//
// The glass's top edge is tracked in the cabin plane's v (m up the glass: the pane origin's v plus the height above the pane's
// bottom, stamped per reading), so a pane that grows or moves under calibration does not read as glass motion. Time is the
// motion clock: game time, not clamped like the simulation's, stopped in a pause.
//
// Still: readings within the noise tolerance of the level are noise. A run is confirmed by readings spanning confirmS beyond
// the tolerance on one side, over confirmQuanta quanta, along a fitted line at a speed the game moves windows at. A still
// level moves without a run only for an offset that lasts relevelS (a move too short or too slow to confirm).
// Moving: a least-squares line over the last fitS of readings; readings off it by more than the gate are dropped (a lasting,
// consistent set of them is taken as the truth). Every reading must also lie within maxSpeed x the time since the last accepted
// one of the tracker's estimate. A stop (the key let go: the game stops the glass at once) is weighed on every reading: each
// reading's innovation (how far it falls behind the line as it stood before it) against "stopped between readings j - 1 and j",
// under which the readings from j on fall behind by the speed x the time since; the posterior of a stop, with a prior of
// stopRate per second of run, gives the stop's probability and level (the mean of those readings). Over stopDecide the run is
// stopped there. The miss model is the rounding to the reading's sample row (flat over it) with a normal noise and a few odd readings
// on top; the run's noise is measured from readings older than the stop window, its lag-one correlation (the camera's error drifting
// while driving) widening it; stops are weighed once the line has stopAfterS of run behind it.
// A run keeps its way and a window's speed: a line the refit has slowed under minSpeed or turned round is that of a glass that
// stopped or turned back among the run's first readings, before a stop is weighed (a key tapped: the run is confirmed as the glass
// turns, and the line fitted over the way down and the way back lies almost flat). It is stopped where the newest readings are.
// End stops: closed (the closed glass's top, learnt from readings that show the glass meeting the frame) and down (the bottom
// a censored Down reading shows). The tracker never runs past the newest reading toward an end stop the readings have not
// shown: when the readings vanish (the edge hidden, the window off screen) it holds.
// The follower (Advance, every frame): the water shows the line at an aim time that follows the newest reading's (lead 0: a
// frame and a half past it at most, for a reading that comes late), advanced by the average frame time - the water is drawn a
// frame on, over the next frame's time, which the last frame's own time foretells worse than the average does - and a soft
// correction toward the newest reading's age. The target is that point of the line backed off by `backoff` along the run (a stop
// shows only once the line has passed the row the stopped glass reads on) and drawn toward a suspected stop's level as its chance
// firms up; the water moves by the line's step and a soft share of the way to the target, never back, never past the target, at
// most 1.5 x the line's step and a millimetre a frame. Still: it eases to the level (at most catchUp, or the last run's speed)
// and snaps onto it.
// A fresh tracker, or one whose window went unseen (no profile for unseenS: not on screen, not a settled view), takes the
// median of its first readings at once: nothing on screen moved.
// The closed top is the median of the first readings that show the glass meeting the frame, then their mean over the time since
// (closedAvgS at most): the camera's error moves no water and no cut. Still readings count as the camera's noise only once no run
// has grown out of them (noiseDelayS).
// The prompt top (Prompt, PromptReach): what lies INSIDE the glass and is drawn as a veil over all of it - the cabin's condensation -
// shows every centimetre the follower is behind as a strip of clear glass, and may step with the readings where the water may not.
// It goes by the follower's target along a run (not held back by the catching up, never ahead of the newest readings by more than
// their grain, and by readings off the line as soon as three of them agree: a glass that stopped, turned back or closed is where
// they say) and, while still, by the readings themselves for as
// long as they may be news - the newest two's mean: with two or more beyond the tolerance (a run or a turn back in the making, which
// the follower takes confirmS and more to follow), and for settleS after a run stopped (the stop is found a little late, and a
// glass raised right after it was lowered leaves that level inside the tolerance first). The glass lowered 6 cm and raised at
// once: the follower stood 30 mm under the rising glass's top for 0.25 s and caught up only as it closed (the user, 2026-11-10: "a
// condensação não acompanha o suficiente ficando um pouco para trás").

#include <cstdint>
#include <vector>

#include "simulation/window_reading.h"

namespace rr::sim {

struct WindowMotionParams {
    double quantum = 0.005;    // m: a reading's resolution until a reading states its own (one sampled pixel row in 4 at ~1.2 m, 1080p)
    double tolMin = 0.006;     // m: readings this close to a still level are its noise, at least...
    double tolMax = 0.04;      // ...and at most this: tolGain x the noise measured on the still readings
    double tolStart = 0.012;   // m: until the noise has been measured
    double tolGain = 1.5;
    double noiseDecayS = 4.0;  // s: the measured noise (the still readings' largest offset) forgets over this
    double confirmS = 0.12;    // s: a run is confirmed by readings spanning this...
    double confirmQuanta = 3.0; // ...over this many quanta of travel at least...
    double confirmClosedS = 0.06, confirmClosedQuanta = 2.0; // from the closed top, where the opening itself is seen
    double minSpeed = 0.06, maxSpeed = 0.8; // m/s ...at a speed the game moves a window at
    double fitResidual = 1.5;  // the candidates' rms off their line, at most this x max(quantum, noise): a straight run
    double relevelS = 0.3;     // s: a still level moves without a run only for an offset lasting this long
    double relevelJump = 0.05; // m: a new level farther than this is taken at once (the glass got there unseen), a nearer one eased to
    double gateMin = 0.03;     // m off the line: an outlier (or 3 x the noise, whichever is more)
    double outlierS = 0.25;    // s of outliers that agree with each other: the glass is where they are
    double fitS = 1.0;         // s of readings in the line (the game moves a glass at one speed: a long line is a steady one; over
                               // 0.5 s at 30 fps a refit moved its end by a millimetre, a step against the glass)
    double stopRate = 0.3;     // 1/s: the prior of a stop along a run (a key held for about 3 s)
    double stopDecide = 0.95;  // a stop this probable ends the run
    double stopBlendFrom = 0.3, stopBlendTo = 0.9; // the target is drawn toward a suspected stop's level over this range of its chance
    double stopWindowS = 0.25; // s: the newest readings a stop is looked for in
    double stopAfterS = 0.2;   // s of run before a stop is weighed (the line's speed from its first readings is off by up to 40 %)
    double noiseDelayS = 0.15; // s: a still reading counts as noise only once no run has grown out of it
    double noiseFloor = 0.0005; // m: the run's noise beyond the rounding, at least
    double oddShare = 0.03;    // share of readings taken as odd (anywhere within the gate) when a stop is weighed
    double backoff = 0.002;    // m: the water's aim behind the line along a run (a stop shows only once the line passes its row)
    double stopShare = 0.3;    // stopped as well: progress under this share of the line's prediction over the stop window
    double stopMinS = 0.1;     // s: the stop window, at least (else 2.5 x max(quantum, noise) / speed)
    double settleS = 0.3;      // s after a stop: the level is the mean of the readings since the stop
    double unseenS = 0.25;     // s without any profile: the window was not on screen (or not in a settled view)
    int acquireReadings = 3;   // a fresh or unseen window takes the median of its first readings at once
    double acquireKeepS = 0.5; // s: readings older than this are of an earlier look at the window, not of this one
    double acquireOpenS = 0.15; // s the readings must go on saying so before a glass that stood closed is taken as lowered
    double tau = 0.05;         // s: the follower's soft correction
    double catchUp = 0.35;     // m/s: the follower's speed cap while still (easing to a level)...
    double catchUpStep = 0.001; // m: ...and along a run, 1.5 x the line's step and this much more a frame (at most catchUp's)
    double snap = 0.0002;      // m: a still follower this close to the level snaps onto it
    double holdS = 0.3;        // s without an edge reading while moving: the glass is held where the readings left it
    double lateS = 0.1;        // s: a reading late by up to this (and a frame at most) does not stall the line's target
    double aimGain = 0.1;      // per frame: the aim time's pull toward the newest reading's age
    double hitch = 2.0;        // a frame this many times the average is a hitch: the aim moves by its own time
    int closedLearn = 5;       // readings of the glass meeting the frame in the median that places the closed top first...
    double closedAvgS = 8.0;   // s: ...then their mean, over this at most (the camera's error while driving moved a median by 10 mm)
    double promptSpeed = 0.16; // m/s: the speed a glass may start or turn back at unseen (PromptReach), at least
};

// One profile's reading, in the cabin plane's v.
struct WindowSample {
    double time = 0.0;           // s, motion clock of the frame the profile was captured in
    WindowEdgeKind kind = WindowEdgeKind::None; // None: the window was seen, its edge not (the tracker holds)
    double edgeV = 0.0;          // WindowEdge::top + paneBottomV
    bool frame = false;          // Closed: the glass was seen meeting the frame (edgeV is the closed glass's top)
    double paneBottomV = 0.0;    // the pane's bottom and top (cabin v) when the profile was captured
    double paneTopV = 0.0;
    double quantum = 0.0;        // m: the reading's resolution in that view (a sampled row of pixels along the glass); 0: the default
};

class WindowMotion {
public:
    enum class State { Still, Moving };

    explicit WindowMotion(WindowMotionParams p = {});
    void Reset();                         // a fresh pane: its first readings are taken at once
    void MarkUnseen() { unseen_ = true; } // the view was another: the next readings are taken at once
    void Add(const WindowSample& s);      // in capture order (older ones are dropped)
    // One frame: `now` the motion clock, `dt` its step (0 while paused: nothing moves). Returns how far the water moves down the
    // glass this frame (m, + down): the followed glass top's change, and the jumps of readings taken at once.
    double Advance(double now, double dt);
    // A fixed glass (rain_lab's --window-drop): placed without moving the water.
    void Place(double topV, bool closed, double paneBottomV, double paneTopV);
    // The glass as the game's own rain pane on it shows it (since 2026-11-12): the pane the game lays its raindrops on rides with the
    // glass from its first millimetre - in the door's seal too, where no reading sees the glass's edge (the Scania 113's glass went 55 mm
    // down before its first reading, 0.3 s) - and carries no camera noise. `travel`: the glass below the closed top (m, + down) in the
    // frame drawn at motion clock t; `seal`: how far the glass goes down before its edge comes out of the door's seal (m; its top is
    // hidden that deep when closed). While such samples keep coming (unseenS), Advance takes the glass from the newest, carried on by its
    // own speed to the frame drawn, and the readings only learn the closed top: the water moves with the glass's whole travel (the glass
    // that comes out of the seal is dry), the glass's top the follower shows (Shown, Travel: where the water is cut) is its edge out of
    // the seal - the travel less the seal. The water is at most twice the glass's step and 2 mm a frame from it (an odd sample never shows
    // as a jump). Readings take over where the samples left the glass.
    void Drive(double t, double travel, double seal);
    bool Driven() const { return drivenActive_; }
    // The glass's whole travel below its closed place this frame (m): driven, where the game's pane puts it; else its edge's and the seal.
    double GlassTravel() const { return drivenActive_ ? drivenTravelNow_ : (closedTopV_ - shown_ > 0.002 ? closedTopV_ - shown_ + drivenSeal_ : 0.0); }

    double Shown() const { return shown_; }           // the followed glass top (cabin v)
    double Target() const { return target_; }
    double Level() const { return level_; }
    double Speed() const { return state_ == State::Moving ? lineV_ : 0.0; } // m/s along v (negative: lowering)
    bool Closed() const { return closed_ && state_ == State::Still; }       // still at the closed top
    bool Known() const { return !fresh_; }
    State Current() const { return state_; }
    double ClosedTop() const { return closedTopV_; }
    bool ClosedTopLearnt() const { return frameTop_.Known(); }
    double Tolerance() const { return Tol(); }
    double Noise() const { return noise_; }
    double StopChance() const { return state_ == State::Moving ? pStop_ : 0.0; } // the suspected stop's probability
    double RunNoise() const { return StopNoise(); }                               // m: the run's noise beyond the rounding
    double Latency() const { return lat_; }                                       // s: the newest reading's age at a frame
    // How far the followed glass top is below the closed top (m): the travel shown.
    double Travel() const { return closedTopV_ - shown_; }
    // The glass's top as the newest readings put it (cabin v), stepping with them: for the condensation's veil, not for the water.
    double Prompt() const;
    // How far above Prompt the glass's top may stand at the frame drawn next (m): a still reading's tolerance, a sample row, and what
    // a glass that turned back unseen rises until two readings beyond the tolerance have come in.
    double PromptReach() const;

    // Events, for the log and the status: counts since Reset, and the last run's or stop's values.
    struct Events {
        // readings: Edge / Closed / Down ones added; rejected: beyond the reach of the estimate; outliers: off a run's line; runs and
        // stops; relevels: a still level moved without a run; taken: readings taken at once (the window unseen); retaken: lasting
        // outliers taken as the truth; holds: runs held where their readings vanished.
        std::uint64_t readings = 0, rejected = 0, outliers = 0, runs = 0, stops = 0, relevels = 0, taken = 0, retaken = 0, holds = 0;
        bool runStarted = false;  // set by Add when a run starts, cleared by TakeEvent
        bool stopped = false;     // set when a run stops (or a relevel / a reading taken at once moves the level)
        double runSpeed = 0.0;    // m/s along v, of the run started
    };
    const Events& Counts() const { return events_; }
    bool TakeRunStarted() { const bool r = events_.runStarted; events_.runStarted = false; return r; }
    bool TakeStopped() { const bool r = events_.stopped; events_.stopped = false; return r; }

private:
    struct Reading {
        double t = 0.0, e = 0.0;
        bool censored = false; // a Closed or Down reading: e is an end stop, not a point on a line
        double b = 0.0;        // Moving: how far it fell behind the line as the line stood before it (m, + behind)
        bool counted = false;  // Moving: its innovation is in the run's noise (the readings that confirmed the run have none)
    };
    // A fixed level read over and over through the camera's error (the closed glass's top): the median of the first readings, then a
    // slow average, so that neither the noise nor a quantum's step of a median moves it (it moves the spawns' cut, the sheet's top).
    struct SlowLevel {
        std::vector<double> first;
        double avg = 0.0, lastT = 0.0, since = 0.0;
        int count = 0;
        void Clear() { *this = SlowLevel{}; }
        void Add(double t, double x, int learn, double avgS);
        bool Known() const { return count >= 3; }
    };
    double Tol() const;
    double Gate() const;
    double StopNoise() const;
    double BeyondRounding(double miss) const;
    double LineAt(double t) const { return lineE_ + lineV_ * (t - lineT_); }
    double Clamp(double e) const;
    void UpdateClosedTop(const WindowSample& s, double& e);
    void Acquire(const WindowSample& s, double e);
    void StopAt(double level, double since, bool closed, bool settle);
    void TakeAt(double level, bool closed, bool jump);
    void AddStill(const WindowSample& s, double e);
    void AddMoving(const WindowSample& s, double e);
    void WeighStop();
    bool Fit(const std::vector<Reading>& r, double& v, double& eAt, double at, double& rms) const;
    void NoiseSample(double t, double offset);

    struct DrivenSample {
        double t = 0.0, travel = 0.0;
    };
    std::vector<DrivenSample> driven_; // Drive's samples of the last 0.3 s, newest last
    bool drivenActive_ = false;        // Advance took the glass from them
    double drivenSeal_ = 0.0;          // m: the newest sample's seal
    double waterTravel_ = 0.0;         // m: the water's travel with the glass while driven (Shown is it less the seal)
    double drivenTravelNow_ = 0.0;     // m: the glass's travel at the frame drawn, while driven

    WindowMotionParams p_;
    State state_ = State::Still;
    bool fresh_ = true, unseen_ = false;
    bool closed_ = false;           // the level is the closed top (follows it when it is re-learnt)
    double level_ = 0.0;
    double lineT_ = 0.0, lineE_ = 0.0, lineV_ = 0.0;
    double shown_ = 0.0, target_ = 0.0;
    double pendingJump_ = 0.0;      // m down: readings taken at once since the last Advance
    double newest_ = -1e30;         // capture time of the newest reading added
    double lastSeen_ = -1e30;       // of the newest profile (any kind)
    double lastAccepted_ = -1e30;   // of the newest reading the tracker accepted
    double newestEdgeT_ = -1e30;    // of the newest Edge reading on the line (Moving)
    bool endUp_ = false, endDown_ = false; // the newest readings show the glass at the closed top / all the way down
    double downV_ = -1e30;          // the bottom a Down reading showed (cabin v)
    double paneBottomV_ = 0.0, paneTopV_ = 0.0;
    double closedTopV_ = 0.0;
    double noise_ = -1.0, noiseAt_ = 0.0; // m: the still readings' largest offset (decaying), -1: none measured yet
    double noiseFrom_ = 0.0;        // the first noise sample's time
    double easeSpeed_ = 0.0;        // Still after a run: its speed, which the follower eases at (0: catchUp)
    double quantum_ = 0.005;        // m: the newest reading's resolution
    double runVar_ = 0.0;           // Moving: the innovations' mean square (m^2), from readings that fit the run
    double runVarX_ = 0.0;          // ... of their part beyond the rounding (m^2)
    double runCov_ = 0.0;           // ... and the mean product of consecutive such parts (their lag-one covariance, m^2)
    double lastB_ = 0.0;            // ... the last one
    double pStop_ = 0.0;            // Moving: the probability that the glass has stopped, from the newest readings
    double stopLevel_ = 0.0;        // ... and where (the posterior mean of the stop's levels)
    double stopSince_ = 0.0, stopSum_ = 0.0; // ... the most probable stop's first reading time and its readings' sum and count
    int stopCount_ = 0;
    double tAim_ = 0.0;             // Moving: the time on the line the water is shown at
    double runFrom_ = 0.0;          // Moving: when the run was confirmed
    double runV0_ = 0.0;            // Moving: the speed it was confirmed at (m/s along v): the run's way, and a window's speed
    double lat_ = -1.0;             // s: the newest profile's age at a frame (averaged; -1 until measured)
    double latSeen_ = -1e30;        // the profile time it was last measured with
    double frameAvg_ = 0.0;         // s: the average frame time (hitches left out)
    int longFrames_ = 0;            // frames in a row over `hitch` times that average (three: the frame rate changed)
    double settleSince_ = -1e30;    // Still after a stop: readings since this time refine the level
    double settleSum_ = 0.0;
    int settleCount_ = 0;
    std::vector<Reading> hist_;     // Moving: the line's readings
    std::vector<Reading> cand_;     // Still: readings beyond the tolerance (a run or a new level in the making)
    std::vector<Reading> outl_;     // Moving: readings off the line
    std::vector<Reading> acquire_;  // a fresh / unseen window's first readings
    std::vector<Reading> stillNoise_; // Still: readings within the tolerance, waiting noiseDelayS to count as noise (e = offset)
    Reading recent_[2];             // the newest two readings the tracker took in, the newest first (Prompt)
    int recentCount_ = 0;
    SlowLevel frameTop_;            // the closed top seen where the glass meets the frame
    SlowLevel closedSeen_;          // the top of the glass seen in Closed readings without the frame (a lower bound)
    Events events_;
};

// Splits a run of moves into whole rows of a grid and what is left: the water's fields move by whole rows (an exact copy: no
// blur, a seed moves with its texel), and the rest - under a row either way - is drawn as an offset where the fields are read.
// A row moves only once a whole one has gathered, so a glass that stops and goes back does not shift rows to and fro (each
// shift drops the row that leaves the pane).
struct RowCarry {
    double residual = 0.0; // m, + down: the move not made in whole rows (|residual| < one row)
    int Take(double metres, double rowMetres);
};

} // namespace rr::sim
