#pragma once
// CPU reference of the water sheet's numerical core (shaders/common/sheet_flux.hlsli). It runs one substep over a 2-D grid of the
// glass with the same per-face and per-cell functions the GPU kernel calls (pressure, face fluxes, the gate with its along-line
// average, capillary flux, retraction, the limiter and the update), the per-frame events that take water out of the sheet (isolated
// cells become beads, film-level water goes to the film) and the frame's step rule. It follows the numpy prototype of the plan
// (scratchpad sheet_research/proto/sheet_v2.py) and keeps a ledger, so the unit tests (tests/test_sheet_flux.cpp) can check fronts,
// stability and conservation without a GPU. The state is float, as on the GPU; the ledger sums in double.
//
// The grid: nx x ny cells of dx x dy metres, cell (i, j) at Depth()[j * nx + i], i to the right and j UP the glass (j = 0 is the
// bottom row; the GPU textures run down). The glass edges are open: a cell off the glass is empty and dry, and the Engquist-Osher
// flux against it carries water out at its own speed. The frame holds a contact line, though: for the retraction a cell off the
// glass counts as wet, and the hole test and the gate's along-face average take the cells on the glass only.

#include <cstdint>
#include <vector>

#include "common/sheet_flux.hlsli"

namespace rr::sim {

struct SheetRefConfig {
    int nx = 64;
    int ny = 64;
    float dx = 2.3f / 512.0f;                   // m: a High windshield cell
    float dy = 1.0f / 256.0f;
    hlsl::float2 gravity{0.0f, -9.2184f};       // m/s^2: in-plane gravity plus the truck's inertia (rake 20 deg from vertical)
    float gravityPerp = 3.3552f;                // m/s^2: gravity across the glass (9.81 sin 20 deg)
    float sigma = 0.072f;                       // N/m
    float dcos = 0.333f;                        // cos(theta_r) - cos(theta_a) of the glass (the drops' 25/55 deg)
    float hCap = hlsl::kSheetMobilityCap;       // m
    float uMax = hlsl::kSheetSpeedCap;          // m/s; 0 = no speed cap (the prototype's default)
    std::uint32_t seed = 7;                     // the pin and dirt maps (SheetPinMap)
    bool pinMap = true;                         // false: m(x) = 1 and d(x) = 0 (no hole sites, nothing pinned)

