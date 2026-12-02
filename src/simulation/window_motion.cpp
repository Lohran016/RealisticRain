#include "simulation/window_motion.h"

#include <algorithm>
#include <cmath>

namespace rr::sim {

namespace {

constexpr double kNever = -1e30;

double Median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(m), v.end());
    if (v.size() % 2) return v[m];
    const double hi = v[m];
    return 0.5 * (hi + *std::max_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(m)));
}

// The log of the chance that a reading misses its glass by d (up to a constant): its rounding to a sample row 2h tall (uniform) and a
// normal miss of sigma on top - 0.5 (erfc((|d| - h) / (sigma sqrt 2)) - erfc((|d| + h) / (sigma sqrt 2))). Flat over the row for a
// small sigma (the rounding says nothing about where on its row the glass is), normal for a large one.
double LogMiss(double d, double h, double sigma) {
    const double a = (std::fabs(d) - h) / (sigma * 1.4142135623730951), b = (std::fabs(d) + h) / (sigma * 1.4142135623730951);
    if (a < 3.0) return std::log(std::max(0.5 * (std::erfc(a) - std::erfc(b)), 1e-300));
    // Far in the tail: erfc(a) ~ exp(-a^2) / (a sqrt(pi)), erfc(b) nothing beside it.
    return -a * a - std::log(2.0 * a * 1.7724538509055159);
}

// The same with a share `odd` of readings anywhere within +-reach (a mis-read band, a view that slips for a frame): no single reading,
// however far off, weighs more than that share allows.
double LogMissRobust(double d, double h, double sigma, double odd, double reach) {
    const double normal = LogMiss(d, h, sigma) + std::log1p(-odd), anywhere = std::log(odd * 2.0 * h / (2.0 * reach));
    const double hi = std::max(normal, anywhere);
    return hi + std::log(std::exp(normal - hi) + std::exp(anywhere - hi));
}

} // namespace

void WindowMotion::SlowLevel::Add(double t, double x, int learn, double avgS) {
    ++count;
    if (count <= learn) {
        // The median of the first few (an odd view among them does not count)...
        first.push_back(x);
        avg = Median(first);
        if (count == learn) {
            first.clear();
            since = t;
        }
    } else {
        // ...then the mean over the time since (the camera's error drifts over a second or so: readings are weighted by the time they
        // stand for, not by their number), which becomes an average over the last avgS once it spans that; a reading never moves it by
        // more than a 1/learn share.
        const double held = std::max(0.0, t - lastT);
        avg += (x - avg) * std::min(held / std::clamp(t - since, 1e-3, avgS), 1.0 / learn);
    }
    lastT = t;
}

WindowMotion::WindowMotion(WindowMotionParams p) : p_(p) { Reset(); }

void WindowMotion::Reset() {
    state_ = State::Still;
    fresh_ = true;
    unseen_ = false;
    closed_ = false;
    level_ = lineT_ = lineE_ = lineV_ = shown_ = target_ = pendingJump_ = easeSpeed_ = runV0_ = 0.0;
    runVar_ = runVarX_ = runCov_ = lastB_ = pStop_ = stopLevel_ = stopSince_ = stopSum_ = tAim_ = runFrom_ = frameAvg_ = 0.0;
    stopCount_ = 0;
    longFrames_ = 0;
    lat_ = -1.0;
    latSeen_ = kNever;
    quantum_ = p_.quantum;
    newest_ = lastSeen_ = lastAccepted_ = newestEdgeT_ = kNever;
    endUp_ = endDown_ = false;
    downV_ = kNever;
    paneBottomV_ = paneTopV_ = closedTopV_ = 0.0;
    noise_ = -1.0;
    noiseAt_ = noiseFrom_ = 0.0;
    settleSince_ = kNever;
    settleSum_ = 0.0;
    settleCount_ = 0;
    hist_.clear();
    cand_.clear();
    outl_.clear();
    acquire_.clear();
    stillNoise_.clear();
    recent_[0] = recent_[1] = Reading{};
    recentCount_ = 0;
    frameTop_.Clear();
    closedSeen_.Clear();
    events_ = {};
    driven_.clear();
    drivenActive_ = false;
}

void WindowMotion::Drive(double t, double travel, double seal) {
    if (!driven_.empty() && t <= driven_.back().t) return;
    // A sample no window gets to from the one before - faster than 1.5 x maxSpeed and 4 mm - is not the glass (a pane read in a frame
    // the view jumped in): left out, unless the samples before it are 0.3 s old (the glass moved unseen).
    if (!driven_.empty() && t - driven_.back().t < 0.3 &&
        std::fabs(std::max(travel, 0.0) - driven_.back().travel) > 1.5 * p_.maxSpeed * (t - driven_.back().t) + 0.004)
        return;
    drivenSeal_ = std::clamp(seal, 0.0, 0.2);
    driven_.push_back({t, std::max(travel, 0.0)});
    while (driven_.size() > 2 && driven_.front().t < t - 0.3) driven_.erase(driven_.begin());
}

double WindowMotion::Tol() const {
    // Until half a second of still readings has measured the noise, at least the starting tolerance.
    const bool measured = noise_ >= 0.0 && newest_ - noiseFrom_ >= 0.5;
    const double t = p_.tolGain * std::max(noise_, 0.0);
    return std::clamp(measured ? t : std::max(t, p_.tolStart), p_.tolMin, p_.tolMax);
}

double WindowMotion::Gate() const { return std::max(p_.gateMin, 3.0 * std::max(noise_, 0.0)); }

// The glass's top lies between the pane's bottom (all the way down) and the closed top.
double WindowMotion::Clamp(double e) const { return std::clamp(e, std::min(paneBottomV_, closedTopV_), closedTopV_); }

