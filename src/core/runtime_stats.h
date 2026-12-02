#pragma once
// Values shown in the Debug section of the panel and written to the status file of the test harness.

#include <cstdint>
#include <string>

#include "utils/vec.h"

namespace rr {

struct RuntimeStats {
    // Frame timing
    double fps = 0.0;
    double presentedFps = 0.0; // frames a second on the screen where a layer presents frames of its own between the game's (0: none does)
    double frameMs = 0.0;
    double cpuPluginMs = 0.0;   // CPU time spent in the plugin's Present work (smoothed)
    double projectionScanMs = 0.0; // CPU time per frame of the projection scan (in the game's Map/Unmap, averaged)
    double constantsKb = 0.0;      // how much of the game's mapped constants that reading copies, a frame
    double constantsMs = 0.0;      // all the reading of the game's constant uploads, a frame (in the game's Unmap; scans included)
    double constantsFrameMs = 0.0; // the same in the frame just ended, unsmoothed (the hitch report)
    double cpuPluginPeakMs = 0.0; // the plugin's longest frame of CPU work (Present and before-HUD composite) over the last 10 s
    std::uint64_t hitches = 0;    // frames over 3 times the usual frame time (and 50 ms) since the start
    double vramUsageMb = 0.0, vramBudgetMb = 0.0; // the game process's local video memory use and its OS budget (0: unknown)
    double gpuSimMs = 0.0;      // GPU timestamps (smoothed)
    double gpuCompositeMs = 0.0;
    // The main view's composite in parts (RainSystem::Impl::passProfiler): scene copy and mips, constants and cabin-free source,
    // windshield, door windows, other cab windows, salon, condensation beside the panes.
    double gpuPassMs[7] = {};
    // The windshield's simulation in parts (RainSystem::Impl::simProfiler, RunSimulation): spawn, the drops' substeps, the water
    // sheet, the film's update, the drops' trails into the film, the drops into the height map, its resolve and mips. With the
    // reference water (RunFx, graphics/fx_water.cpp Step) the first five are its own: the blades' map and their strokes, the drops,
    // the water map, the thick water, what worn blades leave (the traces).
    double gpuSimPassMs[7] = {};
    double gpuUiMs = 0.0;
    double gpuTotalMs = 0.0;
    std::uint64_t frames = 0;