    // The rules, all on in the plan's scheme.
    bool gate = true;                           // fronts into dry glass are held by the hysteresis gate
    bool gateAlong = true;                      // the gate's donor depth is averaged along the face (+-3 cells), not one cell
    bool capillary = true;                      // capillary-hydrostatic flux on wet-wet faces
    bool retract = true;                        // thin edges and hole sites recede
    bool holeMean = true;                       // hole sites from the 3x3 mean depth (false: the cell's own depth)
    float holeDepth = 0.0f;                     // m: 0 = SheetHoleDepth(|tau|) (plan 4.3); > 0 a fixed one (sheet_v2.py: 0.1 mm)
    bool dryDryZero = true;                     // a face whose cells are both under kSheetPrewetSheetDepth carries nothing (film-level
                                                // water from that depth on flows by its kinematic flux)
    bool courantCap = true;                     // each substep holds a cell's faces to what its rate allows at kSheetCourantCap
                                                // (SheetCourantFactor); not in sheet_v2.py
    // The fix3a step's film-level rules, for the tests' comparisons only (the GPU runs the new ones): filmFlows false - nothing under the
    // wet depth flows and only wet water is a gated donor; filmPullsThin true - film-level water recedes into any wet neighbour.
    bool filmFlows = true;
    bool filmPullsThin = false;
    bool handOverAll = true;                    // every film-level cell hands over (plan 4.6.7); false: only cells with no wet
                                                // 8-neighbour (sheet_v2.py, which left a hatch of 5 um residues)
    bool eventsFirst = true;                    // a frame runs deposit, events, substeps (plan 4.9, the GPU's order); false:
                                                // deposit, substeps, events (sheet_v2.py)
    bool filmFeedback = false;                  // what a cell hands over stays under it in Film() and prewets the gate there, as
                                                // the film field would (without its drying, beading or rain); sheet_v2.py has no field
    bool shed = false;                          // a cell deeper than shedDepth (not isolated: those bead) sheds the excess as a drop
                                                // and keeps shedKeep (plan 4.6.6, the GPU's events pass); not in sheet_v2.py
    float shedDepth = hlsl::kSheetShedDepth;    // m
    float shedKeep = hlsl::kSheetShedKeep;      // m
    bool blockBeads = false;                    // each block's loose water (film-level water, thin lines across the slope) beads
                                                // into one drop, and its film-level water waits for it (the GPU's events pass; no
                                                // spawn budget here); not in sheet_v2.py
    bool gather = true;                         // the events gather compact bodies into their anchor (which then beads) and cells
                                                // touching water only at a corner into their diagonal neighbour (common/sheet_flux.hlsli;
                                                // the GPU's events pass), on the depths before the frame's deposit; bodies not while
                                                // the deposit averages more than the fed flux; not in sheet_v2.py
    float gatherHz = 30.0f;                     // Frame gathers about this many times a second, as the GPU's host schedules it
                                                // (rain_system.cpp kSheetGatherHz); 0: every frame
    bool headShed = true;                       // a head one cell wide that its trail no longer feeds runs off as a drop
                                                // (SheetHeadStarves, the GPU's events pass; booked as shed); not in sheet_v2.py
    // Dewetting (common/sheet_flux.hlsli SheetHole; the GPU's events pass and substeps): holes open where a raindrop strikes a film thinner
    // than kSheetStrikeDepth (JoinDrop with strike) and at the glass's defects (defectRate, per m^2 and second at dirt 1: the GPU's
    // kSheetDefectRate; 0 here by default, so that a test's own water opens no hole unless it asks), grow at the dewetting speed, and a
    // covered cell pushes its water out into the rim; a rim's water and a ridge's bead by blocks (with blockBeads). Not in sheet_v2.py.
    bool dewet = true;
    float defectRate = 0.0f;                    // 1/(m^2 s)
    // The rain's film (SimConstants.field0.w: um/s on the glass) that falls on the drawn sheet each frame (Events, as the GPU's events pass
    // takes it): into the sheet while the frame lays more than the fed flux on average, else run off at once; rainImpactShare of it strikes
    // as drops (the turbidity). 0: none.
    float rainUmPerS = 0.0f;
    float rainImpactShare = 0.0f;
    bool periodic = false;                      // tests only: the edges wrap instead of being open

