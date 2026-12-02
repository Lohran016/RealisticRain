#pragma once
// The game's own wiper blades, as its windshield rain wipes with them: every frame each moving blade is a straight
// segment on the windshield's flat pane (pane metres, origin at the pane's centre, +y up the glass), read from the
// constants of the game's drop draw (FrameTracker::onGameGlassDrops). A blade that did not move that frame is left out.
// Fitted here into the arms the simulation's blades turn on (sim::WiperArm, glass space): the pivot is the centre of
// the circle the blade's middle runs on, the blade's line lies beside the arm at the mean offset. The game's blade also
// turns a little on its arm over the stroke (measured on the DAF XF: middle on a circle within 1.6 mm, offset 0.147 to
// 0.170 m), so the shaders take each frame's angle from the segment's middle (ArmAngleThrough): the arm model meets the
// game's blade exactly there and tilts by about a degree at most toward its ends.

#include <cstddef>
#include <string>
#include <vector>

#include "simulation/glass_mapping.h"
#include "simulation/wiper_model.h"
#include "utils/vec.h"

namespace rr::sim {

struct GameBlade {
    Vec2 start; // bottom end (pane metres)
    Vec2 dir;   // to the top end
};

// Pane -> glass space, affine: g = (m[0] p.x + m[1] p.y + b.x, m[2] p.x + m[3] p.y + b.y).
struct PaneToGlass {
    double m[4] = {1.0, 0.0, 0.0, 1.0};
    Vec2 b;
    Vec2 Apply(Vec2 p) const { return {m[0] * p.x + m[1] * p.y + b.x, m[2] * p.x + m[3] * p.y + b.y}; }
};

// The pane (origin and unit axes in cabin space) projected onto the glass plane along the glass's normal.
PaneToGlass MapPaneToGlass(const Vec3& paneOrigin, const Vec3& paneX, const Vec3& paneY, const GlassPlane& glass);

// The arm angle (counter-clockwise from +u) that puts the line of a blade `offset` beside its arm through `middle`:
// the inverse of shaders/wiper.hlsl's BladeAngleAt, in [-pi, pi).
double ArmAngleThrough(Vec2 middle, Vec2 pivot, double offset);

// Whether a blade read by arm `a`'s tracker at the arm angle `seen` is where the blade of ANOTHER arm lies: `b`, standing at
// the arm angle `bAngle` (plain arms; a pantograph either side: false). Wipers that turn against each other park with their
// blades side by side - the three coaches of Euro Truck Simulator 2: both blades lie along the bottom of the glass, each within
// the other arm's reach - and near park the tracker of one arm reads the other's blade: on the Scania Touring the driver's blade
// was "seen" 3.9 to 8.6 deg behind the game's over the first 12 deg of its stroke and then jumped to +1.1, on the Volvo 9700
// 9.3 to 11.8 deg behind between 6 and 16 deg, on the MAN Lion's 4.7 to 6.6 deg ahead over the first 8 deg (session e381,
// 2026-11-15: 261 of 272, 47 of 49 and 303 of 306 readings over 3 deg from the arm's own blade lay on the other blade's points
// as this arm's tracker reads them). Taken for this arm's blade they went into the table of the blade drawn (DrawnBladeMap) and
// the picture lag's estimate. The neighbour's points within this arm's reach are read as shaders/wiper.hlsl's BladeAngleAt
// reads them; the reading is the neighbour's when it lies within `tolerance` of one of them or between two of them.
// `tolerance`: the tracker's angle steps by about 1.4 deg (a bin of its histogram) and the arm's model lies up to 8 mm off a
// coach's blade ends; with 2.5 deg a few readings of the other blade still passed (the Touring's first bin), with 3.5 none.
// Trucks whose blades turn the same way: no reading of e381's two (Scania S, Actros) is the neighbour's at any tolerance tried.
inline constexpr double kNeighbourBladeTolerance = 3.5 * kPi / 180.0;
// A reading this near the game's own blade is the arm's own, whatever else lies there: a coach's blades also CROSS each other
// through the first third of their stroke (up to 33 deg), and there the tracker reads the arm's own blade - its band of texels
// at one angle - through the other's, which only crosses that angle. Without this every reading of the crossing was dropped
// (the Touring's passenger blade: 481 of 808; with it 197, all of them over 2.5 deg off). The other blade's readings lay 3.9
// to 11.8 deg off; the offsets fixed in space that the table is for reach 4.4 deg on a truck's far blade (Scania S), where no
// neighbour's blade lies.
inline constexpr double kOwnBladeNear = 2.5 * kPi / 180.0;
// ... and where the arm's table already tells what its own blade reads like at that angle (DrawnBladeMap::Expected: the bin's
// own readings, or the line through the nearest bins read), a reading this near THAT is the arm's own. The Kenworth W900 of
// American Truck Simulator (session a383, the same evening): its passenger blade really reads 2 to 5.4 deg off over the last
// quarter of its stroke, smoothly (-1.1, -2.1, -2.9, -3.6 deg from bin to bin), with the driver's blade crossing the band
// there - measured from the game's blade alone, 243 of 924 good readings were dropped and three bins of the table were left
// empty. A neighbour's blade reads with a JUMP from the bins beside it (4 to 11 deg on the coaches); 1.6 deg is one bin of the
// tracker's histogram (1.4) and a little: the W900's table reads on to its last bin (-4.5 deg), the coaches' stay clean.
inline constexpr double kOwnBladeChain = 1.6 * kPi / 180.0;
bool SeenOnNeighbourBlade(const WiperArm& a, double seen, const WiperArm& b, double bAngle, double tolerance = kNeighbourBladeTolerance);

// A windshield in two halves (American Truck Simulator, the Peterbilt 389: the game's glass.sui lists `frontl` and `frontr`, two
// panes of 0.85 x 0.55 m turned 13.5 deg each way, each with one wiper). Until 2026-11-10 only a pane at least 1.8 m wide was
// taken for the windshield: neither half was, the game's blades were not read, one arm was found in the picture and the left
// half was never wiped (the user's report).
// Which half a pane of the game is - 0 the left, 1 the right, -1 neither (a windshield in one piece, a door window, a roof or
// a back pane) - from its half size, its centre and its normal in cabin space (x right, y up, z back; x = 0 the cab's middle)
// and the eye: narrower than a windshield, facing along the cab, ahead of the driver, beside the cab's middle by about its own
// half width.
int WindshieldHalfSide(Vec2 half, const Vec3& origin, const Vec3& normal, const Vec3& eye);

// A windshield in one piece narrower than a truck's: the cars of American Truck Simulator (the Ford Bronco 1.44 m, the Mustang
// 1.39 m, the Crown Victoria 1.55 m, the F-150 1.68 m; their glass.sui `front`, with two wipers). Until 2026-11-10 only a
// pane at least 1.8 m wide was the windshield, so a car's was not, and its blades were not read (the user's Bronco:
// "a0 game 0%"). Told by its place: 1.0 to 1.8 m wide, facing along the vehicle (a roof pane faces up, a door window
// across), ahead of the driver, in the vehicle's middle. A rear window is such a pane behind the driver: not this.
bool NarrowWindshield(Vec2 half, const Vec3& origin, const Vec3& normal, const Vec3& eye);

// A car's rear window among the game's panes: the Ford Bronco's `rear_m` (1.50 x 0.48 m) has a wiper of its own, `wiper3`, whose
// blade the game wipes its rain there with (the user, 2026-11-10: "partir para a palheta do parabrisa traseiro do Bronco"). Told
// as a car's windshield is, behind the driver instead of ahead: facing along the vehicle (the Crown Victoria's leans far forward,
// its normal 0.74 up), in the vehicle's middle. The door and quarter windows face across; the roof's pane faces up, over the seats.
bool RearWindowPane(Vec2 half, const Vec3& origin, const Vec3& normal, const Vec3& eye);

// The game's windshield pane is fixed in the cabin, and so is the way it faces: a view whose camera puts it turned is a
// view whose camera is not the game's. Measured in a player's log (2026-11-12, Scania S right-hand drive, a head-tracking
// device loaded): right after the interior camera came on, the modelled camera's heading was 17 to 20 deg off the game's for
// up to 10 s at rest; the pane placed from those views sat turned that much about the driver's eye (the same 1.40 m from it),
// the stored windshield was taken for wrong, measured again on other glass and stored - and only one wiper wiped where the
// water was. PaneTurnDeg: degrees between two orientations of a pane, the larger of its across and up axes' angles.
// AcrossYawDeg: degrees a pane's across axis is turned about the cabin's vertical from the cabin's across axis (either way
// along it). A windshield in one piece faces straight back (stored panes: within 0.6 deg); the Peterbilt 389's halves do
// not (14 deg), so that check is for whole windshields only (kWholeWindshieldHalf).
double PaneTurnDeg(const Vec3& ax, const Vec3& ay, const Vec3& kx, const Vec3& ky);
double AcrossYawDeg(const Vec3& ax);
inline constexpr double kPaneTurnMax = 2.0;          // deg: a view that turns the known pane more is the camera's error
inline constexpr double kWholeWindshieldYawMax = 3.0; // deg: a whole windshield's across axis off the cabin's
inline constexpr double kWholeWindshieldHalf = 0.9;   // m: a pane this wide (half width) is a windshield in one piece

// A blade of pane `from` in the coordinates of pane `to`, both mapped onto the same glass: to^-1(from(p)). The right half's
// blade goes into the fit as a lane of the left half's pane, whose map the fit is made with.
GameBlade BladeInPane(const GameBlade& blade, const PaneToGlass& from, const PaneToGlass& to);

// The arm a blade turns with, from two of its poses alone (2026-11-14). The engine's blades are exact numbers, and a rigid segment
// that turned between two poses turned about one point - the pole of that displacement, where the perpendicular bisectors of its
// ends' paths meet. Two poses a degree or two apart give it within a tenth of a millimetre; a circle through the blade's middles
// (GameBladeFit) needs 12 degrees of them for 6 mm. With it a vehicle never seen before has its arms from the blades' first step,
// and stored arms that are another cab's are told at once: the blade does not lie on their line.
// `arm`: the pivot (the pole), the blade's offset beside the arm and its ends' radii as they are in `to`, the park angle the arm's
// angle in `from` and the sweep its turn to `to` (signed). False when the blade turned less than minTurn (a pantograph's blade
// keeps its direction: GameBladeFit tells those), changed its length (two blades, a torn reading), or does not lie ahead of the
// pole (the arm space has no such line: shaders/common/arm_space.hlsli).
struct BladePose {
    Vec2 a, b; // its two ends (glass metres), in either order - the same in both poses
};
bool ArmFromPoses(const BladePose& from, const BladePose& to, double minTurn, WiperArm& arm);

// How far a blade lies from where an arm's model puts it (m): the larger of its line's distance beside the arm against the
// arm's offset, and of how far its two ends lie outside the arm's radii - the nearest and the farthest the blade's ends came to
// the pivot over the stroke (a blade that slides along its line as it turns, a linkage's, keeps within them). A plain arm only
// (a pantograph's: 0). The arms in use are this vehicle's while their blades lie within a few centimetres of them (kArmBladeOff:
// the games' blades turn a little on their arms over a stroke, 1.5 cm on the coaches); stored for another cab of the same truck,
// or on a windshield pane since moved, they lay 16 to 19 cm off and wiped a band turned up to 30 degrees from the blade drawn
// (the user's drive, 2026-11-14: "a palheta ainda fica longe do corpo de água que tá movendo ... algumas até deixam água para
// trás").
// `laid`: the blade lies ahead of the arm's pivot, as the arm's space needs it (shaders/common/arm_space.hlsli) - then `offset`,
// `innerRadius` and `tipRadius` are the blade's own this frame, for an arm's line laid on it end to end. Not so (the pivot's foot
// within the blade): nothing is laid, and the blade is judged by its line's distance and its far end alone.
inline constexpr double kArmBladeOff = 0.04; // m
double BladeOffArm(const BladePose& blade, const WiperArm& arm, bool* laid = nullptr, double* offset = nullptr, double* innerRadius = nullptr,
                   double* tipRadius = nullptr);

class GameBladeFit {
public:
    static constexpr int kLanes = 4;                           // the game's wiper lanes (wiper_data per pane)
    static constexpr double kMinSpan = 30.0 * kPi / 180.0;     // stroke seen before a lane's pivot is trusted
    static constexpr double kMaxRms = 0.006;                   // m: the middle off its circle (a turning blade, not a slide)
    static constexpr std::size_t kMinSamples = 12;
    // The model's blade lies beside its arm at a fixed offset and turns with it. A blade whose middle runs on no circle
    // within kMaxRms, or whose ends the arm round that circle leaves more than kKeepEnds off (95th percentile over the
    // samples), may not turn with an arm round a pivot (a linkage): its arm is taken round the point its line turns about
    // (FitLineCentre), when that model keeps the ends within kMaxEnds and, against an accepted circle, at least twice as
    // near. Samples off the circle the rest runs on (another truck's blade, read in the second after a switch) are left out
    // first, when they are a fifth of the lane or fewer.
    static constexpr double kKeepEnds = 0.015; // m
    static constexpr double kMaxEnds = 0.025;  // m
    // A pantograph (2026-11-12): the blade's direction turns by no more than kPantoTurn (or a sixth of the stroke seen, the
    // lesser) about its mean while its middle runs on a circle - a plain arm's turns with the stroke, a linkage's by most of it.
    // Its stroke must stay within kPantoArm of the blade's direction: the arm space's asin branch (shaders/common/arm_space.hlsli),
    // and short of where the blade only slides along itself.
    static constexpr double kPantoTurn = 3.0 * kPi / 180.0;
    static constexpr double kPantoArm = 80.0 * kPi / 180.0;
    static constexpr double kPantoShiftMargin = 0.05; // m: the arm space's radius at the blade's inner end at least