void WindowMotion::NoiseSample(double t, double offset) {
    if (noise_ < 0.0) {
        noise_ = 0.0;
        noiseFrom_ = t;
    }
    const double decayed = noise_ * std::exp(-std::max(0.0, t - noiseAt_) / p_.noiseDecayS);
    noise_ = std::max(decayed, std::fabs(offset));
    noiseAt_ = t;
}

// The closed glass's top: where readings saw the glass meet the frame, else at least the top of the glass seen in closed readings,
// else the pane's top less its margin (the pane measured on the closed glass). A still closed window follows it without moving its
// water (the water there reaches the cut, which moves with it, and the frame hides the rest).
void WindowMotion::UpdateClosedTop(const WindowSample& s, double& e) {
    const int learn = std::max(p_.closedLearn, 3);
    if (s.kind == WindowEdgeKind::Closed) {
        if (s.frame) {
            if (frameTop_.Known()) NoiseSample(s.time, s.edgeV - closedTopV_); // the same camera's error as the edge readings'
            frameTop_.Add(s.time, s.edgeV, learn, p_.closedAvgS);
        } else {
            closedSeen_.Add(s.time, s.edgeV, learn, p_.closedAvgS);
        }
    }
    double top = paneTopV_ - kPaneMargin;
    if (frameTop_.Known()) top = frameTop_.avg;
    else if (closedSeen_.Known()) top = std::max(top, closedSeen_.avg);
    if (top != closedTopV_) {
        const double d = top - closedTopV_;
        closedTopV_ = top;
        if (closed_ && state_ == State::Still && !fresh_) {
            level_ += d;
            shown_ += d;
            target_ += d;
        }
    }
    switch (s.kind) {
    case WindowEdgeKind::Closed: e = closedTopV_; break;
    case WindowEdgeKind::Edge: e = std::min(s.edgeV, closedTopV_); break; // an opening is seen: at most the closed top
    case WindowEdgeKind::Down: e = std::min(s.edgeV, closedTopV_); break;
    case WindowEdgeKind::None: break;
    }
}

void WindowMotion::Add(const WindowSample& s) {
    if (s.time < newest_) return; // older than a reading taken
    // Another window altogether - the pane's top a hand's width from where the last reading had it: another vehicle's, read through
    // the same tracker. After a truck change the closed top learnt on the vehicle before stayed for the 8 s its mean runs over, 2.3 m
    // off (session sw17, 2026-11-12). Nothing learnt holds: the tracker starts afresh.
    if (!fresh_ && newest_ > kNever && std::fabs(s.paneTopV - paneTopV_) > 0.15) {
        const Events kept = events_;
        Reset();
        events_ = kept;
    }
    // Unseen: no profile for unseenS, and for more than two and a half frames (at 5 frames a second every frame is 0.2 s on).
    if (!fresh_ && s.time - lastSeen_ > std::max(p_.unseenS, 2.5 * frameAvg_)) unseen_ = true;
    newest_ = s.time;
    lastSeen_ = s.time;
    paneBottomV_ = s.paneBottomV;
    paneTopV_ = s.paneTopV;
    if (s.quantum > 0.0) quantum_ = std::clamp(s.quantum, 0.0005, 0.02);
    double e = 0.0;
    UpdateClosedTop(s, e);
    if (s.kind == WindowEdgeKind::None) return; // seen, the edge not: hold
    ++events_.readings;
    if (s.kind == WindowEdgeKind::Down) downV_ = s.edgeV;
    if (drivenActive_) return; // the game's pane on the glass leads: the readings learn the closed top only
    if (fresh_ || unseen_) {
        Acquire(s, e);
        return;
    }
    // However long an odd value lasts, it must be reachable from the tracker's estimate at the fastest a window moves.
    const double model = state_ == State::Moving ? Clamp(LineAt(s.time)) : level_;
    const double reach = p_.maxSpeed * std::max(0.0, s.time - lastAccepted_) + Gate();
    if (std::fabs(e - model) > reach && !(s.kind == WindowEdgeKind::Closed && closed_)) {
        ++events_.rejected;
        return;
    }
    recent_[1] = recent_[0];
    recent_[0] = {s.time, e, s.kind != WindowEdgeKind::Edge};
    recentCount_ = std::min(recentCount_ + 1, 2);
    if (state_ == State::Still) AddStill(s, e);
    else AddMoving(s, e);
}

void WindowMotion::Acquire(const WindowSample& s, double e) {
    // Readings of an earlier look at the window are not this one's: one or two taken as the head turned away stayed here, and
    // the first reading of the next look, seconds later, completed the set with them.
    // (at a few frames a second - a recording step, a stall - three readings in a row span more than that: four frames, then)
    const double keep = std::max(p_.acquireKeepS, 4.0 * frameAvg_);
    while (!acquire_.empty() && s.time - acquire_.front().t > keep) acquire_.erase(acquire_.begin());
    acquire_.push_back({s.time, e, s.kind == WindowEdgeKind::Closed});
    if (static_cast<int>(acquire_.size()) < std::max(p_.acquireReadings, 1)) return;
    std::vector<double> es;
    int closedCount = 0;
    for (const Reading& r : acquire_) {
        es.push_back(r.e);
        closedCount += r.censored ? 1 : 0;
    }
    const bool closed = closedCount * 2 > static_cast<int>(acquire_.size());
    const double m = closed ? closedTopV_ : Median(es);
    // A glass that stood closed and is read as lowered when it is seen again: taken only once the readings have said so for
    // acquireOpenS. In the middle of a fast turn of the head the game's glass is not where the pane is drawn for a few frames,
    // and the pane reads as an opening from top to bottom: three such frames in a row (20 ms) put a closed window 0.75 m down,
    // dry for the 2.5 s the tracker then needed to believe the closed glass again (session 161a, DAF XG and Scania S).
    if (!fresh_ && closed_ && state_ == State::Still && !closed && std::fabs(m - level_) > Tol() && s.time - acquire_.front().t < p_.acquireOpenS) {
        if (acquire_.size() > 64) acquire_.erase(acquire_.begin());
        return;
    }
    const bool wasFresh = fresh_;
    acquire_.clear();
    fresh_ = unseen_ = false;
    lastAccepted_ = s.time;
    // A window seen again where it was keeps its level: only a glass that moved while unseen is taken at once.
    if (wasFresh || state_ == State::Moving || closed != closed_ || std::fabs(m - level_) > Tol()) TakeAt(m, closed, !wasFresh);
}