    // The step rule (SheetSubstepsAt).
    enum class Rate {
        Now,      // the greatest R_i of last frame's substeps and of the state now (sheet_v2.py)
        Previous, // last frame's substeps only (sheet_v2.py with lag)
        Host      // plan 4.5: the ledger's rate `hostLag` frames old, last frame's rate decaying, this frame's deposit
    };
    Rate rate = Rate::Now;
    int hostLag = 3;                            // frames between a substep and the host reading its rate back
    float courant = hlsl::kSheetCfl / hlsl::kSheetCflMargin;
    int maxSteps = hlsl::kSheetMaxSubsteps;
};

// A drop lying on the glass, for JoinDrops: glass point (m from the bottom-left corner), volume (uL), contact angle (rad), and who it is
// (common/sheet_flux.hlsli SheetDropMayJoin: madeBySheet, the GPU's kSheetMadeTheta); strike: a raindrop that has just landed (the GPU's:
// not a drop the GPU made, in its first frame on the glass), whose crater may open a hole where the sheet is thinner than kSheetStrikeDepth.
// blade: a blade's drop (a stroke end's throw, an overflow's runner: the GPU's kSheetBladeTheta), which joins from its own age
// (SheetJoinAge, from seed: the GPU's Drop.flags >> 8).
struct SheetRefDrop {
    float x = 0.0f, y = 0.0f, volumeUl = 0.0f, theta = 0.0f;
    bool carried = false, madeBySheet = false;
    float age = 1.0f; // s
    bool strike = false;
    bool blade = false;
    std::uint32_t seed = 0;
};

// What the reference has moved (m^3 unless noted). Deposits, beads and the hand-over are booked by the actual change of the float
// depths, so Balance() measures the substeps' own conservation (flux form plus float rounding) and the clamp.
struct SheetRefLedger {
    double deposited = 0.0;
    double absorbed = 0.0;   // taken from drops that joined the sheet (AbsorbDrop, JoinDrop)
    long long absorbedDrops = 0;
    double joinRunOff = 0.0; // of absorbed, what ran off with the sheet at once (JoinDrop with nothing laid): out of the sheet
    double out = 0.0;        // over the glass edges
    double outLeft = 0.0, outRight = 0.0, outTop = 0.0, outBottom = 0.0; // out, by edge (a boundary face against an empty cell only gives)
    double outLeftMoment = 0.0, outRightMoment = 0.0;                    // the left and right outflow times the height it left at (m^3 m)
    double film = 0.0;       // handed to the water film
    double beadVolume = 0.0; // into beads
    long long beads = 0;
    double shedVolume = 0.0; // shed from ridges into drops (SheetRefConfig::shed)
    long long sheds = 0;
    long long bodies = 0;      // compact bodies of more than one cell gathered into their anchor (SheetRefConfig::gather)
    long long cornerGifts = 0; // cells that gave their water to a diagonal neighbour
    long long heads = 0;       // starving heads run off as drops (SheetRefConfig::headShed; their water in shedVolume)
    double clamped = 0.0;    // made by the update's final max(h, 0); stays 0 when the limiter works
    double minRaw = 0.0;     // m: the lowest depth an update produced before that clamp
    long long courantCapped = 0; // cells the Courant cap held after a substep (SheetRefConfig::courantCap)
    double rainFilm = 0.0;   // of absorbed, the rain's film that fell on the drawn sheet (SheetRefConfig::rainUmPerS; run off: in joinRunOff)
    long long holeNuclei = 0; // dewetting holes opened (strikes and defects)
    long long holeCells = 0;  // cells a hole covers after the last Events (a state)
    long long rimBeads = 0;   // of beads, the rims' and ridges' (their water in beadVolume)
    long long substeps = 0;
    long long frames = 0;
    long long limitedCells = 0; // cell-substeps where the limiter cut the outflow (factor < 1)
    double simulated = 0.0;  // s of sheet time run (under the real time in slow motion)
};

class SheetReference {
public:
    explicit SheetReference(const SheetRefConfig& cfg);

    const SheetRefConfig& Config() const { return cfg_; }
    int Index(int i, int j) const { return j * cfg_.nx + i; }

    // State and inputs, per cell (j up). Change them freely between steps; the deposit should go through Deposit to be booked.
    std::vector<float>& Depth() { return h_; }              // m
    const std::vector<float>& Depth() const { return h_; }
    std::vector<hlsl::float2>& Shear() { shearDirty_ = true; return shear_; } // Pa, air and spray (glass x, y)
    std::vector<float>& Film() { return film_; }            // m of water film under the cell: the gate's prewet (0 by default)
    // The fresh water's turbidity (0..1): the air the impacts entrain (common/sheet_deposit.hlsli SprayTurbidity), as the GPU's sheet
    // keeps it in its w; Events updates it from the frame's impacts (a splash deposit's share, the drops that joined).
    const std::vector<float>& Turbidity() const { return turb_; }
    std::vector<float>& Dcos() { return dcos_; }            // the glass's dcos times m(x)
    std::vector<float>& Dirt() { return dirt_; }            // d(x)
    std::vector<std::uint8_t>& Pinned() { return pinned_; } // 1 where the glass holds a receding line
    void SetShear(hlsl::float2 tau);                        // the same shear on every cell
    void SetGravity(hlsl::float2 gravity, float gravityPerp); // new forces (m/s^2), e.g. the truck braking or turning

