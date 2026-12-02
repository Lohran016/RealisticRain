#pragma once
// The game's own data about its cabin, as the engine holds and draws it (no measuring from the picture):
//
//  - CabinDraw: the camera a cabin mesh was drawn with, from that draw's vertex-shader constants. The games (prism3d, seen in
//    Euro Truck Simulator 2 and American Truck Simulator 1.62) bind, for every mesh of the cabin pass, c0..c2 = the rows of the
//    mesh's model-to-view matrix (view: x right, y up, z backward), c3 = (0, 0, 0, 1), c4..c7 = the rows of model-to-clip. The
//    interior's own model has its origin at the driver's default eye and the cabin's axes: its matrix is the cabin's camera of
//    that frame and that view - head tracker, steering rotation, a headset's eye and its off-centre projection included.
//  - EnginePane: one of the engine's glass panes (`interior_glass_u`, the `glass_panes` of the vehicle's interior definition)
//    as read from the game's memory: where the pane lies in the interior model, its size, its wipers' blades this frame.
//
// Everything here is plain arithmetic (unit tests: tests/test_cabin_frame.cpp); the readers are src/telemetry/engine_glass.*
// and RainSystem.

#include <cstdint>

#include "simulation/glass_mapping.h"
#include "utils/vec.h"

namespace rr::sim {

struct CabinDraw {
    Vec3 row[3];              // the view's axes in model space: right, up, backward
    Vec3 t;                   // the model's origin in view space (z backward)
    double tanHalfFovX = 0.0; // of the projection the draw was made with
    double tanHalfFovY = 0.0;
    double offCentreX = 0.0;  // its centre's offset in NDC (0: symmetric; a headset's eye: not)
    double offCentreY = 0.0;
};

// Decodes the first eight vertex-shader constants (c0..c7, 32 floats) of a cabin mesh draw. False when they are not laid out
// as above (another shader, another engine version): rows not orthonormal, c3 not (0,0,0,1), the clip rows not that view's.
bool DecodeCabinDraw(const float* c0to7, CabinDraw& out);

// The camera's position in the draw's model space.
Vec3 EyeInModel(const CabinDraw& d);

// The camera the draw was made with, in cabin space, for a model whose origin lies at `modelOrigin` with the cabin's axes
// (the interior model: `modelOrigin` = the driver's default eye).
CameraModel CameraOf(const CabinDraw& d, const Vec3& modelOrigin);

// How far a modelled camera is from the draw's: the eyes' distance (mm) and the largest angle between like axes (deg).
struct CameraGap {
    double mm = 0.0, deg = 0.0;
};
CameraGap GapBetween(const CameraModel& game, const CameraModel& modelled);

// The interior model's origin against the driver's default eye of the telemetry - the same point by the games' convention, a
// steady difference between the two is the model's own. It is measured from the game's camera against the modelled one, and
// only with the vehicle standing: in motion the game sways its camera centimetres off the model (acceleration, braking, the
// seat's suspension), steadily enough for half a second to pass for a difference of the model. Taken on the move, the origin
// went there and back every few seconds and the water of every pane moved with it (the user's Scania Touring, 2026-11-16: 35
// origins of 4 to 15 mm in nine minutes of driving, each one "Water remapped").
class ModelOriginFit {
public:
    static constexpr int kSamples = 40;
    static constexpr double kRestSpeed = 0.1;  // m/s: under it the vehicle stands
    static constexpr double kRestFor = 2.0;    // s standing before a view counts (the cabin rocks after a stop)
    static constexpr double kDeadZone = 0.004; // m: under it no difference (the engine shakes the camera a millimetre or two)
    static constexpr double kMaxSpread = 0.003; // m: the views' 10-90 % spread on any axis for the set to count
    static constexpr double kMaxShift = 0.15;   // m