    // Rendering
    unsigned backBufferWidth = 0, backBufferHeight = 0;
    std::string backBufferFormat;
    std::string injection = "n/a";   // where the composite ran this frame
    std::string depthInfo = "n/a";
    std::string glassInfo = "default";  // windshield geometry in use (configured or calibrated)
    int windshieldSource = 0;           // its rectangle: 0 measured on its glass, 1 the engine's pane, 2 the pane of the game's raindrop draws
    double gameFovDeg = 0.0;             // vertical FOV of the game's camera, from its projection (0: not found yet)
    int projectionSource = 0;            // where that projection came from: 0 none, 1 the scan (or given), 2 the game's raindrop draw (item 3B)
    // The water's field of view against the game's, frame by frame, from the raindrop draw's registers (rain_system.cpp NoteFovTruth),
    // since the start: frames compared, off by over 0.5 % / 2 %, leaps the game's did not make, the worst (%).
    std::uint64_t fovCheckFrames = 0, fovCheckOff05 = 0, fovCheckOff2 = 0, fovCheckJumps = 0;
    double fovCheckMaxPct = 0.0;
    // Frames composed with the cabin draw's own field of view (composite.hlsl FovTan): compared against the raindrop draw's, since
    // the start.
    std::uint64_t fovCheckCabin = 0, fovCheckCabinOff05 = 0;
    double fovCheckCabinMaxPct = 0.0;
    double dropFovDeg = 0.0; // the game's vertical FOV from its raindrop draw (the latest sample, a few frames old; 0: none fresh)
    // The scan's field of view judged by the game's (sim::FovJudge): the switch, given up for the vehicle, frames judged, readings
    // refused, of them replaced (switch on), zoom frames followed - since the start.
    bool fovJudgeOn = false, fovJudgeGaveUp = false /* paused */, fovJudgeArmed = false;
    std::uint64_t fovJudgeFrames = 0, fovJudgeOff = 0, fovJudgeReplaced = 0, fovJudgeZoom = 0, fovJudgeResearched = 0;
    // The composite's correction to the game's camera over the last 10 s log window (rain_system.cpp CamFixStats): frames
    // with it live, held from a recent reading, none; readings past the old 15 cm / 5 deg limit; the worst error of holding
    // a reading one more (mm).
    int camFixLive = 0, camFixHeld = 0, camFixNone = 0, camFixOverOld = 0;
    double camFixHoldErrMax = 0.0;
    // The game's own camera read from its cabin draws (sim/cabin_frame.h): in use for the water this frame; frames in the cabin
    // composed with it and without since the session began; the vehicle's meshes told as the interior model's and as others';
    // seconds since its last read-back (negative: never).
    bool cabinCamLive = false;
    std::uint64_t cabinCamExact = 0, cabinCamWithout = 0;
    std::uint64_t cabinCamSide = 0; // side views (side monitors, a headset's other eye) composed with their own camera of the game's
    int viewsCount = 0, viewsMain = -1; // the picture as several views side by side: how many, and the main one's number (0, -1: a single view)
    int cabinInteriorMeshes = 0, cabinOtherMeshes = 0;
    double cabinCamAge = -1.0;
    // The engine's own glass panes (telemetry/engine_glass.h) as a JSON object for the harness status: validity, the panes
    // (interior model space) and their wipers' blades now.
    std::string enginePanes = "null";
    // The engine's own wiper blades (RainSystem::Impl::ReadEngineBlades): whether the arms were fed by them this frame, how many
    // blades; since the session began the Presents they were read whole at and with a torn blade, the frames fed, the raindrop
    // draws' lanes compared with the blade fed for that picture and those over 1 mm off, the lane farthest off (mm), and per arm
    // how far the blade's ends lay from the arm model's line at most (mm).
    struct EngineBlades {
        bool feed = false;
        int blades = 0;
        std::uint64_t reads = 0, torn = 0, fed = 0, compared = 0, differ = 0;
        double maxMm = 0.0;
        double endGapMm[4] = {};
        std::uint64_t leads = 0, leadsOverHalf = 0; // the sweep's lead against the next picture's blade: frames, those over 0.5 deg
        double leadMeanDeg = 0.0, leadMaxDeg = 0.0;
        std::uint64_t turns = 0; // frames a blade turned back in (counted apart: short of the stroke's end by under a step)
        double turnMaxDeg = 0.0;
        double sweepPastDeg = 0.0; // how far a sweep ended beyond the farthest its blade was read (deg; the ridge past the blade)
        // Readings with a blade centimetres off the arm in use (sim::BladeOffArm; since the statistics were last reset), the sets of
        // arms dropped for it and the arms taken from two poses of the blades (since the session began).
        std::uint64_t offReads = 0, armsDropped = 0, armsFromPoses = 0;
    } engineBlades;
    bool windowRim[2] = {};              // the left / right door window's model leaves a rim of glass above its lowered glass
    int glassDraws = 0;                  // game glass draws replayed this frame (0 = game glass not used)
    // The plugin's work inside the game's own frame (its render thread): the game's draw calls and all its hooked calls last
    // frame, the time spent in the detours and their callbacks (measured one frame in sixteen, smoothed; the glass replays
    // included), and the replays' own time.
    int gameDraws = 0, hookCalls = 0;
    double hookMs = 0.0, hookClockMs = 0.0, glassReplayMs = 0.0;
    bool dryIdle = false;                // nothing on any glass and no rain: the simulation and the composite rest
    int glassDrawsSkipped = 0;           // glass draws of the world (other vehicles, buildings) seen and not replayed
    int gameDropsHidden = 0;             // the game's own raindrop draws left out in the last frame (0: its drops showed)
    int gameRaindropBinds = 0;           // times the game bound its raindrop shader (known by content) in the last frame
    bool interiorCamera = false;
    std::string cameraSource = "n/a";

