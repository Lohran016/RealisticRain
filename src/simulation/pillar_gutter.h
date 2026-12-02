#pragma once
// What becomes of the water that leaves a windshield over its left or right edge (the design notes, section 5.3).
//
// Until 2026-11-15 all of it was laid on that side's door window at once: a few frames later, at the height it left the windshield at
// and already streaming back. With the wipers or a cross wind throwing water at a pillar, the windshield's water simply went on across
// the door glass, as if no pillar stood between the two (the user, 2026-11-15: the water "invadindo o vidro do lado quando as gotas são
// varridas pela palheta para os lados ou pelo vento"; session e390: a lee-side door window flooded at 90 km/h, clean when parked).
//
// On a vehicle the edge's water falls into the channel of the pillar's seal and runs down it, out of sight. Only what that channel
// cannot carry is taken round the pillar by the air streaming past, and only at road speed: a second or two later, lower down, and
// as a few rivulets just behind the pillar - where the air is slow (the pillar's wake) and the water runs DOWN the glass (CFD of a
// passenger car at 98 km/h, Li, Hu & Wang 2020: the overflow reaches the side glass about 2 s after it starts and moves under gravity).
// Parked, nothing crosses whatever the wipers throw.
//
// Every microlitre is booked: in = down the channel + crossed + held + on its way + cleared (tests/test_pillar_gutter.cpp).
// No graphics: bookkeeping only.

#include <deque>

namespace rr::sim {

struct PillarGutterParams {
    double carryUlPerS = 1500.0; // what the channel carries down (uL/s). A rivulet down a steep plane runs straight up to about
                                 // 0.5 mL/s and sweeps from side to side above 1.3 mL/s (Le Grand-Piteira et al.): past that it leaves
                                 // any channel
    double holdUl = 250.0;       // what the channel holds before it runs over (a bead a few millimetres across along half a metre)
    double airFrom = 14.0;       // m/s of air streaming back past the cab from which the surplus is taken round the pillar ...
    double airFull = 30.0;       // ... and at which the share below is reached
    double maxShare = 0.35;      // of the surplus, at full air with the wind toward this side; the rest falls from the pillar's foot.
                                 // (rain_lab, 120 km/h storm with a 14 m/s cross wind and fast wipers, 3.9 mL/s at the lee edge: 0.6
                                 // put 1.5 mL/s on the lee door glass - a stream that sweeps from side to side; 0.35 about 0.9 mL/s,
                                 // one meandering rivulet)
    double delayS = 1.6;         // from the edge to the door glass (about 2 s at 98 km/h in the CFD above)
};

// The channel of a windshield whose glass leans `rakeDeg` from the vertical: an upright cab's (a truck, a coach: a deep seal and a
// drip rail) carries more and gives less to the air than a car's raked glass, whose pillar the air streams along.
PillarGutterParams PillarGutterFor(double rakeDeg);

class PillarGutter {
public:
    explicit PillarGutter(const PillarGutterParams& params = {}) : p_(params) {}
    void SetParams(const PillarGutterParams& params) { p_ = params; }
    const PillarGutterParams& Params() const { return p_; }

    // Water that left the windshield over this side's edge (0 left, 1 right): its volume (uL) and its mean height up the glass (m).
    void Add(int side, double volumeUl, double meanHeightM);

    // What reaches the door glass on `side` in this step.
    struct Crossing {
        double volumeUl = 0.0;
        double heightM = 0.0; // the height up the windshield it left at (volume-weighted mean of what arrives now)
    };
    // One step of `dt` seconds: the channel drains, its surplus is shared between the pillar's foot and the air, and what the air
    // took `delayS` ago arrives. `airBack`: m/s of relative air streaming back past the cab (0 when parked in still air);
    // `towardSide`: the lateral part of that air toward this side over its speed (-1..1; positive on the lee side of a cross wind).
    Crossing Step(int side, double dt, double airBack, double towardSide);

    // The share of the surplus the air takes round the pillar (0..maxShare).
    double Share(double airBack, double towardSide) const;

    // The water is gone (a vehicle switch, a teleport, the glass cleared): what was held or on its way is booked as cleared.
    void Clear();

    double In(int side) const { return in_[side & 1]; }           // since the start (uL)
    double Down(int side) const { return down_[side & 1]; }       // down the channel and off the pillar's foot
    double Crossed(int side) const { return crossed_[side & 1]; } // delivered to the door glass
    double Held(int side) const { return hold_[side & 1]; }
    double Travelling(int side) const;
    double Cleared() const { return cleared_; }
    // In - down - crossed - held - travelling - cleared over both sides: 0 up to rounding.
    double Balance() const;

private:
    struct Parcel {
        double due = 0.0, volumeUl = 0.0, heightM = 0.0;
    };
    PillarGutterParams p_;
    double clock_[2] = {};
    double hold_[2] = {}, holdMoment_[2] = {}; // uL, uL m
    double in_[2] = {}, down_[2] = {}, crossed_[2] = {};
    double cleared_ = 0.0;
    std::deque<Parcel> way_[2];
};

} // namespace rr::sim