    // Adds dh (m per cell) now and books it. splashShare: the share of it the splash's drops brought (0..1), whose impacts churn the
    // water (the turbidity, at the next Events); the rest is mist, which adds water and no air.
    void Deposit(const std::vector<float>& dh, float splashShare = 0.0f);
    // A drop of volumeUl (uL, contact angle theta, rad) joins the sheet at glass point (x, y) (m from the bottom-left corner), as the
    // GPU's CSSheetAbsorb gives it: over its footprint (common/sheet_flux.hlsli SheetDropFootprintMm), each cell under a square of its
    // contact area (moved onto the glass at an edge) by how much of it the square covers, in whole nanolitres that add up to the drop's,
    // the last cell (the GPU's last: the square's bottom-right) taking the rest; a footprint wider than a cell as a smooth bump laid where
    // the drop joins (SheetJoinBumpMm: no wider than the reach), cut by the glass's edge - its part past the edge leaves the glass over it,
    // booked as out over that edge -, and a drop that needs a wider bump joins what this one holds at its peak (SheetJoinFitNl). Booked as
    // absorbed, and as the cells' impacts (the turbidity). Returns the nanolitres that joined (into the cells and out over the edge); the
    // rest (volumeUl less that) stays a drop.
    std::uint32_t AbsorbDrop(float x, float y, float volumeUl, float theta);
    // The GPU's CSSheetAbsorb whole: a drop lying at (x, y) joins the sheet when it may (common/sheet_flux.hlsli SheetDropMayJoin: not
    // carried by a blade, not a drop the sheet or the film made less than kSheetAbsorbAge ago) and the sheet is drawn under its footprint
    // (SheetDropJoins: kSheetJoinDepth or more at its centre and at its contact radius on four sides, read as the GPU's linear sampler
    // reads the cells). feeds (SheetJoinFeeds: water is laid on the sheet this frame): its water goes into the sheet over its footprint
    // (as AbsorbDrop, over SheetJoinFootprintMm: no narrower than it must be not to raise the water by more than the sheet holds there,
    // nor past the shed depth (SheetRefConfig::shedDepth), nor - on a sheet under the mobility cap - past stepMm, the depth the frame was
    // stepped for, mm); else it runs off with the sheet at once (booked as absorbed and as joinRunOff, out of the sheet), its impact
    // churning the cells all the same. The depth it reads is the sheet's now: drops joining in one GPU frame all read the frame's sheet
    // (JoinDrops). Returns the nanolitres it brought (0: it stays a drop; less than its volume: the rest stays a drop).
    std::uint32_t JoinDrop(float x, float y, float volumeUl, float theta, bool carried, bool madeBySheet, float age, bool feeds = true,
                           float stepMm = 1e9f, bool strike = false);
    // Drops joining in one frame, as the GPU's absorb pass takes them: each decides whether it joins, and over what footprint, on the
    // sheet as the frame found it; then their water is laid in order (as JoinDrop), the frame's joins seeing each other: while water is
    // laid on the sheet (feeds), a drop laid as a bump (wider than a cell) whose peak would raise its centre cell, which other drops of the
    // frame already raised, past its bound (SheetJoinGainMm where it joins) waits for the next frame (the GPU's reservation in the frame's
    // impacts; there in the order the threads run). Returns the
    // nanolitres they brought; each: per drop (0: it waits, or does not join).
    std::uint32_t JoinDrops(const std::vector<SheetRefDrop>& drops, bool feeds = true, float stepMm = 1e9f,
                            std::vector<std::uint32_t>* each = nullptr);
    // The sheet's depth (m) at glass point (x, y) as the GPU's linear-clamp sampler reads its texture (texel centres, rows down).
    float SampleDepth(float x, float y) const;
    // The stop's events pass (the host stops the solver: a residue, or its time is up; the GPU's CSSheetEvents with S.control.x, 5e):
    // every wet cell's water over the trail film is its block's loose water, and every block that holds kSheetBlockBead beads it at
    // once - the blocks of a tile too thin to bead alone pool it into one bead the same way -, each bead taking at most largestBeadUl;
    // the rest (film-level water, trail films, what no bead takes) goes to the film. The sheet is then empty. No spawn budget: every
    // block that holds enough beads.
    void Flush(float largestBeadUl = 120.0f);
    // One substep of dt seconds (plan 4.4).
    void Substep(float dt);
    // The once-a-frame events: compact bodies and corner contacts gather (when on), isolated wet cells become beads, over-deep ridges
    // shed drops (when on), film-level water goes to the film (dt: the frame's).
    void Events(float dt);
    // One frame of dt seconds: the deposit (if any), the events and the substeps in the configured order, the substep count from
    // the step rule. Returns the substeps run.
    int Frame(float dt, const std::vector<float>* deposit = nullptr);
    // Clears the ledger and takes the sheet as it is now as the start of the balance (the first step does it on its own).
    void ResetLedger();