void WindowMotion::TakeAt(double level, bool closed, bool jump) {
    state_ = State::Still;
    stillNoise_.clear();
    easeSpeed_ = 0.0;
    closed_ = closed;
    level_ = closed ? closedTopV_ : Clamp(level);
    if (jump) {
        pendingJump_ += shown_ - level_;
        ++events_.taken;
        events_.stopped = true;
    }
    shown_ = target_ = level_;
    lineV_ = 0.0;
    pStop_ = 0.0;
    hist_.clear();
    cand_.clear();
    outl_.clear();
    endUp_ = endDown_ = false;
    settleSince_ = kNever;
}

void WindowMotion::StopAt(double level, double since, bool closed, bool settle) {
    easeSpeed_ = state_ == State::Moving ? std::fabs(lineV_) : 0.0;
    state_ = State::Still;
    stillNoise_.clear(); // offsets from the old level
    closed_ = closed;
    level_ = closed ? closedTopV_ : Clamp(level);
    lineV_ = 0.0;
    pStop_ = 0.0;
    hist_.clear();
    cand_.clear();
    outl_.clear();
    endUp_ = endDown_ = false;
    // The readings after the stop refine the level (the stop is found a little late: the first level leans along the run); not at
    // an end stop, which is exact.
    settleSince_ = settle && !closed ? since : kNever;
    settleSum_ = 0.0;
    settleCount_ = 0;
}

bool WindowMotion::Fit(const std::vector<Reading>& r, double& v, double& eAt, double at, double& rms) const {
    const size_t n = r.size();
    if (n < 2) return false;
    double tm = 0.0, em = 0.0;
    for (const Reading& x : r) {
        tm += x.t;
        em += x.e;
    }
    tm /= static_cast<double>(n);
    em /= static_cast<double>(n);
    double sxx = 0.0, sxy = 0.0;
    for (const Reading& x : r) {
        sxx += (x.t - tm) * (x.t - tm);
        sxy += (x.t - tm) * (x.e - em);
    }
    if (sxx < 1e-12) return false;
    v = sxy / sxx;
    eAt = em + v * (at - tm);
    double ss = 0.0;
    for (const Reading& x : r) {
        const double d = x.e - (em + v * (x.t - tm));
        ss += d * d;
    }
    rms = std::sqrt(ss / static_cast<double>(n));
    return true;
}