    // One view with the head still: `gap` = the modelled eye minus the game's eye for the origin at the default eye, `speed` the
    // vehicle's (m/s), `time` any steady clock (s). True when the origin's shift is to change: `shift` is the new one (zero
    // inside the dead zone), `spread` the set's. `current` is the shift in use.
    bool Add(const Vec3& gap, double speed, double time, const Vec3& current, Vec3& shift, double& spread);
    // Another vehicle, or the measure starts over.
    void Reset();
    int Samples() const { return count_; }

private:
    Vec3 samples_[kSamples];
    int count_ = 0;
    double restSince_ = -1.0; // < 0: not standing
};

// The rigid map from the game's view space to a modelled camera's (both: x right, y up, z FORWARD): m = r * g + t.
struct ViewMap {
    Vec3 r[3];
    Vec3 t;
};
ViewMap GameToModelled(const CameraModel& game, const CameraModel& modelled);

// ---- The engine's glass panes ------------------------------------------------------------------------------------------------

struct EngineWiper {
    Vec2 p0, p1;         // the blade's ends this frame, pane metres (pane centre origin, x across, y up)
    Vec2 p0Prev, p1Prev; // ... and at the engine's last step
    bool valid = false;
    int bone = -1;
    double length = 0.0;
};

struct EnginePane {
    Vec3 pos;                              // the pane's centre in the interior model
    double qw = 1.0, qx = 0.0, qy = 0.0, qz = 0.0; // its orientation there
    Vec2 half;                             // half width, half height (m)
    double edgeDeg = 0.0;                  // edge_angle of the definition (a windshield's ends bent back)
    std::uint32_t liveDrops = 0;           // the game's own drops on it now
    int wiperCount = 0;
    EngineWiper wiper[4];
    // A window that opens (the definition's openable_window_bone): the engine moves the pane with its glass - `pos` above is where
    // the glass stands now, `closedPos` where it stands closed.
    bool openable = false;
    Vec3 closedPos;
    // The textures the game shapes this pane's drops with (the definition's mask_texture and depth_texture; the engine keeps them
    // as handles): the glass's outline inside the pane's rectangle, and how far the glass lies from the pane's plane - the
    // texture's full scale is `depthRange` metres along the pane's normal, away from the cabin (a coach's windshield: its flat
    // pane stands inside the cabin and the curved glass up to 0.39 m beyond it, the Scania Touring).
    bool hasMask = false, hasDepth = false;
    double depthRange = 0.0;
    // How far ahead of a blade's line the game clears and pushes its own drops (m, its lane's lead: LaneOfBlade): the
    // `drops_moving_offset` of the interior glass config the pane uses (rain or snow, /def/vehicle/interior_glass_config_*.sii
    // or a mod's), read from the engine (the pane's config at +0x28, the value at its +0xa0). -1: not read.
    double dropsMovingOffset = -1.0;
};

// The game's lane lead for a pane (m): its own `drops_moving_offset` when read, else kLaneLead.
double LaneLeadOf(const EnginePane& p);

// How far an openable pane's glass has moved from its closed place, along the pane's own axes (m; y negative: lowered).
Vec3 PaneTravel(const EnginePane& p);

// A pane's frame in cabin space: its centre, across and up axes and its normal (toward the cabin's inside, x cross y).
struct PaneFrame {
    Vec3 origin, x, y, n;
    Vec2 half;
};
PaneFrame FrameInCabin(const EnginePane& p, const Vec3& modelOrigin);

// Values the engine's panes can have: a unit quaternion, a size of centimetres to metres, a place within the vehicle, blades
// as long as their definition says. Anything else is memory that is not a pane (another game version's layout).
bool PlausiblePane(const EnginePane& p);

// How far a pane lies, seen through a cabin draw's camera, from where one of the game's raindrop draws puts it: `paneRows` are
// that draw's c0..c2 (pane-to-view, the same view axes as a mesh's: x right, y up, z backward; the pane's x and y axes in the
// first two columns, its centre in the fourth). For a mesh of the interior model and the draw of that pane in the same frame
// the two are the same matrix product - they agree to the float's last digits, whatever the telemetry says of the head. Metres
// and degrees.
struct PaneMismatch {
    double m = 1e9, deg = 1e9;
};
PaneMismatch MismatchToDropDraw(const CabinDraw& d, const EnginePane& p, const float* paneRows);

// Which panes are the windshield: those in front of the driver that face the cabin and carry the wipers (two for a windshield
// in two halves, left first), else the largest pane ahead. Returns how many (0..2) and their indices.
int WindshieldPanes(const EnginePane* panes, int count, int out[2]);

// A wiper's blade as the engine holds it, usable: both ends finite, apart by about the blade's own length (the engine puts them
// half that length either side of the wiper's bone, seen on the pane: 0.7000 m of 0.7 on the Scania S, session gp04; a blade
// leaning off the pane's plane is seen a little shorter) and on or near the pane. Not one never set (a vehicle whose wipers
// have not moved since it was loaded: zeros).
bool SoundWiper(const EngineWiper& w, Vec2 paneHalf);
// The record is read while the game may be writing it (its update runs beside its renderer): a blade with one end of this step
// and one of the last is told by its length on the pane against the last one read whole - a blade's own changes by a fraction
// of a millimetre a frame, a torn one's by the centimetres an end moves. kTornLength: that much off the last is torn.
inline constexpr double kTornLength = 0.003; // m

// The game's lane of a blade - what its raindrop draw carries (interior_glass.cpp, 1405ee380): the blade's line moved
// kLaneLead ahead the way the blade travels (the sum of its two ends' steps since the engine's last update), so that its own
// drops are cleared a little ahead of the rubber. `start` is the lane's bottom end (c31, c32), the vector to its top is the
// blade's own (c33, c34). False while the blade stands (the game leaves the lane out). Measured against 651 draws a blade:
// 0.007 mm median, 0.044 mm at most (session gp04). The lead is the pane's `drops_moving_offset` (LaneLeadOf): 15 mm in the
// user's ETS2, 10 mm in ATS (its lanes lay exactly 5.000 mm off this constant, sessions a334-a356). kLaneLead: when not read.
inline constexpr double kLaneLead = 0.015; // m
bool LaneOfBlade(const EngineWiper& now, const EngineWiper& before, Vec2& start, Vec2& dir, double lead = kLaneLead);

} // namespace rr::sim