    float StateRate();                 // greatest R_i of the state now (1/s)
    float MaxDepth() const;            // m
    double Volume() const;             // m^3 in the sheet
    double Initial() const { return initial_; }
    // Water made or lost (m^3): in the sheet + out + joined and run off + film + beads + shed - deposited - absorbed - the sheet's first
    // volume. 0 up to rounding.
    double Balance() const;
    const SheetRefLedger& Ledger() const { return ledger_; }
    // The last substep's face fluxes before the limiter (m^2/s), for the tests: faces normal to x, (nx + 1) x ny, face f of row j
    // (between cells f - 1 and f) at [j * (nx + 1) + f]; faces normal to y, nx x (ny + 1), face j of column i (between cells (i, j - 1)
    // and (i, j)) at [j * nx + i].
    const std::vector<float>& FacesX() const { return fx_; }
    const std::vector<float>& FacesY() const { return fy_; }
    int LastSteps() const { return lastSteps_; }
    float LastSubstep() const { return lastDtSub_; }
    float LastRate() const { return lastRate_; }
    // The Courant numbers the last Frame met, as the GPU's host reads them (ledger words 33 and 3 times the substep): the greatest rate its
    // substeps moved the water at (held by the Courant cap where it works), and its greatest characteristic rate (without the cap).
    float LastCourant() const { return lastCflSeen_; }
    float LastCourantWanted() const { return lastCflWanted_; }
    // The dewetting holes after the last Events (cell (i, j), j up): each cell's hole (nucleus in glass m from the bottom-left corner, the
    // radius its front has reached on the cell's ray, the hold), and whether one covers the cell. A strike opens a hole at (x, y) at the
    // next Events if the sheet there is thinner than kSheetStrikeDepth (with SheetStrikeOdds; odds 1: always), as a raindrop's would.
    const std::vector<hlsl::SheetHole>& Holes() const { return hole_; }
    bool Covered(int i, int j) const;
    void Strike(float x, float y, bool always = false);
    // The centre (glass m from the bottom-left corner) of cell (i, j).
    hlsl::float2 CellCentre(int i, int j) const { return hlsl::float2((i + 0.5f) * cfg_.dx, (j + 0.5f) * cfg_.dy); }

private:
    int Cell(int i, int j) const;      // inner index, wrapped when periodic; -1 off the glass
    bool WetOrFrame(int i, int j) const; // wet in the padded depths, or off the glass (the frame holds a contact line)
    void Gather(bool bodies);          // compact bodies (when allowed) into their anchor, corner contacts into their diagonal neighbour
    bool BodiesGather(const std::vector<float>* deposit, float dt) const; // the deposit averages at most the fed flux
    bool gathered_ = false;            // Frame gathered before its deposit, or this frame does not gather: Events skips it
    bool gatherFrame_ = true;          // this frame gathers: the starving heads are looked for too, as on the GPU
    double gatherClock_ = 0.0;         // s since Frame last gathered (SheetRefConfig::gatherHz)
    void Begin();                      // takes the first volume of the balance
    // AbsorbDrop over a footprint of footMm (mm); frameNl (with boundNl, nL over a cell): the frame's joins so far per cell, which the drop
    // adds its parts to - a drop laid as a bump lays none (0 returned) when its peak would take its centre cell, which another drop reached,
    // past the bound.
    std::uint32_t AbsorbOver(float x, float y, float volumeUl, float footMm, std::vector<std::uint32_t>* frameNl = nullptr, float boundNl = 0.0f);
    float JoinFootprint(const SheetRefDrop& d, float stepMm) const; // the footprint (mm) a drop joins the sheet now over, or -1: it stays
    std::uint32_t JoinOver(const SheetRefDrop& d, float footMm, bool feeds, std::vector<std::uint32_t>* frameNl = nullptr, float boundNl = 0.0f);
    void UpdateFaces();                // face and cell coefficients from the shear
    void FillPadded();