    void Reset();
    // One frame's blade of a lane. Close to the last sample kept (under 2 mm and 0.3 deg) it adds nothing and is skipped.
    void Add(int lane, const GameBlade& blade);
    // The arms, in lane order, once every lane seen has been seen through kMinSpan of its stroke; `report` says per lane
    // what was found or what is missing.
    bool Fit(const PaneToGlass& map, std::vector<WiperArm>& arms, std::string* report = nullptr) const {
        return Fit(map, arms, report, kMinSpan, kMinSamples, false);
    }
    // The first arms of a vehicle, from the first degrees its blades turn (2026-11-11): with none known nothing wipes, and waiting
    // for kMinSpan left the first third to the whole of the first stroke unwiped (session 163h, DAF XF105: the first arms came
    // with 82 to 90 of the stroke's 100 to 109 degrees seen). The game's blades are exact numbers: fitted to the first 12 degrees
    // of a stroke, the pivot lies within 6 mm of the whole stroke's and the wall stays within 10 mm of the blade's ends to the
    // stroke's far end (the DAF 2021 and the FH16, their dumps of session 90 cut to the first degrees). Only each lane's last
    // unbroken run of samples counts (LastRun): a sample of the truck before, read in the second after a switch, bends a circle
    // through so short an arc to anywhere.
    static constexpr double kEarlySpan = 12.0 * kPi / 180.0;
    static constexpr std::size_t kEarlySamples = 6;
    bool FitEarly(const PaneToGlass& map, std::vector<WiperArm>& arms, std::string* report = nullptr) const {
        return Fit(map, arms, report, kEarlySpan, kEarlySamples, true);
    }
    // A lane's last unbroken run: from its last sample back while each one lies within kRunStep and kRunTurn of the next.
    static constexpr double kRunStep = 0.10;              // m, the blade's bottom end
    static constexpr double kRunTurn = 8.0 * kPi / 180.0; // the blade's direction
    bool Fit(const PaneToGlass& map, std::vector<WiperArm>& arms, std::string* report, double minSpan, std::size_t minSamples, bool lastRun) const;
    int Lanes() const;                    // lanes with samples, counted from lane 0 up to the last one seen
    std::size_t Samples(int lane) const;
    const std::vector<GameBlade>& LaneSamples(int lane) const { return lanes_[lane]; } // harness: dump_game_blades

private:
    std::vector<GameBlade> lanes_[kLanes];
};

// How far the blade drawn in the picture lies from the game's own blade along its stroke (rad; negative: behind). The
// simulation's wall follows the game's blade, but the player sees the drawn one: measured on the DAF XF at 162-175 fps,
// drawn 1.07-1.27 deg behind on all three arms, the same with fast and slow wipers (so no delay in time); on the DAF 2021
// 0.73-1.16 deg. That put the water the wall pushed up to 2 cm ahead of the blade. Each frame the depth tracker's peak is
// compared with the game's angle (shaders/wiper.hlsl CSGameBlades). Per arm the comparison is averaged over each whole
// wipe cycle, weighted by the frame's turn: the dwell at the reversals does not count, and offsets fixed in space - the
// parallax of the blade's body, the arm beside the blade - cancel between the two strokes, leaving the offset along the
// stroke. The offset used is the median of the last cycles of all arms, reached at a slow rate. An arm seen too poorly
// over a cycle (arm 3 of the XF behind its pillar: sd 7.4 deg) does not count.
class DrawnBladeOffset {
public:
    static constexpr int kArms = 4;
    static constexpr int kCycles = 5;                       // cycles kept per arm
    static constexpr int kMinCycles = 3;                    // cycles (all arms) before the offset is used
    static constexpr double kAccept = 0.12;                 // rad: a peak farther from the game's blade is another blade, or noise
    static constexpr double kClamp = 0.035;                 // rad: once known, a sample counts at most this far from it
    static constexpr double kMaxSd = 3.0 * kPi / 180.0;     // rad: a cycle seen worse than this does not count
    static constexpr double kMaxOffset = 1.5 * kPi / 180.0; // rad: the wall is never moved farther (2.7 cm at 1 m)
    static constexpr double kSlew = 0.02;                   // rad/s