void WindowMotion::AddStill(const WindowSample& s, double e) {
    const double t = s.time;
    // Only a reading that agrees with the level counts as accepted (below): one beyond the tolerance is a candidate, and the
    // reach of Add() must go on growing while candidates are all there is. Counted as accepted, each candidate pulled the reach
    // back in, the next readings at the same place were refused until it had grown again, and candidates came one every
    // (offset - gate) / maxSpeed: 0.275 s apart for a glass 0.25 m from the level, never two of them 0.3 s apart within the 0.5 s
    // they are kept. The level then stayed wrong for as long as the glass stood there (session 142, 2026-11-09: the right
    // window lowered 0.25 m while the frames were 0.16 s apart, the water left at the closed top, 290 readings refused).
    // Still readings old enough that no run grew out of them: the camera's noise.
    while (!stillNoise_.empty() && stillNoise_.front().t <= t - p_.noiseDelayS) {
        NoiseSample(stillNoise_.front().t, stillNoise_.front().e);
        stillNoise_.erase(stillNoise_.begin());
    }
    const double tol = Tol();
    const bool censored = s.kind != WindowEdgeKind::Edge;
    if (s.kind == WindowEdgeKind::Closed && closed_) {
        lastAccepted_ = t;
        cand_.clear();
        return;
    }
    const double d = e - level_;
    auto dropCandidates = [&] {
        // An excursion that came back: the noise's.
        for (const Reading& c : cand_) NoiseSample(t, c.e - level_);
        cand_.clear();
    };
    // From the closed top an opening is seen as such - glass, then open, then the frame, which the camera's error moves together -
    // not only past the noise: every edge reading is a candidate, and a shorter span confirms the run.
    const bool opening = closed_ && s.kind == WindowEdgeKind::Edge;
    if (std::fabs(d) <= tol) lastAccepted_ = t;
    if (std::fabs(d) <= tol && !opening) {
        if (s.kind == WindowEdgeKind::Closed) {
            // The glass reads closed within the noise of the level: it is closed.
            closed_ = true;
            level_ = closedTopV_;
            settleSince_ = kNever;
            dropCandidates();
            return;
        }
        // Noise once no run has grown out of it: the first readings of a glass that starts to move lie within the tolerance too, and
        // counted at once, each raised the tolerance past the next (at 144 fps a run was confirmed only at the tolerance's cap).
        if (!censored) stillNoise_.push_back({t, d});
        dropCandidates();
        if (!censored && !closed_ && t >= settleSince_ && t <= settleSince_ + p_.settleS) {
            settleSum_ += e;
            if (++settleCount_ >= 2) level_ = Clamp(settleSum_ / settleCount_);
        }
        return;
    }
    // Beyond the tolerance: a run or a new level in the making - one side at a time.
    if (!cand_.empty() && (cand_.back().e - level_) * d < 0.0) dropCandidates();
    cand_.push_back({t, e, censored});
    const double keep = std::max(p_.relevelS, p_.confirmS) + 0.2;
    while (!cand_.empty() && cand_.front().t < t - keep) cand_.erase(cand_.begin());
    const double span = t - cand_.front().t;
    // A run: uncensored readings over confirmS on a straight line moving away from the level at a window's speed, over a few quanta.
    // Never up from the closed top: the glass goes no higher.
    const bool allEdges = std::none_of(cand_.begin(), cand_.end(), [](const Reading& c) { return c.censored; });
    const double confirmS = opening ? p_.confirmClosedS : p_.confirmS;
    const double quanta = opening ? p_.confirmClosedQuanta : p_.confirmQuanta;
    if (span >= confirmS && allEdges && !(closed_ && d > 0.0)) {
        double v = 0.0, eAt = 0.0, rms = 0.0;
        if (Fit(cand_, v, eAt, t, rms) && v * d > 0.0 && std::fabs(v) >= p_.minSpeed && std::fabs(v) <= p_.maxSpeed &&
            std::fabs(v) * span >= quanta * quantum_ && rms <= p_.fitResidual * std::max(quantum_, std::max(noise_, 0.0))) {
            state_ = State::Moving;
            closed_ = false;
            hist_ = cand_;
            for (Reading& h : hist_) h.counted = true; // no innovations: the fit's rms below stands for them
            lineV_ = v;
            lineT_ = t;
            lineE_ = eAt;
            lastAccepted_ = t;
            newestEdgeT_ = t;
            cand_.clear();
            outl_.clear();
            endUp_ = endDown_ = false;
            settleSince_ = kNever;
            runVar_ = rms * rms;
            runVarX_ = runCov_ = lastB_ = 0.0;
            pStop_ = 0.0;
            tAim_ = runFrom_ = t;
            runV0_ = v;
            stillNoise_.clear(); // the run's own first readings, not noise
            ++events_.runs;
            events_.runStarted = true;
            events_.runSpeed = v;
            return;
        }
    }
    // A new level without a run: an offset that lasts, the readings agreeing with each other.
    if (span >= p_.relevelS) {
        double lo = 1e30, hi = -1e30, sum = 0.0;
        int n = 0, closedCount = 0;
        for (const Reading& c : cand_) {
            if (c.t < t - p_.relevelS) continue;
            lo = std::min(lo, c.e);
            hi = std::max(hi, c.e);
            sum += c.e;
            ++n;
            closedCount += (c.censored && std::fabs(c.e - closedTopV_) < 1e-9) ? 1 : 0;
        }
        if (n >= 2 && hi - lo <= 2.0 * tol && std::fabs(sum / n - level_) > tol) {
            // A level a little off is eased to; a glass found far from where the water is (a run that went unseen) has the
            // water on it there already: taken at once, as a window seen again is.
            const bool far = std::fabs(sum / n - level_) > p_.relevelJump;
            if (far) TakeAt(sum / n, closedCount * 2 > n, true);
            else StopAt(sum / n, t, closedCount * 2 > n, true);
            lastAccepted_ = t;
            ++events_.relevels;
            events_.stopped = true;
        }
    }
}