    static constexpr int kHalo = hlsl::kSheetGateReach;
    SheetRefConfig cfg_;
    std::vector<float> h_, film_, dcos_, dirt_;
    std::vector<float> turb_, impact_; // turbidity (0..1); m of water that struck each cell since the last Events (splash, drops)
    std::vector<std::uint8_t> pinned_;
    std::vector<hlsl::float2> shear_;
    bool shearDirty_ = true;
    // Work arrays.
    std::vector<int> colMap_, rowMap_; // inner column / row under each padded one (-kHalo..n+kHalo-1), -1 off the glass
    int pw_ = 0;                       // padded row length
    std::vector<float> hp_;            // depth with a kHalo-cell halo (0 off the glass, wrapped when periodic)
    std::vector<float> p_;             // pressure per cell
    std::vector<hlsl::float4> ret_;    // retraction per cell
    std::vector<float> lambda_;        // limiter factor per cell
    std::vector<float> courant_;       // the Courant cap's factor per cell (SheetCourantFactor)
    std::vector<hlsl::SheetHole> hole_; // dewetting holes (SheetRefConfig::dewet)
    std::vector<std::uint8_t> strike_; // 1: a raindrop struck the cell since the last Events
    std::vector<float> strikeDepth_;   // the film it struck (m; 0: odds 1)
    std::vector<float> push_;          // a covered cell's way out (SheetHolePack), 1 where none: what the substeps read (the GPU's g_cell.w)
    void HoleStep(float dt);           // the frame's hole step (the GPU's events pass, 4b), on the depths after the deposit
    std::vector<std::uint8_t> rimCell_, ridgeCell_; // the hole step's rim cells (beside a covered one) and ridges between holes
    std::vector<std::uint8_t> isolated_; // no wet 8-neighbour (events)
    std::vector<float> fx_, fy_;       // face fluxes: (nx + 1) x ny faces normal to x, nx x (ny + 1) normal to y
    std::vector<float> tauX_, tauY_;   // the faces' shear along their normal (Pa)
    std::vector<hlsl::SheetFace> faceX_, faceY_, cellX_, cellY_;
    // Step rule state.
    float substepMaxRate_ = 0.0f;      // greatest R_i over the substeps since the last frame started
    float substepRealizedRate_ = 0.0f; // ... and the greatest rate they moved the water at (R_i held by the Courant cap)
    float lastCflSeen_ = 0.0f, lastCflWanted_ = 0.0f; // the last frame's Courant numbers (LastCourant, LastCourantWanted)
    float lastRate_ = 0.0f;            // the rate the last frame stepped with
    float depositRateMax_ = 0.0f;      // this frame's deposit: its rate bound (R_dep) ...
    float depositDepthMax_ = 0.0f;     // ... and its deepest layer (m)
    std::vector<float> lastDeposit_;   // ... and what it laid per cell (m): a block laid fast is still being fed (blockBeads)
    std::vector<float> rateHistory_, depthHistory_; // per frame, what the ledger reports (Rate::Host)
    int lastSteps_ = 0;
    float lastDtSub_ = 0.0f;
    double initial_ = 0.0;
    bool started_ = false;
    SheetRefLedger ledger_;
};

} // namespace rr::sim