    void Reset() { *this = DrawnBladeOffset{}; }
    // One frame of arm `arm`, whose stroke is `stroke` rad: the game's blade turned by `turn` (rad, either way) and the
    // blade seen in the depth lay `seenAhead` ahead of it along the stroke (rad).
    void Add(int arm, double stroke, double turn, double seenAhead);
    int Cycles() const;                    // cycles kept, all arms
    bool Known() const { return Cycles() >= kMinCycles; }
    double Target() const;                 // the median cycle, within kMaxOffset; 0 until known
    double Step(double dt);                // moves the offset in use toward the target at kSlew; returns it
    double Applied() const { return applied_; }

private:
    struct Arm {
        double w = 0.0, wy = 0.0, wyRaw = 0.0, wyyRaw = 0.0; // this cycle so far, weighted by |turn|
        double means[kCycles] = {};
        int count = 0, next = 0;
    };
    Arm arms_[kArms];
    double applied_ = 0.0;
};

// Where the blade drawn in the picture lies from the game's blade over the whole stroke (2026-11-13). The water's wall follows the
// game's blade - the segment its own rain is wiped with, fitted into the arms within a centimetre - but that segment, taken onto the
// glass the water is drawn on, does not lie on the blade drawn everywhere: on the Volvo FH16 the ridge left at the stroke's end by the
// pillar lay some 75 px past the drawn blade, while in the middle of the stroke the bow wave hugged it ("a água longe da palheta ...
// quero que a água que a palheta limpe seja realmente seguindo o formato da palheta", the user, 2026-11-13; sessions wb01-wb03 - with
// the plugin off, the game's own drops are cleared right up to its blade there). Measured in the depth by the tracker (the blade's outer
// part, on the glass's own points where the water is drawn: CSWiperTexels, RecordContact) against the game's angle, per arm, per bin of
// the stroke and per direction; the mean of the two directions is the offset fixed in space at that angle (the blade's turn on its
// arm, the glass's curve), half their difference the drawn blade's lag along the stroke. CSGameBlades puts the wall there.
class DrawnBladeMap {
public:
    static constexpr int kArms = 4;
    static constexpr int kBins = 16;                          // over the arm's stroke
    static constexpr int kKeep = 24;                          // samples kept per bin and direction (a ring)
    static constexpr int kMinSamples = 6;                     // per bin and direction before the bin counts as known (kept)
    // Right from the first stroke (the user, 2026-11-13: "nas primeiras duas passadas saem erradas, quero de primeira tudo
    // funcionando"): a bin read one way only is used with the lag a blade drawn has along its stroke (kPriorLag until both ways
    // are read: -1.2 to -2.1 deg on the four trucks of session wb07), and the bins not read yet follow the line through those read
    // - the offset fixed in space runs evenly over the stroke on every truck measured - so the far end is right on the first
    // stroke's way up.
    static constexpr int kMinOne = 3;                         // readings one way before a bin is used
    static constexpr double kPriorLag = -1.5 * kPi / 180.0;   // rad, along the stroke (negative: behind)
    static constexpr int kMinLineBins = 4;                    // bins read, spanning at least this many, before the line carries on
    static constexpr double kAccept = 0.20;                   // rad: a peak farther from the game's blade is another blade, or noise
    static constexpr double kNear = 0.06;                     // rad: once a bin is known, a sample counts this near its median only
    static constexpr double kMaxSpatial = 10.0 * kPi / 180.0; // rad: the wall is never moved farther across the stroke
    static constexpr double kMaxAlong = 3.0 * kPi / 180.0;    // rad: nor along it
    static constexpr double kStrokeMoved = 2.0 * kPi / 180.0; // rad: a stroke that changed more starts the arm's bins over