    // Simulation
    unsigned activeDrops = 0;
    unsigned dropCapacity = 0;
    double waterVolumeMl = 0.0;
    double rainIntensity = 0.0;   // effective 0..1 after cover/transition
    double rainRateMmH = 0.0;
    double coverFactor = 0.0;     // 0 open sky, 1 covered
    std::string coverSource = "n/a";
    std::string rainSource = "n/a";
    std::string wiperState = "off";
    std::string wiperTrack = "n/a"; // per arm, while the game's wipers run: share of frames tracked/borrowed/lost, frames without a sweep
    // Test counters, cumulative since the harness's stats_reset.
    std::string wiperDrive = "none"; // which blades wipe: "tracked" (the game's), "model", "none"
    bool wiperArmsMeasured = false;
    int wiperArmCount = 0;
    // The blades as the cabin's wear leaves them (src/simulation/blade_wear.h): the game's wear (truck.wear.cabin), the
    // developer's override (-1 none), and what follows from the one in use.
    double cabinWearGame = 0.0, cabinWearOverride = -1.0;
    double bladeResidue = 0.0; // the residue in use (Wipers.ResidueSource): the panel's pill with the Game source
    double bladeDamage = 0.0, bladeStreakWear = 0.0, bladeFilmUm = 0.0, bladeFilmWetUm = 0.0, bladeTipMissM = 0.0;
    double bladeChatter = 0.0, bladePits = 0.0;
    // ... and what the reference water's worn blades do with them (round 10): the rubber set to one side, a torn piece, the claws' low
    // pressure, the tip's lift at speed (m); the windshield's strokes per arm as its blades' map counts them (-1: not read).
    double bladeSetStrength = 0.0, bladeTear = 0.0, bladeClawGap = 0.0, bladeTipLiftM = 0.0;
    int bladeStrokes[4] = {-1, -1, -1, -1};
    // The reference water on the windshield (graphics/fx_water.h, read back a few frames late): the drops' and the trails' mean cover
    // (0..1), the drops standing and running (estimated over all) and the running ones' mean speed (cm/s).
    double fxDropsCover = 0.0, fxTrailCover = 0.0, fxRunMeanCms = 0.0;
    int fxStanding = 0, fxRunning = 0;
    // ... its micro map (round 11): the pane's mean coverage, the droplets' mean radius (mm), the coverage on glass with no water now and
    // that glass's share of the pane; and the drops' mean birth size at this rain.
    double fxMicroCover = 0.0, fxMicroRadiusMm = 0.0, fxMicroDryCover = 0.0, fxMicroDryShare = 0.0, fxBirthSizeMean = 0.0;
    // Vehicles passing the other way (src/simulation/traffic_tracker.h, spray_model.h): the depth grid's objects, the tracks
    // and those coming the other way; passes since the start; the water on the road; what is at the cab now (mist and splash
    // g/m^3, the gust m/s, the water it lays on the windshield um/s); the last pass.
    int trafficObjects = 0, trafficTracks = 0, trafficOncoming = 0;
    std::uint64_t trafficPasses = 0, trafficProbes = 0;
    double roadWaterMm = 0.0, sprayMistLwc = 0.0, spraySplashLwc = 0.0, sprayGust = 0.0, sheetFlux = 0.0;
    // The spray's hit on the windshield (src/simulation/spray_model.h SprayOnGlass, PlaceSlap): of sheetFlux, the splash's part (um/s:
    // its drops strike and churn the water - the sheet's turbidity), the shear its momentum puts on the water this frame (Pa), and the
    // slaps laid since the start or ClearOncoming.
    double sheetSplashFlux = 0.0, sheetSprayShear = 0.0, sheetSlaps = 0.0;
    // The water sheet's ledger (shaders/sheet.hlsl, RainSystem::Impl::ReadSheetLedger), the windshield's, from a frame a few
    // frames old - every value of one reading belongs to the same frame. Volumes are mL. The state: the water in the sheet,
    // its greatest depth (mm), the share of its cells that are wet. The flows (sheetShed.. sheetClamped) are cumulative since
    // the pane's simulation started or was reset, so that deposited = in the sheet + out + film + beads + shed + wiped -
    // absorbed holds at every reading (tools/rain_lab/scripts/sheet_mass.py); sheetClampedMl is water the solver made out of
    // nothing and must stay 0. A flow the kernel does not fill yet reads 0. sheetSteps: substeps the frame ran (a count of
    // that frame), sheetBeads cumulative beads spawned, gpuSheetMs the windshield's sheet work on the GPU (smoothed),
    // sheetActivePanes how many panes ran the solver this frame (of all panes, not the windshield's alone), sheetLedgerLost
    // frames whose ledger could not be read back in time (the flows of those are missing from the totals).
    double sheetVolumeMl = 0.0, sheetMaxMm = 0.0, sheetWetShare = 0.0;
    double sheetShedMl = 0.0, sheetAbsorbedMl = 0.0, sheetToFilmMl = 0.0, sheetWipedMl = 0.0, sheetOutMl = 0.0, sheetDepositMl = 0.0,
           sheetClampedMl = 0.0;
    double sheetDepositNearMl = 0.0; // of sheetDepositMl, the spray's water laid on the glass's near half (0 with no near side)
    double sheetSteps = 0.0, sheetBeads = 0.0, sheetBeadMl = 0.0, gpuSheetMs = 0.0; // sheetBeadMl: the water of those beads
    // The windshield sheet's step rule this frame: the characteristic rate it stepped with (1/s), and the sheet time the frame ran
    // over its real time (1; under 1 past 24 substeps, where the sheet runs in slow motion instead of blowing up). The Courant number
    // the frames really met (the greatest rate their substeps moved the water at - each cell's characteristic rate, held to the Courant
    // cap where it works - times the substep they were stepped with, the rate being read back late): of the frame read (sheetCflSeen)
    // and the greatest since the sheet was last cleared (sheetCflPeak); stable to about 0.8. The same without the cap (sheetCflWanted,
    // sheetCflWantedPeak: the step rule's lag), and the cells the cap held after a substep (sheetCourantCapped, cumulative).
    double sheetRate = 0.0, sheetTimeShare = 1.0, sheetCflSeen = 0.0, sheetCflPeak = 0.0;
    double sheetCflWanted = 0.0, sheetCflWantedPeak = 0.0, sheetCourantCapped = 0.0;
    // How often the windshield's solver stopped and handed what was left to the film (dry, a residue, or its time up).
    double sheetStops = 0.0;
    // The share of the windshield sheet's 16 x 16-cell tiles its substeps ran on in the frame read (shaders/sheet.hlsl CSSheetTiles:
    // those water could reach; 0 on a frame without substeps).
    double sheetTileShare = 0.0;
    // The blades' bow wave on the windshield's sheet (shaders/sheet.hlsl CSSheetWipeEmit; common/sheet_wipe.hlsli): of the water
    // that went into their load - what they wiped off the sheet (sheetWipedMl) and the spill of their carried drops taken back while
    // the sheet runs (sheetWipeSpillInMl, cumulative) -, what became bow-wave drops (cumulative mL, and the drops), what rode on ahead
    // of them in the sheet (cumulative mL; sheetWipeRidingMl the reading frame's, on its way to the sheet) and what waits in their
    // load now (mL, the reading's state), so that sheetWipedMl + sheetWipeSpillInMl = sheetWipeEmittedMl + sheetWipeReturnedMl +
    // sheetWipeHeldMl; sheetWipeRefused: bins whose drop the spawn budget refused (cumulative). Of what rode on, sheetWipeRodeOffMl went
    // past the glass's edge (cumulative): pushed off the glass, it is in the sheet's outflow (sheetOutMl, sheetEdgeOutMl) at once. Of
    // the bow-wave drops, sheetWipeThrownMl were thrown off where the blades turned back (cumulative: what the line could not take).
    double sheetWipeEmittedMl = 0.0, sheetWipeDrops = 0.0, sheetWipeHeldMl = 0.0, sheetWipeRefused = 0.0;
    double sheetWipeReturnedMl = 0.0, sheetWipeRidingMl = 0.0, sheetWipeSpillInMl = 0.0, sheetWipeRodeOffMl = 0.0, sheetWipeThrownMl = 0.0;
    // What the blades' bow waves could not hold (11 mL a metre of rubber) and sent off their ends (cumulative mL; shaders/sheet.hlsl
    // CSSheetWipeEmit): as runners (in sheetWipeEmittedMl), past the glass's edge or riding on in the sheet past the end (sheetWipeReturnedMl).
    double sheetWipeOverflowMl = 0.0;
    // Of sheetAbsorbedMl, the drops that joined the sheet once nothing was laid on it any more (cumulative mL): their water ran off with
    // the sheet at once (shaders/sheet.hlsl CSSheetAbsorb), so it is in sheetOutMl too (over no edge followed: not in sheetEdgeOutMl).
    double sheetJoinRunOffMl = 0.0;
    // Of sheetAbsorbedMl, the rain's film that fell on the drawn sheet (cumulative mL; shaders/sheet.hlsl CSSheetEvents): the water of the
    // rain the drops do not carry, which the film would have taken; run off at once when nothing is laid (then in sheetJoinRunOffMl too).
    double sheetRainFilmMl = 0.0;
    // The windshield's dewetting holes (common/sheet_flux.hlsli SheetHole): the share of its sheet's cells they cover in the frame read,
    // and the holes opened since the sheet was cleared (raindrops striking a thin film, the glass's defects; cumulative).
    double sheetHoleShare = 0.0, sheetHoleNuclei = 0.0;
    // The windshield's drops at its blades (shaders/sim.hlsl statistics, read back with DO_NOT_WAIT: frames not read are missing):
    // what the bow wave's load cap (kRidgeLoad) spilled since the start (cumulative mL), what a parked blade's rubber took (cumulative
    // mL), and the volume the blades carry now (mL, the last frame read).
    double bladeSpilledMl = 0.0, bladeParkedMl = 0.0, bowWaveMl = 0.0;
    // The windshield sheet's outflow over its edges (cumulative mL, src/simulation/edge_runoff.h): left, right, top, bottom (word 11 of
    // the ledger is their sum; sheetOutMl is word 11 plus sheetRemapOutMl, what a remap of the pane took off the glass - a calibration's
    // refined plane, a lowered window: over no edge). The left and right edge's water goes to the matching door window's sheet as a strip along
    // its front edge a few frames later: sheetEdgeLaidMl is what was laid there, sheetEdgeLostMl what could not be (no window, no
    // sheet, above a lowered window's glass; the top edge's goes over the roof and the bottom's onto the cowl: always lost),
    // sheetEdgeWaitMl what waits for its 10 uL: read = laid + lost + waiting. sheetWindowDepositMl and sheetWindowVolumeMl are the
    // door windows' own sheet ledgers (left, right): everything laid on them (the spray, the strips) and the water they hold now.
    double sheetEdgeOutMl[4] = {}, sheetEdgeLaidMl[2] = {}, sheetEdgeLostMl[4] = {}, sheetEdgeWaitMl = 0.0, sheetRemapOutMl = 0.0;
    double sheetWindowDepositMl[2] = {}, sheetWindowVolumeMl[2] = {};
    // The windshield's drops that left it over a side edge (shaders/sim.hlsl, read back with its statistics; cumulative mL, left and
    // right) and what became of them: laid on that side's door window (edgeDropsToDoorMl: all of it without the pillar's channel) or
    // run down the pillar (edgeDropsDownMl; src/simulation/pillar_gutter.h). pillarGutter: the channel's rule in force.
    double edgeDropsMl[2] = {}, edgeDropsToDoorMl[2] = {}, edgeDropsDownMl[2] = {};
    bool pillarGutter = false;
    // The windshield's water surface resolve on the GPU (smoothed): the sheet's waves' clock and the resolve pass (marks 6 and 7).
    double gpuResolveMs = 0.0;
    int sheetActivePanes = 0;
    std::uint64_t sheetLedgerLost = 0;
    std::string lastPassKind, lastPassKindPt;
    double lastPassSpeedKmh = 0.0, lastPassGap = 0.0, lastPassAgo = 1e9;
    int lastPassSide = 0;
    bool lastPassSynthetic = false;
    // The spray of the vehicle ahead (2026-11-17; src/simulation/follow_spray.h): whether any reaches the glass, the vehicle (a test's: no
    // detection yet), what the windshield takes (um/s: its band's mean on my centre line; and by bin), the cloud's top and axis (m), the
    // road's water the tyres can lift (mm), and what the windshield's reference water was given (coarse drops tried a second, the micro
    // map's coverage a second).
    bool leadOn = false;
    std::string leadKind;
    double leadGap = 0.0, leadKmh = 0.0, leadTau = 0.0;
    double sprayFlux = 0.0, sprayFine = 0.0, sprayMedium = 0.0, sprayCoarse = 0.0, sprayCloudTop = 0.0, sprayAxis = 0.0, sprayRoadMm = 0.0;
    double sprayCandidates = 0.0, sprayMicroDeposit = 0.0;
    // Where the vehicle ahead came from: a test's (override lead) or the game's traffic read from its memory (telemetry/engine_traffic.h):
    // the reader found and not given up, its last reading - entries in the game's arrays, vehicles taken within 300 m, rejected by the checks,
    // why when not read -, and the leads chosen.
    bool leadFromTest = false, trafficKnown = false, trafficGaveUp = false;
    int trafficEntries = 0, trafficVehicles = 0, trafficRejected = 0, trafficLeads = 0;
    std::string trafficWhy;
    struct ArmTotals {
        std::uint64_t tracked = 0, borrowed = 0, missing = 0, lost = 0, still = 0, frames = 0, game = 0; // game: fed by the game's blade
        std::uint64_t coast = 0; // of those, going on without the game's reading that frame
    } armTotals[4];
    double bladeMoving = 0.0, bladeExplained = 0.0; // moving blade texels, and those the measured arms explain
    std::uint64_t leakUnder = 0, leakLeaked = 0;    // drops under a passing blade, and those of them not carried
    // The game's wipers off for more than 3.5 s: frames simulated, frames a blade was set moving, the GPU's stats read
    // back, and of those the readings with drops a blade carried. Moving and carried must stay 0.
    std::uint64_t wiperOffFrames = 0, wiperOffMoving = 0, wiperOffReads = 0, wiperOffCarried = 0;
    // The glass calibration (test harness): views read back since the start, windshield measurements of this truck, and the
    // time since the last view was read back (s).
    std::uint64_t calibViews = 0;
    int calibWindshield = 0;
    double calibViewAgo = 1e9;
    std::uint64_t leakArmUnder[4] = {}, leakArmLeaked[4] = {}; // the same per blade (the arm whose blade lies nearest)
    std::uint64_t leakArmAhead[4] = {};             // of those not carried, the ones still ahead of the wall after the sweep
    struct SeenAhead {
        std::uint64_t frames = 0; // frames the blade seen in the depth was compared with the game's blade
        double meanDeg = 0.0, sdDeg = 0.0; // how far ahead along the stroke it lay
    } bladeSeenAhead[4];
    bool wiperArmsFromGame = false;                 // the arms were fitted to the game's own blades
    // The rear window's wiper (RainSystem::Impl::RearWiper): the game's rear pane placed, arms fitted to its blade, fed this frame;
    // since the counters' reset: read-backs of the game's drop constants, those holding the rear pane, a blade, a blade that had
    // moved; frames the feed ran; of its state read back, frames with a reading of the blade, going on without one, the blade
    // turning; the first arm's angle, the angles it was followed through, its stroke and length; the drop draws of the pass the
    // pane came as (0-based) and the most draws the pass had in a frame. angleLo/Hi: about the middle of the stroke.
    struct RearWiper {
        bool pane = false, feed = false;
        int arms = 0;
        std::uint64_t readbacks = 0, reads = 0, bladeReads = 0, movedReads = 0, dispatched = 0, fed = 0, coast = 0, sweeping = 0;
        double angleDeg = 0.0, angleLoDeg = 0.0, angleHiDeg = 0.0, strokeDeg = 0.0, lengthM = 0.0, innerM = 0.0;
        int drawLo = -1, drawHi = -1, drawsMax = 0;
        bool parkKnown = false;         // the end of its stroke the blade rests at was seen (the blade standing there)
        double parkDeg = 0.0;           // the first arm's park angle
        std::uint64_t catchUps = 0;     // the fan wiped in one go when the pane came back into the game's drop draws, the wipers running
        bool loaded = false;            // the pane and the blade's samples came from the vehicle's store
        bool placedMoving = false;      // the pane is placed from views in motion only so far
        int carried = 0;                // drops the first arm's blade carried in a recent frame, and
        double shareMm = 0.0;           // the length of blade each of them gathers the wiped film from
    } rearWiper;
    std::string gameBlades = "n/a";                 // the game's blades: rain seen, pane placed, the fit per lane
    struct CameraGap {                              // the modelled camera against the game's own (its windshield pane)
        std::uint64_t frames = 0;
        double meanMm = 0.0, maxMm = 0.0, meanDeg = 0.0, maxDeg = 0.0;
    } cameraGapRest, cameraGapMoving;
    CameraGap cameraGapStill; // the same in still views only (the head at rest), from the game's cabin draws
    int windowLowered = 0, configApplies = 0;
    // The door windows' glass as their water follows it (sim::WindowMotion, src/graphics/rain_system.cpp): 0 left, 1 right.
    struct WindowGlass {
        bool known = false, moving = false, closed = false, frameLearnt = false; // read at all; a run; still at the closed top; that top
                                                                                 // seen where the glass meets the frame
        double travel = 0.0;      // m below the closed top, as the water follows it
        double target = 0.0;      // m below the closed top, the follower's target
        double speed = 0.0;       // m/s down the glass (+ lowering, - raising; 0 still)
        double closedTop = 0.0;   // m above the pane's bottom
        double noise = 0.0;       // m: the still readings' largest offset (the camera's error)
        double tolerance = 0.0;   // m: offsets a still level takes as noise
        double stopChance = 0.0;  // a run's chance of having stopped
        double latencyMs = 0.0;   // the newest reading's age at a frame
        double fieldRest = 0.0, sheetRest = 0.0; // m: the water's move the film field and the sheet have not made in whole rows
        std::uint64_t readings = 0, rejected = 0, outliers = 0, runs = 0, stops = 0, relevels = 0, taken = 0, holds = 0;
        // The pane's glass cells (sim::WindowGlassMap): known, glass, and glass above the top edge the water follows.
        int mapKnown = 0, mapGlass = 0, mapGlassAboveEdge = 0;
        // The closed glass's top edge about the followed top (m): read, its lowest and highest column.
        bool shapeKnown = false;
        double shapeMin = 0.0, shapeMax = 0.0;
    } windowGlass[2];
    // The cabin's air (sim::CabinFog): the air conditioning, how hard its blower runs (0..1), the air's dampness (0..1) and
    // the mean condensation on the windshield and the left and right door windows (0..1).
    bool acOn = false;
    double blower = 0.0, cabinHumidity = 0.0, fogMean[3] = {0.0, 0.0, 0.0};
    double acIntensity = 1.0; // the blower's speed the player set (Climate AcIntensity) as the model runs it: `blower` settles there
    double impactsPerSecond = 0.0;