void WindowMotion::AddMoving(const WindowSample& s, double e) {
    const double t = s.time;
    // The run lost its way: its line no longer goes the way it was confirmed at a window's speed. The glass stopped or turned back
    // among the run's first readings - before any stop is weighed, the turn inside the gate of a line that flattens with every
    // refit. Left alone, such a line pointing up at a millimetre a second took the closed readings for its end stop and went there
    // at its own speed (session 145d: the water's top 25 mm under a closed glass's for 4.7 s, until the next key). Stopped where the
    // newest readings are - at the closed top if this one shows the glass there -, to be eased to at the run's own speed.
    if (t - runFrom_ >= p_.stopAfterS && lineV_ * (runV0_ < 0.0 ? -1.0 : 1.0) < p_.minSpeed) {
        const bool closed = s.kind == WindowEdgeKind::Closed;
        double sum = e;
        int n = 1;
        for (size_t i = hist_.size(); i > 0 && n < 3 && s.kind == WindowEdgeKind::Edge; --i) {
            sum += hist_[i - 1].e;
            ++n;
        }
        StopAt(closed ? closedTopV_ : sum / n, t, closed, !closed);
        easeSpeed_ = std::fabs(runV0_);
        lastAccepted_ = t;
        ++events_.stops;
        events_.stopped = true;
        return;
    }
    const double m = Clamp(LineAt(t));
    const double gate = Gate();
    auto outlier = [&] {
        ++events_.outliers;
        outl_.push_back({t, e, s.kind != WindowEdgeKind::Edge});
        while (!outl_.empty() && outl_.front().t < t - 2.0 * p_.outlierS) outl_.erase(outl_.begin());
        if (outl_.back().t - outl_.front().t < p_.outlierS) return;
        // Outliers that last: the glass is where the newest of them say (a move the line missed, a stop it did not see).
        std::vector<double> last;
        int closedCount = 0;
        for (size_t i = outl_.size() >= 3 ? outl_.size() - 3 : 0; i < outl_.size(); ++i) {
            last.push_back(outl_[i].e);
            closedCount += outl_[i].censored && std::fabs(outl_[i].e - closedTopV_) < 1e-9 ? 1 : 0;
        }
        StopAt(Median(last), t, closedCount * 2 > static_cast<int>(last.size()), true);
        ++events_.retaken;
        events_.stopped = true;
    };
    if (s.kind == WindowEdgeKind::Closed) {
        // Closing: the closed readings show the end stop; the line runs on to it.
        if (lineV_ > 0.0 && m >= closedTopV_ - gate - quantum_) {
            endUp_ = true;
            lastAccepted_ = t;
            outl_.clear();
        } else {
            outlier();
        }
        return;
    }
    if (s.kind == WindowEdgeKind::Down) {
        if (lineV_ < 0.0 && m <= s.edgeV + gate) {
            endDown_ = true;
            lastAccepted_ = t;
            outl_.clear();
        } else {
            outlier();
        }
        return;
    }
    if (std::fabs(e - m) > gate) {
        outlier();
        return;
    }
    outl_.clear();
    lastAccepted_ = t;
    newestEdgeT_ = t;
    endUp_ = endDown_ = false; // an edge in view: no end stop shown
    // The innovation: how far the reading falls behind the line as it stood before it (+ behind, against the run's way). A stopped
    // glass falls behind by the speed x the time since it stopped; a moving one by its noise either way.
    const double b = (m - e) * (lineV_ < 0.0 ? -1.0 : 1.0);
    hist_.push_back({t, e, false, b});
    // The run's noise (the quantum's rounding, the camera's error), from the innovations of readings older than the window a stop is
    // looked for in - a stop among them has been decided by then; counted from the newest ones, a stop's own innovations raised the
    // noise and hid it -, none counted beyond three times the noise.
    for (Reading& h : hist_) {
        if (h.t > t - p_.stopWindowS) break;
        if (h.counted) continue;
        h.counted = true;
        const double sig = std::sqrt(std::max(runVar_, 0.0)) + 0.29 * quantum_, clipped = std::clamp(h.b, -3.0 * sig, 3.0 * sig);
        runVar_ = 0.95 * runVar_ + 0.05 * clipped * clipped;
        // The correlation of what lies beyond the rounding (the rounding's own staircase misses the line together for a few frames at a
        // high frame rate, and is no evidence of anything).
        const double x = BeyondRounding(clipped);
        runVarX_ = 0.95 * runVarX_ + 0.05 * x * x;
        runCov_ = 0.95 * runCov_ + 0.05 * x * lastB_;
        lastB_ = x;
    }
    // A stop is weighed once the line has some run behind it: from its first readings its speed is off by up to 40 %, and the readings
    // falling behind a line too fast - stopped as a stop, the line held - stopped a run 30 ms after it began.
    if (t - runFrom_ >= p_.stopAfterS) WeighStop();
    else pStop_ = 0.0;
    if (pStop_ >= p_.stopDecide) {
        // Stopped where the most probable stop's readings say; they start the level's refinement.
        const double sum = stopSum_;
        const int count = stopCount_;
        StopAt(sum / std::max(count, 1), stopSince_, false, true);
        settleSum_ = sum;
        settleCount_ = count;
        ++events_.stops;
        events_.stopped = true;
        return;
    }
    const double speed = std::max(std::fabs(lineV_), 1e-3);
    const double w = std::max(p_.stopMinS, 2.5 * std::max(quantum_, std::max(noise_, 0.0)) / speed);
    while (!hist_.empty() && hist_.front().t < t - std::max({p_.fitS, w, p_.stopWindowS}) - 0.05) hist_.erase(hist_.begin());
    // Stopped (or turned back): over the stop window the readings progressed less than stopShare of what the line predicts. The
    // window's newest and oldest thirds are compared, by their means.
    if (hist_.front().t <= t - w) {
        double tNew = 0.0, eNew = 0.0, tOld = 0.0, eOld = 0.0;
        int nNew = 0, nOld = 0;
        for (const Reading& h : hist_) {
            if (h.t < t - w) continue;
            if (h.t >= t - w / 3.0) {
                tNew += h.t;
                eNew += h.e;
                ++nNew;
            } else if (h.t <= t - 2.0 * w / 3.0) {
                tOld += h.t;
                eOld += h.e;
                ++nOld;
            }
        }
        if (nNew > 0 && nOld > 0) {
            tNew /= nNew;
            eNew /= nNew;
            tOld /= nOld;
            eOld /= nOld;
            const double progress = (eNew - eOld) * (lineV_ > 0.0 ? 1.0 : -1.0);
            if (progress < p_.stopShare * std::fabs(lineV_) * (tNew - tOld)) {
                double sum = 0.0;
                int n = 0;
                for (const Reading& h : hist_)
                    if (h.t >= t - w / 2.0) {
                        sum += h.e;
                        ++n;
                    }
                StopAt(sum / std::max(n, 1), t, false, true);
                ++events_.stops;
                events_.stopped = true;
                return;
            }
        }
    }
    // The line, refitted (also while a stop is suspected: a few readings behind it pull the end of a half-second fit by a tenth of their
    // miss each; held instead, the line ran on and its refit, once the suspicion faded, set the water back a frame).
    std::vector<Reading> fit;
    for (const Reading& h : hist_)
        if (h.t >= t - p_.fitS) fit.push_back(h);
    double v = lineV_, eAt = e, rms = 0.0;
    if (Fit(fit, v, eAt, t, rms)) {
        lineV_ = std::clamp(v, -p_.maxSpeed, p_.maxSpeed);
        lineE_ = eAt;
        lineT_ = t;
    }
}

// How far a miss of the line lies beyond the reading's rounding to its sample row (half a quantum either way): within it, a reading
// says nothing about where on the row the glass is.
double WindowMotion::BeyondRounding(double miss) const {
    const double h = 0.5 * quantum_;
    return miss > h ? miss - h : (miss < -h ? miss + h : 0.0);
}

