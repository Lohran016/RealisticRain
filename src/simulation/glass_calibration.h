#pragma once
// Per-truck windshield calibration from the scene depth.
//
// Every truck (including mods) has its own windshield size, distance and rake, and the SDK reports none of them. The
// glass itself does not write depth, but the cabin frame around it does: seen from the driver's seat the windshield is
// an opening of "far" pixels (the world outside) enclosed by "near" pixels (pillars, roof edge, dashboard). From a
// small grid of linear view depths and the camera pose this module
//   1. flood-fills the opening that contains the forward view,
//   2. reconstructs the 3D points of its frame and fits the glass plane (rake = the angle that makes them most
//      coplanar, distance = upper quartile of their distances, since the glass sits just outside the frame's inner edge),
//   3. intersects the opening's view rays with that plane to get the glass extents.
// Sides where the opening touches the edge of the image are reported as not observed.
//
// Some engines (ETS2 among them) draw the cabin into a compressed depth range near the near plane, so its depth does
// not give real distances (in ETS2 every cabin pixel linearises to ~0.22 m). The frame is still unmistakably "near",
// so the opening is found all the same; the plane distance and rake are then taken from `assumedDistance` /
// `assumedRakeDeg` (measuredPlane = false) and only the extents are measured, which the opening's rays determine.

#include <vector>

#include "simulation/glass_mapping.h"
#include "utils/vec.h"