    // Vectors (vehicle space, m/s or m/s^2)
    Vec3 vehicleVelocity;
    Vec3 windWorld;
    double windBase = 0.0, windFromRain = 0.0; // the ambient wind's mean speed now and the part the rain adds (m/s)
    Vec3 relativeAir;
    Vec3 rainRelative;
    Vec3 gravityGlass;  // x,y in glass plane; z normal
    Vec3 inertialGlass;

    // Debug vector overlay, in the windshield's plane (x right, y up the glass)
    double glassWidth = 0.0, glassHeight = 0.0;
    Vec3 airGlass;          // airflow along the glass at its centre (m/s)
    Vec3 dropVelocityGlass; // velocity a 20 uL drop resting at the centre settles to (m/s): the resultant of all forces
    int wiperArms = 0;
    double wiperPivotX[4] = {}, wiperPivotY[4] = {}, wiperLength[4] = {}, wiperAngle[4] = {}; // glass coordinates (m, rad)
    double wiperInner[4] = {}, wiperOffset[4] = {}, wiperPark[4] = {};

    // Game memory probes
    std::string memoryReport = "scanning...";
    double gameRainIntensity = -1.0;
    double gameRainAtVehicle = -1.0;
    // The game's rain held at the plugin's manual intensity (GameMemory::HoldBadWeatherRain): the intensity held now (negative:
    // none), how many profile values of the game's bad weather hold it, and the lowest and highest of the game's own values
    // there; the game's road wetness.
    double gameRainHold = -1.0, gameRainOwnLo = 0.0, gameRainOwnHi = 0.0, gameRoadWetness = -1.0;
    int gameRainProfiles = 0;
    int gameWeather = -1;
    int gameCamera = -1;
    int gameWiperMode = -1;
    // The rain asked of the game (sim::WeatherRequest): 0 idle, 1 bad weather asked for, 2 the default climate asked for, 3 the
    // game rains, 4 it does not rain in either; and whether the default climate was asked for on the way.
    int weatherRequestState = 0;
    bool weatherRequestViaClimate = false;
    bool wipersUnpowered = false; // the stalk is on, the vehicle's electricity off: the game's blades stand still and none wipes

    // The rain schedule (Plugin::StepSchedule, the design notes). `state`: "off", "on", "suspended:
    // multiplayer", "no console", "player override"; minutes are the schedule's clock (rain_schedule.h), negative: unknown.
    struct Schedule {
        bool enabled = false;      // switched on (the file, or the test harness)
        bool owns = false;         // drives the game's weather now
        bool pcClock = false;
        int slots = 0;
        const char* state = "off";
        int phase = 0;             // sim::SchedulePhase
        double intensity = 0.0;    // the rain it wants now
        int slot = -1;             // the slot whose rain sets the phase
        double minutes = -1.0, localScale = 0.0;
        int weekday = -1;          // 0 Monday
        double eventStart = 0.0, eventEnd = 0.0;
        double nextStart = -1.0, nextEarliest = 0.0, nextLatest = 0.0; // the next rain that will come (the draw, and its window)
        int nextSlot = -1;
        double overrideUntil = -1.0; // a weather the player chose by hand stands until then
        int jumps = 0, commands = 0;
        std::string lastCommand;
    } schedule;

    std::string lastError;
};

} // namespace rr