// The noise beyond the rounding: the innovations' rms less a uniform rounding's, at least the floor and a third of the camera's error
// the still readings showed (their largest offset), taken larger by the variance of a mean of readings that miss together (the
// camera's error drifting over a second or so while driving: fewer independent readings than readings), (1 + r) / (1 - r) for a lag-one
// correlation r of what lies beyond the rounding.
double WindowMotion::StopNoise() const {
    const double rounding = quantum_ * quantum_ / 12.0;
    const double white = std::max({std::sqrt(std::max(runVar_ - rounding, 0.0)), p_.noiseFloor, noise_ / 3.0});
    const double r = std::clamp(runCov_ / std::max(runVarX_, 1e-12), 0.0, 0.9);
    return white * std::sqrt((1.0 + r) / (1.0 - r));
}

// The newest readings of the run against a stop between two of them: under "stopped at tau_j" (halfway between readings j - 1 and j)
// reading i >= j falls behind the line by mu_i = |v| (t_i - tau_j) on top of its miss, under "moving" by its miss alone. The miss is the
// rounding to the reading's sample row and a normal one on top (StopNoise; LogMiss): each reading's log likelihood ratio is
// LogMiss(b_i - mu_i) - LogMiss(b_i). A quantised glass's readings stay on a row for a few frames while the line goes on - a staircase a
// stop cannot be told from until the miss passes the rounding - and a line a little too fast drifts off slowly: neither reads as a
// stop. With a prior of stopRate x (t_j - t_j-1) for each such stop, the posterior gives the chance that the glass has stopped and where:
// the mean of the readings since (a stopped glass's readings scatter about it). At most kStopReadings of them (a high frame rate's
// window holds 36: the cost goes with their square).
void WindowMotion::WeighStop() {
    constexpr size_t kStopReadings = 24;
    pStop_ = 0.0;
    stopCount_ = 0;
    const size_t n = hist_.size();
    if (n < 2) return;
    const double sig = StopNoise(), half = 0.5 * quantum_, speed = std::fabs(lineV_), reach = Gate();
    const double tNew = hist_.back().t;
    auto logMiss = [&](double d) { return LogMissRobust(d, half, sig, p_.oddShare, reach); };
    double sE = 0.0, wSum = 0.0, lSum = 0.0, best = 0.0;
    int m = 0;
    for (size_t k = n - 1; k >= 1 && k + kStopReadings >= n; --k) {
        const Reading& h = hist_[k];
        if (h.t < tNew - p_.stopWindowS) break;
        sE += h.e;
        ++m;
        const double tau = 0.5 * (hist_[k - 1].t + h.t);
        double llr = 0.0;
        for (size_t i = k; i < n; ++i)
            llr += logMiss(hist_[i].b - speed * (hist_[i].t - tau)) - logMiss(hist_[i].b);
        const double w = p_.stopRate * std::max(h.t - hist_[k - 1].t, 0.0) * std::exp(std::min(llr, 60.0));
        wSum += w;
        lSum += w * sE / m;
        if (w > best) {
            best = w;
            stopSince_ = h.t;
            stopSum_ = sE;
            stopCount_ = m;
        }
    }
    pStop_ = wSum / (1.0 + wSum);
    stopLevel_ = wSum > 0.0 ? lSum / wSum : 0.0;
}