    void Reset() { *this = DrawnBladeMap{}; }
    // The stroke the arm turns through (blade angles, lo < hi); the bins span it.
    void SetStroke(int arm, double lo, double hi);
    // One frame of arm `arm`: the game's blade at `gameAngle` turned by `turn` (rad, either way) and the blade seen in the depth lay
    // `seenAhead` ahead of it along the stroke (rad).
    void Add(int arm, double gameAngle, double turn, double seenAhead);
    // Bin k of the arm: the offset fixed in space (rad, the blade drawn minus the game's) and whether both directions are known.
    bool Spatial(int arm, int k, double& offset) const;
    // The arm's table for the shader: kBins offsets fixed in space (rad) - read both ways, or one way with the lag; between bins read
    // the line between them, past them the line fitted through them (or the nearest when they span too little) -, and its lag along
    // the stroke (rad, negative: the drawn blade behind; the median of the bins read both ways, `priorLag` until three are). False
    // until two bins are read.
    // `priorLag`: the lag a bin read one way only is taken with - kPriorLag where the wall follows the game's lanes (they lead the
    // drawn blade), 0 where it follows the blade the picture shows (the engine's blades: only an offset fixed in space is left).
    bool Table(int arm, float spatial[kBins], double& along, double priorLag = kPriorLag) const;
    // A table kept for the vehicle (RealisticRainWipers.txt): the arm's bins start known with it, as kMinSamples readings each way;
    // the readings that follow replace them.
    void Seed(int arm, double lo, double hi, double along, const float spatial[kBins]);
    // What a reading of the arm at `gameAngle`, turning by `turn`, is expected to be from the readings kept so far - the blade
    // drawn minus the game's that way (rad): the bin's own median once it is known that way; else the line through the two
    // nearest bins known that way on one side (the nearer at most kExpectReach bins off, the slope held to kExpectSlope a bin),
    // or the nearest alone. False: nothing known that near. For telling a neighbour's blade from the arm's own (kOwnBladeChain).
    static constexpr int kExpectReach = 2;
    static constexpr double kExpectSlope = 2.0 * kPi / 180.0;
    bool Expected(int arm, double gameAngle, double turn, double& drawnMinusGame) const;
    int KnownBins(int arm) const;
    double Lo(int arm) const { return arm >= 0 && arm < kArms ? arms_[arm].lo : 0.0; }
    double Hi(int arm) const { return arm >= 0 && arm < kArms ? arms_[arm].hi : 0.0; }

private:
    struct Ring {
        double v[kKeep] = {};
        int count = 0, next = 0;
        void Push(double x) {
            v[next] = x;
            next = (next + 1) % kKeep;
            count = count < kKeep ? count + 1 : kKeep;
        }
        bool Median(double& m) const;
    };
    struct Arm {
        double lo = 0.0, hi = 0.0;
        Ring bins[kBins][2]; // [bin][0: turning up, 1: down]: the blade drawn minus the game's (rad)
    };
    int BinOf(int arm, double angle) const;
    Arm arms_[kArms];
};

} // namespace rr::sim