namespace rr::sim {

// How far a windshield's glass may leave its fitted plane and still be windshield: its ends curve back toward the pillars
// (glass.sui edge_angle 20-30 deg: up to 11 cm at the right end of a DAF XF). The extents count that glass, and the
// composite's scissor covers it.
constexpr double kWindshieldBend = 0.15; // m
// How far the glass of a flat window (door, roof, lower door windows: flat within 1 mm on the DAF XF and 2021) may lie
// from its plane and still be that window's, in the composite and in the calibration's split of the glass between panes:
// the modelled camera's error in motion (15-25 mm measured) with margin. Screen covers on the pillars beside a window - the
// displays of camera mirrors - lie farther inside the cabin.
constexpr double kFlatPaneReach = 0.08; // m
// How far a roof window's glass may scatter about its plane (median, GlassPane::spread) and still be a roof window: flat
// roof glass measured 0.0-1.1 mm (Volvo FH 2021 l2h3, MAN TGX 2020, Scania S 2016, Actros 2014), the curved top of a
// windshield 7.9-8.8 mm (MeasurePane). A slightly domed hatch lying level scatters more: the Actros MegaSpace's 4.1 mm
// (session s106). Up to kRoofCurved a pane is roof glass when its normal stands within kRoofLevelDeg of upright; the
// windshield's top faces forward as well (the Volvo FH 2021's band: 27 deg from upright).
constexpr double kRoofFlat = 0.003;     // m
constexpr double kRoofCurved = 0.006;   // m
constexpr double kRoofLevelDeg = 15.0;  // deg

struct CalibrationInput {
    const float* depth = nullptr; // linear view depth (m) per cell, row-major, top row first
    int width = 0, height = 0;
    CameraModel camera;           // camera at the time the depth was captured (cabin space)
    Vec3 defaultEye;              // the driver's default eye position: reference of the glass parameters
    double cabinDepth = 1.6;      // m: anything nearer is cabin
    double assumedDistance = 1.0; // plane used when the frame depth is not metric (compressed cabin depth)
    double assumedRakeDeg = 12.0;
    // Points of the windshield already known (cabin space): with the way ahead off the picture's middle (the head turned),
    // the opening is seeded at the one of them nearest the middle of the picture - its curved end toward the pillar is
    // then measured. Empty: only the way ahead seeds it.
    std::vector<Vec3> seeds;
};

struct CalibrationResult {
    bool valid = false;
    double distance = 0.0;     // m in front of the default eye, at eye height
    double rakeDeg = 0.0;      // top leaning back from vertical
    double bottomRelEye = 0.0; // m, height of the bottom edge relative to the eye
    double centreX = 0.0;      // m, lateral offset of the glass centre
    double width = 0.0;        // m
    double height = 0.0;      // m along the glass
    bool seenLeft = false, seenRight = false, seenTop = false, seenBottom = false; // frame observed on that side
    bool measuredPlane = false; // distance/rake fitted from the frame (false: assumed values, extents still measured)
    int openingCells = 0, frameCells = 0; // FitGlassPlane: cells covered by glass, and those on the fitted plane
    double spread = 0.0;       // m, median absolute deviation of the frame distances (fit quality)
    const char* reason = "";   // why the result is invalid
};

CalibrationResult CalibrateWindshield(const CalibrationInput& in);

// The game's own glass (the replayed glass draws) gives points ON the glass, at their real view depth: one per covered
// grid cell. They are split into flat panes (RANSAC, then a least-squares plane per pane), classified by orientation,
// and the windshield's plane and extents are taken from its pane - so the side windows, gauge covers or a mirror in
// view never bend the windshield, whichever way the driver looks.
struct GlassFitInput {
    const float* depth = nullptr;    // linear view depth of the glass (m) per cell, row-major, top row first
    const float* coverage = nullptr; // 0..1 per cell
    const float* ndcX = nullptr;     // optional NDC position of each cell's glass samples (default: the cell centre)
    const float* ndcY = nullptr;
    int width = 0, height = 0;
    CameraModel camera;
    Vec3 defaultEye;
    double maxDistance = 3.0; // glass farther than this is not the cabin's
    // Optional, 0..1 per cell: the share of its glass with the cabin behind it - the vehicle's own interior model rather than the
    // outside (shaders/calib.hlsl g_cabinGrid). Null: not known (every pane is taken as the outside's glass).
    const float* cabinBehind = nullptr;
    // The panes the game rains on (its glass.sui, read from its drop draws; cabin space): glass on one of them is a window
    // whatever lies behind it - some trucks draw parts of their outside with the cabin (the DAF XF Euro 6's door window read 64 %
    // cabin behind it, session s170e).
    struct RainPane {
        Vec3 origin, x, y; // centre and unit axes along its width and height
        Vec2 half;         // half size (m)
    };
    std::vector<RainPane> rainPanes;
    // The windshield's plane (cabin space: dot(windshieldNormal, X) = windshieldOffset) for the windows' split of its end
    // (MeasurePane) when no pane of the game's glass is the windshield's: a windshield the game does not draw as glass.
    bool windshieldKnown = false;
    Vec3 windshieldNormal;
    double windshieldOffset = 0.0;
};

// Slots of the panes the plugin can simulate. The rear window (since 2026-11-10): the glass behind the driver that faces back -
// a car's rear window (American Truck Simulator's Fords: the user's picture of the Bronco with its side windows wet and its
// rear window dry), a cab's back wall window. The sleeper windows (since 2026-11-11): the glass in a cab's side behind the
// driver's door - a sleeper's side window, on the door window's plane past the pillar or on a wall of its own farther out
// (American Truck Simulator's sleepers: the user's reports of 2026-11-10, twelve trucks with that glass dry, or the door
// window's pane stretched 2.9 m along the cab to take it in). New slots go last, so those of every stored window keep their
// numbers.
// The salon windows (since 2026-11-12): a bus's passenger windows along each side behind the driver - one pane a side over all of
// them, placed from the game's own rain panes there (the bus DLC's MAN Lion's Coach declares one 7.56 m strip a side), not measured
// by the calibration: kCalibSlots are the slots it measures. The plugin hid the game's raindrops on that glass and drew none of its
// own: the passenger windows stayed dry (the user, 2026-11-12: "e as janelas dos passageiros ... continua sem funcionar").
enum PaneSlot : int {
    kWindshield = 0,
    kLeftWindow,
    kRightWindow,
    kRoofWindow,
    kLowerLeftWindow,
    kLowerRightWindow,
    kRearWindow,
    kLeftSleeperWindow,
    kRightSleeperWindow,
    kCalibSlots,
    kLeftSalonWindow = kCalibSlots,
    kRightSalonWindow,
    kPaneSlots
};
inline constexpr bool SalonSlot(int slot) { return slot == kLeftSalonWindow || slot == kRightSalonWindow; }
// A door window lies beside the driver: its glass begins ahead of this far behind the default eye (m). Glass of the cab's
// side that begins farther back is a sleeper window's (the LoneStar's begins 0.5 m behind it, its door glass ends 0.2 m behind).
inline constexpr double kBehindDriver = 0.30;
// Along the cab, a stretch of the side's plane without glass at least this long (m) parts the door window from a sleeper
// window on the same plane (the pillar between a door's main glass and its vent window is narrower).
inline constexpr double kSleeperGap = 0.15;

struct GlassPane {
    enum class Kind { Windshield, LeftWindow, RightWindow, Roof, Rear, Other };
    Kind kind = Kind::Other;
    Vec3 normal;              // unit, pointing out of the cabin (away from the eye)
    double offset = 0.0;      // dot(normal, X) for the points X of the pane
    double spread = 0.0;      // m, median distance of the pane's points from its plane
    std::vector<int> cells;   // grid cells (row-major index) on the pane
    std::vector<Vec3> points; // their cabin-space points
    double cabinBehind = 0.0; // the mean share of its cells' glass with the cabin behind it (GlassFitInput::cabinBehind; 0 not known)
    bool onRainPane = false;  // it lies on one of the panes the game rains on (GlassFitInput::rainPanes)
};
// Glass of a pane that has the cabin behind it for more than this share, and lies on none of the panes the game rains on, is the
// cabin's own - a bus's partition behind the driver, its glass toward the salon, a gauge's cover - and is no window: it takes no
// rain (SelectMainPanes). A window's glass has the outside behind it, or the game rains on it.
inline constexpr double kCabinGlassShare = 0.6;
inline bool CabinOwnGlass(const GlassPane& p) {
    return p.kind != GlassPane::Kind::Windshield && p.cabinBehind > kCabinGlassShare && !p.onRainPane;
}

// Flat panes of the glass in the grid, largest first (at most kCalibSlots + 3).
std::vector<GlassPane> FindGlassPanes(const GlassFitInput& in);

// Windshield plane and extents from the largest forward-facing pane.
CalibrationResult FitWindshield(const GlassFitInput& in, const std::vector<GlassPane>& panes);
CalibrationResult FitGlassPlane(const GlassFitInput& in); // FindGlassPanes + FitWindshield

// Basis of a window with outward normal n: v up along the glass, u horizontal along it (forward on the left window,
// backward on the right one: to the right as seen from inside, like the windshield's u), n = v x u. On glass facing up
// (a roof window) v points forward instead.
GlassBasis SideWindowBasis(const Vec3& n);

// A side window measured from its pane (cabin space).
struct SidePaneResult {
    bool valid = false;
    int slot = kLeftWindow; // PaneSlot
    bool left = true;       // a window of the left side
    Vec3 normal;        // outward unit normal
    double offset = 0.0; // plane dot(normal, X) = offset
    double uMin = 0.0, uMax = 0.0, vMin = 0.0, vMax = 0.0; // extents in SideWindowBasis(normal), from the point normal * offset
    bool cutUMin = false, cutUMax = false, cutVMin = false, cutVMax = false; // that edge is where the pane ran off the image
    bool complete = false; // no edge cut: the extents were fully observed
    int cells = 0;
    double spread = 0.0;
    const char* reason = "";
};
// The left (or right) window measured from the largest pane of that side among `panes`. Its cells are those whose glass
// lies nearest to its plane (the composite's rule), its extents those of the points where their view rays meet it.
SidePaneResult MeasureSidePane(const GlassFitInput& in, const std::vector<GlassPane>& panes, bool left);
// Any window slot (PaneSlot except the windshield): side, roof or lower door windows, measured the same way.
SidePaneResult MeasurePane(const GlassFitInput& in, const std::vector<GlassPane>& panes, int slot);

// A roof window the game does not draw as glass (the Volvo FH 2021 l2h1's, as its windshield but for the tinted band):
// the opening in the cabin's depth above the eye - sky or world seen through it, the ceiling's lining around it. Each
// opening (a 4-connected region of cells beyond outsideDepth) seen rising steeply is judged by its rim (the lining's cells
// next to it, as points): a level, flat rim above the eye is a roof window, its plane just above the rim, its extents
// those of the opening's view rays on that plane.
struct RoofOpeningInput {
    const float* depth = nullptr;    // metric view depth (m) per cell, row-major, top row first (sky: very large)
    const float* coverage = nullptr; // optional: the game glass's share of each cell (an opening it covers is its glass)
    int width = 0, height = 0;
    CameraModel camera;
    Vec3 defaultEye;
    double outsideDepth = 2.0; // m: farther is outside the cabin
};
SidePaneResult MeasureRoofOpening(const RoofOpeningInput& in);

// The window on the other side of a cab that is symmetric about the plane x = 0 (cabin space).
// A door window against the windshield of its cab: how far the window's top stands above the windshield's (m; negative:
// below it). `eye`, `bottomRelEye`, `height` and `rakeDeg` are the windshield's (MakeWindshield); the window as measured.
// On the cabs and cars measured the door glass ends 3 to 28 cm below the windshield's top (the stores of both games,
// 2026-11-10: 26 trucks and 8 vehicles) - but for the MAN TGX's XXL cab, whose pane takes in the window above its door and
// ends 8 cm above it (1.40 x 1.17 m, session s151c; its XL cab's is 0.74 m high). For a moment after a truck is loaded the
// game draws other glass in the cabin's pass - flat, upright, 8 cm inside the door's own, 1.2 m high and 30 cm above the
// windshield on the Iveco Stralis - and, taken for the door window, it stayed in the truck's store for good (the user's
// test of 2026-11-10, truck after truck). Glass that rises well above the windshield is doubted, not refused: a cab not
// measured yet may have such a door.
double DoorWindowAboveWindshield(const Vec3& eye, double bottomRelEye, double height, double rakeDeg, const Vec3& normal, double offset, double uMin,
                                 double uMax, double vMin, double vMax);
// m: a door window's top more than that above the windshield's is doubted (between the MAN's 0.08 and the Stralis's 0.30)
inline constexpr double kDoorAboveWindshield = 0.15;

SidePaneResult MirrorSidePane(const SidePaneResult& r);
// The slot of the window on the other side (left <-> right, lower left <-> lower right), -1 for centred glass.
inline int MirrorSlot(int slot) {
    switch (slot) {
    case kLeftWindow: return kRightWindow;
    case kRightWindow: return kLeftWindow;
    case kLowerLeftWindow: return kLowerRightWindow;
    case kLowerRightWindow: return kLowerLeftWindow;
    case kLeftSleeperWindow: return kRightSleeperWindow;
    case kRightSleeperWindow: return kLeftSleeperWindow;
    default: return -1;
    }
}

// Plane of a side window: origin at the bottom centre of its extents, u/v/n from SideWindowBasis.
GlassPlane SideWindowPlane(const Vec3& normal, double offset, double uMin, double uMax, double vMin, double vMax);
// Extents are numbers in their plane's own basis, measured from the point normal * offset, a metre or more from the glass: a
// plane turned by a degree carries the same numbers 2 cm along the cabin's side. This restates them for another plane: the
// rectangle holding the same glass, its corners projected onto that plane.
void CarryExtents(const Vec3& fromNormal, double fromOffset, const Vec3& toNormal, double toOffset, double& uMin, double& uMax, double& vMin, double& vMax);

} // namespace rr::sim