double WindowMotion::Advance(double now, double dt) {
    double move = pendingJump_;
    pendingJump_ = 0.0;
    if (fresh_ || dt <= 0.0) return move;
    // The frame time the water moves by: the average (the next frame, which the water is drawn over, is not known yet); a hitch - a
    // frame over `hitch` times the average - moves by its own time and leaves the average alone.
    // Three long frames in a row are the frame rate now, not hitches: left out one by one, a game that slowed down for good
    // kept the average of the fast frames (session 142: 57 frames a second, then 6 while a recording ran).
    const bool longFrame = frameAvg_ > 0.0 && dt > p_.hitch * frameAvg_;
    longFrames_ = longFrame ? longFrames_ + 1 : 0;
    const bool hitch = longFrame && longFrames_ < 3;
    if (!hitch) frameAvg_ = frameAvg_ > 0.0 && !longFrame ? 0.9 * frameAvg_ + 0.1 * dt : dt;
    const double frame = hitch ? dt : frameAvg_;
    // The newest profile's age at a frame (the read-back's delay), measured on the frames a new one came.
    if (lastSeen_ > latSeen_) {
        const double age = std::max(0.0, now - lastSeen_);
        lat_ = lat_ < 0.0 ? age : 0.9 * lat_ + 0.1 * age;
        latSeen_ = lastSeen_;
    }
    // The game's own rain pane on the glass (Drive): the glass where its newest sample puts it, carried on by its speed (over the last
    // 40 ms of samples at least) to the frame drawn - a tenth of a second at most.
    const bool wasDriven = drivenActive_;
    drivenActive_ = !driven_.empty() && now - driven_.back().t <= std::max(p_.unseenS, 2.5 * frameAvg_) && paneTopV_ > paneBottomV_;
    if (drivenActive_) {
        const DrivenSample& d = driven_.back();
        double v = 0.0; // m/s, + down
        for (auto it = driven_.rbegin() + 1; it != driven_.rend(); ++it)
            if (d.t - it->t >= 0.04) {
                v = (d.travel - it->travel) / (d.t - it->t);
                break;
            }
        const bool moving = std::fabs(v) >= 0.5 * p_.minSpeed;
        const double ahead = moving ? std::clamp(now - d.t + frame, 0.0, 0.1) : 0.0;
        const double maxTravel = std::max(closedTopV_ - std::min(paneBottomV_, closedTopV_), 0.0) + drivenSeal_;
        const double travelNow = std::clamp(d.travel + v * ahead, 0.0, maxTravel);
        drivenTravelNow_ = travelNow;
        const double glass = Clamp(closedTopV_ - std::max(travelNow - drivenSeal_, 0.0)); // its edge out of the seal
        if (fresh_ || unseen_ || !wasDriven) {
            // Driven from here: the water's travel where the glass's edge has it (and the seal beyond, once the glass is down past it); a
            // fresh pane, a window seen again: the glass taken where it is, no water moved.
            const double edgeTravel = closedTopV_ - shown_;
            waterTravel_ = edgeTravel > 0.002 ? edgeTravel + drivenSeal_ : 0.0;
            if (fresh_ || unseen_) {
                fresh_ = unseen_ = false;
                waterTravel_ = travelNow;
                shown_ = glass;
                acquire_.clear();
            }
        }
        if (moving && state_ != State::Moving) {
            ++events_.runs;
            events_.runStarted = true;
            events_.runSpeed = -v;
        } else if (!moving && state_ == State::Moving) {
            ++events_.stops;
            events_.stopped = true;
        }
        state_ = moving ? State::Moving : State::Still;
        lineV_ = moving ? -v : 0.0;
        lineT_ = now;
        lineE_ = glass;
        closed_ = !moving && travelNow < 0.002; // (the glass itself: its edge shows nothing while in the seal)
        level_ = target_ = glass;
        hist_.clear();
        cand_.clear();
        outl_.clear();
        stillNoise_.clear();
        endUp_ = endDown_ = false;
        pStop_ = 0.0;
        settleSince_ = kNever;
        easeSpeed_ = std::fabs(v);
        lastAccepted_ = newestEdgeT_ = tAim_ = std::max(newest_, d.t);
        const double cap = 2.0 * std::max(std::fabs(v), p_.minSpeed) * std::max(dt, frame) + 0.002;
        const double step = std::clamp(travelNow - waterTravel_, -cap, cap);
        waterTravel_ += step;
        shown_ = Clamp(closedTopV_ - std::max(waterTravel_ - drivenSeal_, 0.0));
        return move + step;
    }
    if (wasDriven) {
        // The samples stopped (the window looked away from): held where they left the glass, read on from there.
        state_ = State::Still;
        lineV_ = 0.0;
        level_ = target_ = shown_;
        closed_ = closedTopV_ - shown_ < 0.002;
        lastAccepted_ = now;
    }
    if (state_ == State::Moving) {
        if (endUp_ && LineAt(now) >= closedTopV_) {
            StopAt(closedTopV_, now, true, false);
            ++events_.stops;
            events_.stopped = true;
        } else if (endDown_ && downV_ > kNever && LineAt(now) <= downV_) {
            StopAt(downV_, now, false, false);
            ++events_.stops;
            events_.stopped = true;
        } else if (!endUp_ && !endDown_ && now - newestEdgeT_ > std::max(p_.holdS, std::max(lat_, 0.0) + 3.0 * frameAvg_)) {
            // The readings vanished (the edge hidden, the window looked away from): held where they left it, never run on toward
            // an end stop they have not shown. Vanished: none for holdS, and for three frames past the age a reading has when it
            // arrives - at 6 frames a second a reading is 0.3 to 0.5 s old when read, so every run was held the frame it began
            // and the glass went down without the water (session 142, 2026-11-09, while a recording slowed the game to 6 fps).
            StopAt(target_, now, false, false);
            ++events_.holds;
        }
    }
    double ff = 0.0;
    if (state_ == State::Moving) {
        const double dir = lineV_ < 0.0 ? -1.0 : 1.0; // the run's way along v
        if (endUp_ || endDown_) {
            tAim_ += frame; // toward the end stop the readings show, at the glass's speed
        } else {
            // The aim time follows the newest reading's age (lead 0: where the readings put the glass), moved on by the average frame, never
            // back, and at most a frame and a half past the newest edge reading (lateS at most): one that comes a frame late does not stall
            // the water, readings that stop coming do not carry it on (then it holds).
            const double goal = now - std::max(lat_, 0.0);
            const double aim = std::min(tAim_ + frame + p_.aimGain * (goal - tAim_ - frame), newestEdgeT_ + std::min(p_.lateS, 1.5 * frame));
            tAim_ = std::max(tAim_, aim);
        }
        const double line = Clamp(LineAt(tAim_));
        // Backed off along the run (the frame a stop cannot be seen in yet) and drawn toward a suspected stop's level as its chance
        // firms up (from stopBlend.x to .y: one odd reading - a few in a run - leaves the water alone); at an end stop the readings
        // show, the line itself (the end is exact).
        const double u = std::clamp((pStop_ - p_.stopBlendFrom) / (p_.stopBlendTo - p_.stopBlendFrom), 0.0, 1.0);
        const double pull = u * u * (3.0 - 2.0 * u);
        target_ = endUp_ || endDown_ ? line : Clamp(line + pull * (stopLevel_ - line) - dir * p_.backoff);
        ff = lineV_ * frame;
    } else {
        target_ = level_;
    }
    const double k = 1.0 - std::exp(-dt / p_.tau);
    double step;
    if (state_ == State::Moving) {
        // Along the run: the line's own step and a soft share of the way to the target (a refit's change of the line is spread over a
        // few frames instead of showing as a stall or a jump); never back against the run (a reversal not yet seen as a stop: the
        // stop's level corrects it), never past the target - where the glass stops, the water does.
        const double dir = lineV_ < 0.0 ? -1.0 : 1.0;
        step = ff + (target_ - shown_ - ff) * k;
        step = dir * std::clamp(step * dir, 0.0, std::max((target_ - shown_) * dir, 0.0));
    } else {
        step = (target_ - shown_) * k;
    }
    // Along a run, at most half again the glass's own step and a millimetre: catching up never shows as a jump against the glass
    // (and a glass faster than catchUp is still followed); still after a run, the same at the run's speed; else at catchUp.
    const double speed = state_ == State::Moving ? std::fabs(lineV_) : easeSpeed_;
    const double moveDt = std::max(dt, frame);
    const double cap = speed > 0.0 ? 1.5 * speed * moveDt + std::min(p_.catchUpStep, p_.catchUp * dt) : p_.catchUp * dt;
    step = std::clamp(step, -cap, cap);
    shown_ += step;
    if (state_ == State::Still && std::fabs(level_ - shown_) < p_.snap) {
        step += level_ - shown_;
        shown_ = level_;
    }
    return move - step;
}

// Along a run the follower's target: the line where the readings put the glass, which the followed top reaches only at its catching
// up's pace - held within the readings' grain of the newest ones (a sample row, the camera's noise as the still readings showed it,
// and the frames the line may be aimed past them): the line of a glass that stopped or turned back runs on until the stop is
// decided, and no stop is weighed in a run's first stopAfterS (session 145a, a key tapped for 0.27 s: the line ran on for 0.13 s
// under a glass on its way back up, 16 mm apart). Still: the level, unless
// the readings may be news - two or more beyond the tolerance on one side of it (one odd reading moves nothing), or a run stopped
// within settleS - and are no older than a held run's readings may be: then the newest two's mean.
double WindowMotion::Prompt() const {
    if (fresh_) return shown_;
    if (drivenActive_) return target_; // the game's pane: where the glass is
    if (state_ == State::Moving) {
        // Readings off the line that agree with each other - three of them, within the tolerance's width: the glass is where they
        // say (the follower takes them for the truth once they have lasted outlierS). A glass back at its closed top while the
        // line still ran down read "closed" for 0.28 s before the run was stopped there (session 145b), the veil 22 mm off it.
        const size_t o = outl_.size();
        if (o >= 3 && lastSeen_ - outl_.back().t <= p_.holdS) {
            const double x = outl_[o - 1].e, y = outl_[o - 2].e, z = outl_[o - 3].e;
            if (std::max({x, y, z}) - std::min({x, y, z}) <= 2.0 * Tol()) return Clamp(0.5 * (x + y));
        }
        const size_t n = hist_.size();
        if (endUp_ || endDown_ || n < 3) return target_;
        // The newest three's median (one odd reading among them does not pull the veil), a frame older than the newest.
        const double a = hist_[n - 1].e, b = hist_[n - 2].e, c = hist_[n - 3].e;
        const double seen = std::max(std::min(a, b), std::min(std::max(a, b), c));
        const double slack = quantum_ + std::max(noise_, 0.0) + std::fabs(lineV_) * 3.0 * frameAvg_;
        return std::clamp(target_, seen - slack, seen + slack);
    }
    // The newest two's mean here too: a moving glass's readings step by a sample row every other frame or so, and the veil with them.
    if (cand_.size() >= 2 && lastSeen_ - cand_.back().t <= p_.holdS) return Clamp(0.5 * (cand_.back().e + cand_[cand_.size() - 2].e));
    if (settleSince_ > kNever && recentCount_ >= 2 && recent_[1].t >= settleSince_ && recent_[0].t <= settleSince_ + p_.settleS &&
        lastSeen_ - recent_[0].t <= p_.holdS)
        return Clamp(0.5 * (recent_[0].e + recent_[1].e));
    return level_;
}

// A glass that leaves its level unseen is first read beyond the tolerance a sample row late at most, and Prompt follows it with
// the second such reading, a frame later and the readings' age old, drawn a frame on: the tolerance, a row, and the glass's way
// over the readings' age and two frames. A glass that turns back in a run's first stopAfterS has Prompt at the readings' grain
// off the newest three's median instead (a row, the noise, three frames of the run), a frame older than the newest reading:
// five frames in all, which covers both - at the speed of the run it is on or came from, a window's at least (session 145c, a
// key tapped for 0.27 s at 120 frames a second: 16.8 mm under the rising glass's top at the worst frame).
double WindowMotion::PromptReach() const {
    if (drivenActive_) return 0.006 + std::fabs(lineV_) * 3.0 * frameAvg_; // three frames of the glass's way: no reading's grain to cover
    const double speed = std::max({std::fabs(lineV_), easeSpeed_, p_.promptSpeed});
    return Tol() + quantum_ + speed * (std::max(lat_, 0.0) + 5.0 * frameAvg_);
}

void WindowMotion::Place(double topV, bool closed, double paneBottomV, double paneTopV) {
    paneBottomV_ = paneBottomV;
    paneTopV_ = paneTopV;
    if (!frameTop_.Known() && !closedSeen_.Known()) closedTopV_ = paneTopV - kPaneMargin;
    fresh_ = unseen_ = false;
    state_ = State::Still;
    closed_ = closed;
    level_ = closed ? closedTopV_ : Clamp(topV);
    shown_ = target_ = level_;
    lineV_ = 0.0;
    hist_.clear();
    cand_.clear();
    outl_.clear();
    acquire_.clear();
    endUp_ = endDown_ = false;
}

int RowCarry::Take(double metres, double rowMetres) {
    if (!(rowMetres > 0.0)) {
        residual = 0.0;
        return 0;
    }
    residual += metres;
    const double rows = std::trunc(residual / rowMetres);
    residual -= rows * rowMetres;
    return static_cast<int>(rows);
}

} // namespace rr::sim
