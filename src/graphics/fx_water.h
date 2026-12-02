#pragma once
// The "reference" water (Config::waterLook = Reference): the user's reference for windscreen rain built in our
// own code (shaders/common/fxw_rules.hlsli holds the rules and where they come from) - drops as particles that stick, let go
// and steer by the water already on the glass, stamped anew every frame into a water map whose trail channel stays and dries
// in patches; the surface's slope and the thick-water scalar the glass material reads (shaders/composite.hlsl, RR_COMPOSITE_LOOK
// 2). One FxWater per pane, beside the pane's own simulation, which does not run while this one does.
//
// RainSystem owns the objects and calls Step once a simulated frame per pane; everything GPU-side is here.

#include <algorithm>
#include <cstdint>
#include <vector>

#include "graphics/d3d_util.h"

namespace rr::gfx {

// What every pane's water shares: shaders, states, constant buffers.
struct FxShared {
    ComPtr<ID3D11ComputeShader> csEmit, csSim, csHashClear, csHashInsert, csMergeFind, csMergeApply, csMergeResolve, csRemapDrops, csStrokes;
    ComPtr<ID3D11ComputeShader> csMicro, csMicroRemap; // (round 11: the micro map, shaders/fxw_micro.hlsl CSFxMicro)
    ComPtr<ID3D11VertexShader> vsFull, vsSplat;
    ComPtr<ID3D11PixelShader> psFade, psSplat, psMip, psFinalize, psFog, psWipers, psRemap, psTraces;
    ComPtr<ID3D11BlendState> blendOver, blendOpaque;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> noDepth;
    ComPtr<ID3D11SamplerState> linearClamp;
    ComPtr<ID3D11Buffer> simCb, waterCb, wipersCb, remapCb;
    ComPtr<ID3D11Texture2D> white;
    ComPtr<ID3D11ShaderResourceView> whiteSrv;
    bool ok = false;

    bool Create(ID3D11Device* dev);
};

// A frame's inputs for one pane. Lengths in metres, the pane's axes: x across, y DOWN the glass, z out of the cabin.
struct FxStep {
    double dt = 0.0;           // s (0: nothing moves)
    double time = 0.0;         // s
    std::uint64_t frame = 0;
    double width = 1.0, height = 1.0; // the pane (m)
    double unit = 1.5;         // metres of glass per atlas unit (kFxUnitMetres times how much farther the eye is than the reference's)
    float force[2] = {0, 1};   // gravity less the vehicle's acceleration, in g, along the pane (x across, y down)
    float airDrag = 0.004f;    // g per (m/s)^2 of the air along the glass at the drop's place (the pane's own air: forcesCb)
    float airPress = 0.003f;   // the same of the air into the glass: it flattens a drop
    float airNormal = 0.0f;    // m/s of air into the glass
    float airShare = 1.0f;     // the share of the free air that runs along the glass (a pane in the cab's wake: less)
    int seed = 0;              // the pane's own, for its drops' random draws
    float ageing = 1.0f;       // what a drop's ageing is multiplied by
    float trailDry = 1.0f;     // what the trail's drying is multiplied by
    float tangentGain = 0.0012f; // what a g along the glass accelerates (fitted)
    float lateralGain = 1.0f;
    float headwind = 0.0f;     // 0..1
    float clearing = 0.0f;     // 0..1: the rain is over, drops are taken off
    float facing = 1.0f;       // how far the glass faces the apparent rain (N.R)
    float exposure = 1.0f;     // 0..1 (under a roof: 0)
    float candidates = 0.0f;   // drops tried a second
    float rainShare = 0.0f;    // (for the log: the rain this pane takes against level glass in still air)
    float rainAcross = 0.0f, rainDown = 1.0f; // the way the rain moves along the glass (atlas axes, unit)
    float rainSlant = 0.0f;    // how slantwise it lands: 0 square on .. 1 grazing
    float airSpeed = 0.0f;     // m/s of air over the glass (it dries the sheets)
    float heldAgeing = 0.1f;   // what a standing drop ages by (the rain's air is near saturated: it hardly dries)
    float elongationGain = 1.0f;
    int joinEvery = 1;         // drops search for one to join every this many steps (0: never)
    float joinReach = 0.3f;    // a running drop joins one whose centre is this share of their stamps' radii summed away (in its path)
    float sizePower = 1.0f, sizeScale = 1.0f; // the size draw: scale * u^power (the uniform draw's mean with scale = (power + 1) / 2)
    float heldSpeed = 0.01f;   // atlas units a second: a drop slower than this stands (it lasts longer: heldAgeing)
    float joinLooseFrom = 0.9f, joinLooseStick = 0.25f; // a joined drop this large has its stick budget cut to at most this
    float joinHops = 0.0f;     // how far a joining may chain through larger drops in one step (0: the drop it touches only)
    bool joinCapped = true;    // no joining past the largest size (the drops stay side by side)
    float landReach = 0.25f;   // a drop that has just landed joins another within this share of their stamps' radii summed (on it)
    float runSpeed = 0.03f;    // atlas units a second (4.5 cm/s): a drop this fast runs and takes the drops it touches
    float fineShare = 0.0f;    // the share of the candidates that are fine drops (heavy rain where few drops land)
    float fineSize = 0.25f;    // a fine drop's largest size
    float drag = 0.3f;         // a second: the drag on a running drop
    float releaseFrom = 0.00095f, releaseRate = 60.0f; // the weight from which a drop's own weight spends its stick budget, how fast
    float holdFrom = 0.0005f, holdTo = 0.0009f;        // the holding ramp: full below, none above (the weight as the budget counts it)
    float bigSpeed = 3.0f;     // a large drop's extra speed factor, times (size - 1) squared
    float standReach = 0.3f;   // two standing drops join when their centres are this share of their stamps' radii summed apart
    float chanceA = 1.0f, chanceB = 0.5f;
    float stickChance = 1.0f;
    float bladeWear = 0.0f;    // 0 new .. 1 worn: the share of the rubber's defect sites worn (BladeCondition::streakWear) - its rivulets
    // What a worn blade does on this water (round 10: src/simulation/blade_wear.h BladeCondition, shaders/common/fxw_wear.hlsli). It
    // draws nothing: it removes less where its rubber fails and leaves water behind - a film that clears and beads, rivulets that break
    // into rows of beads.
    float bladeDamage = 0.0f;  // 0..1
    float smearBeads = 1.0f;   // 0..1: the wear's share of the smear's film: it breaks into droplets as it clears (FxTracesStep) and lies in
                               // the rubber's bands (FxSmearProfileMix); the residue's share is an even band that clears without beading
    float filmExcessUm = 0.0f; // the film a pass leaves over a sound blade's (um)
    float filmWetUm = 0.0f;    // more of it per unit of the water at the rubber's edge (um)
    float chatter = 0.0f;      // 0..1: the stick-slip's strength
    float setStrength = 0.0f;  // 0..1: the rubber set to one side (one stroke wipes worse)
    float tear = 0.0f;         // 0..1: a torn piece of the lip
    float clawGap = 0.0f;      // 0..0.5: the water a low-pressure stretch between two claws leaves
    float tipRestM = 0.0f;     // m of the tip a tired spring lifts off the glass at rest ...
    float tipLiftM = 0.0f;     // ... and m more the air lifts at speed, over the upper sweep
    float tipCut[4] = {0.0f, 0.0f, 0.0f, 0.0f}; // per arm: what was taken off SimConstants::wiperA.z (m): the whole rubber reaches that plus this
    std::uint32_t armSalt = 0;    // this pane's arms for the rubber's defects (the rear window's blade is not the windshield's)
    std::uint32_t wearModes = 31; // bits: 1 smear film, 2 rivulets, 4 chatter, 8 tip, lift and claws, 16 torn piece ('override wearmodes')
    float rain = 0.0f;         // 0..1
    float glassWet = 0.0f;     // 0..1: the glass the rain reaching it wets - the residue's smear is laid over all of it (FxSmearLaid)
    float speedFactor = 0.0f;
    float radiusScale = 1.0f;
    // Round 11 (shaders/common/fxw_micro.hlsli; src/simulation/micro_rain.h). A: the birth sizes by the rain's rate - entry i at the
    // share FxBirthU(i) of the drops (the uniform draw 0.9 u until filled). D: a drop whose weight cannot free it stays where it landed -
    // `pin` the share of the drops that may (1 on a standing vehicle, none from about 30 km/h: at speed the reference's drops of round 9).
    float sizeTable[16] = {0.0f,     0.16826f, 0.31413f, 0.43920f, 0.54507f, 0.63333f, 0.70560f, 0.76347f,
                           0.80853f, 0.84240f, 0.86667f, 0.88293f, 0.89280f, 0.89787f, 0.89973f, 0.89991f};
    float pin = 1.0f;
    // B: the micro map's rates (FxMicroRates): coverage laid a second on open glass, the new droplets' radius (mm), the arrivals that
    // coarsen them and the undrawn impacts that overrun them (a second), the glass a splashing lamella keeps wet (0..1), a drying trail's
    // beads (gain, radius mm), the drying at 0.42 mm, the uptake under a body (a second), the cap. microOn false: SmallDroplets and
    // TrailDroplets both 0 - the map is cleared once and not stepped.
    float microDeposit = 0.0f;
    float microRadius = 0.4f;
    float microCoarsen = 0.0f;
    float microOverrun = 0.0f;
    float microWet = 0.0f;
    float microBeadGain = 0.0f;
    float microBeadRadius = 0.45f;
    float microDecay = 0.0f;
    float microUptake = 30.0f;
    float microCap = 0.55f;
    bool microOn = true;
    // The spray of the vehicle ahead (2026-11-17; src/simulation/follow_spray.h, [Visual] VehicleSpray, this look only): its coarse drops tried
    // a second on the pane (the reference's spray branch: larger, a crown by its speed, a fifth of the grazing ones born sliding), and what its
    // mist and medium drops bring the micro map, both shared over the pane by its cloud's profile (common/fxw_spray.hlsli FxSprayShare).
    // sprayCandidates and sprayMicroDeposit 0: nothing of it runs.
    float sprayCandidates = 0.0f;  // born a second on the whole pane (the emitter tries this times sprayIssue)
    float sprayIssue = 1.0f;       // the most of FxSprayShare over the pane over its mean (the candidates issued per one born on average)
    float sprayAccept = 1.0f;      // 1 / that most: a candidate is born where a pick falls under its share times this (never over 1)
    float sprayDensity = 0.0f;     // 0..1 (the reference's S.w): the drops' size
    float sprayCrown = 0.0f;       // min(0.05 |v|, 1)
    float sprayFacing = 1.0f;      // how squarely it meets the pane (1 square on)
    float sprayVel[2] = {0.0f, 0.0f}; // its velocity along the glass, m/s (x across, y down): a sliding birth's
    float spraySize = 0.3f;        // the coarse drops' birth size
    float sprayBand[4] = {0.0f, 1.0f, 0.0f, 1.0f};    // FxSprayShare's band (m above the road: the pane's bottom and top, the cloud's top; 1 / mean)
    float sprayLateral[4] = {0.0f, 1.0f, 3.0f, 0.0f}; // FxSprayShare's lateral (the axis and its spread, m along the pane's x; the cap)
    float sprayMicroDeposit = 0.0f; // a second, at the pane's middle across (FxSprayShare 1; the micro pass multiplies by the share)
    float sprayMicroRadius = 0.2f;  // mm
    float sprayMicroCoarsen = 0.0f; // a second
    // The pane's simulation constants (SimConstants, already uploaded): the air over its glass and, on the windshield, its arms.
    ID3D11Buffer* forcesCb = nullptr;
    // The blades (the windshield): the tracked blades' state. Null: a pane without blades.
    ID3D11ShaderResourceView* wiperState = nullptr;
    // A pane that can have blades (the windshield, the rear window), blades this step or not: its water map keeps every mip level for
    // the blades' read of it (2026-11-17, performance; FxWater::Step).
    bool bladePane = false;
    // The bench's timing of the passes (the windshield: RainSystem's simProfiler, marks 0-5; null: none).
    GpuProfiler* profiler = nullptr;
    // The drops' motion counters and the strokes' read-back (logs, the harness's status, the bench's columns: nothing a pass reads) on every
    // step; false: one step in eight - the rest bind no counter buffer, and its atomics are dropped (2026-11-17, performance).
    bool everyStats = false;
};

class FxWater {
public:
    // `width` x `height`: the water map's texels (the pane's aspect); `capacity`: the drops' ring.
    bool Create(ID3D11Device* dev, int width, int height, int capacity);
    void Release();
    bool Ready() const { return ready_; }
    // The glass dry and empty at the next step.
    void Reset() { reset_ = true; }
    void Step(ID3D11DeviceContext* ctx, const FxShared& shared, const FxStep& in);
    // The pane measured anew (a window's rectangle grown by a view, a windshield refined): its drops, its trail and its thick water
    // moved to the same place of the glass on the new rectangle - new glass point = A old + b (metres; x from the pane's middle, y up
    // from its bottom; RainSystem's GlassMove) - instead of starting dry. `unit`: metres of glass per atlas unit. `parts`: what moves
    // (kRemapRest, kRemapThick; both by default) - a followed door window's glass moves the thick water apart, by whole texels of its own
    // coarser map (sim::FxWindowRide).
    static constexpr unsigned kRemapRest = 1u;  // the drops, the trail, the traces, the micro map
    static constexpr unsigned kRemapThick = 2u; // the thick water (Fog())
    void Remap(ID3D11DeviceContext* ctx, const FxShared& shared, const double a[4], double bx, double by, double oldW, double oldH, double newW,
               double newH, double unit, unsigned parts = kRemapRest | kRemapThick);
    // A door window by the engine's pane (RainSystem SealWindowWater, shaders/seal.hlsl and seal_fx_ps.hlsl): the water of the glass that
    // stands in the door now taken off - its drops, the trail, the thick water, the traces and the micro map (2026-11-17, the user: "essa
    // chuva nova não está sendo limpada quando abaixa o vidro"). The caller made the shaders and uploaded the seal's constants.
    struct SealPass {
        ID3D11ComputeShader* drops = nullptr; // CSSealFxDrops
        ID3D11PixelShader* map = nullptr;     // PSSealFxMap
        ID3D11ComputeShader* micro = nullptr; // CSSealFxMicro (none: the micro map is not sealed)
        ID3D11Buffer* cb = nullptr;           // SealCB (b0): travel.z the metres of glass per atlas unit, count.x Capacity()
        ID3D11ShaderResourceView* masks[2] = {nullptr, nullptr}; // t1, t2: the door's masks
        ID3D11SamplerState* sampler = nullptr;                    // s0
    };
    void Seal(ID3D11DeviceContext* ctx, const FxShared& shared, const SealPass& pass);

    // What the glass material reads: xy the surface's slope (0.5 flat), z the trail, w the drops' bodies; mips.
    ID3D11ShaderResourceView* Final() const { return finalSrv_.Get(); }
    // x the thick-water scalar, y how lately a blade passed the place (1: just now).
    ID3D11ShaderResourceView* Fog() const { return fogSrv_[fogIndex_].Get(); }
    // The blades' map: w their cover of this frame.
    ID3D11ShaderResourceView* Wipers() const { return wipersSrv_.Get(); }
    // What worn blades left (shaders/fxw_water.hlsl PSFxTraces, half the water map's size): x the film (um over a sound blade's), y its
    // droplets (negative: armed), z rivulet water, w when the rivulets were laid (s modulo kFxTracesPeriod). Null until a pane's blades
    // first ran with wear.
    ID3D11ShaderResourceView* Traces() const { return tracesW_ > 0 ? tracesSrv_[tracesIndex_].Get() : nullptr; }
    // The blades' strokes (shaders/fxw_wipers.hlsl CSFxStrokes: 8 float4).
    ID3D11ShaderResourceView* Strokes() const { return strokesSrv_.Get(); }
    // The micro map (round 11, shaders/fxw_micro.hlsl CSFxMicro: half the water map's size, R32_UINT - common/fxw_micro.hlsli
    // FxMicroPack). Null when it could not be made: the glass material falls back to round 10's micro droplets (and RainSystem binds none
    // when the shared micro shaders could not be made).
    ID3D11ShaderResourceView* Micro() const { return microSrv_.Get(); }
    // Its pane's mean coverage, the droplets' mean radius (mm), the coverage on glass with no water now and that glass's share, read
    // back a few frames late (never stalls).
    float MicroCover() const { return microCover_; }
    float MicroRadiusMm() const { return microRadius_; }
    float MicroDryCover() const { return microDryCover_; }
    float MicroDryShare() const { return microDryShare_; }
    // Whether the glass material looks at the micro map at all (CompositeConstants fxLook2.z; composite.hlsl FxMicroDots): not for a map
    // cleared and not stepped since; otherwise unless two fresh read-backs in a row found it next to empty while nothing is likely to land
    // or bead on it - the read-backs only ever turn it off, a late or stale one keeps it on (the round's review, finding 3: four reads a
    // pixel cost 0.045 ms on Low at 90 km/h with the map empty).
    bool MicroShows() const { return micro_ && !microEmpty_ && (microZeroReads_ < 2 || microSourceLikely_); }
    // The micro map read back now, one packed texel each (rain_lab --dump-micro; waits for the GPU). False: none made.
    bool ReadMicro(ID3D11DeviceContext* ctx, int& width, int& height, std::vector<std::uint32_t>& texels) const;
    // The drops read back now, 14 floats each (shaders/fxw_sim.hlsl FxDrop; rain_lab --dump-fx; waits for the GPU).
    bool ReadDrops(ID3D11DeviceContext* ctx, std::vector<float>& drops) const;
    // The surface's level 0 read back now, four bytes a texel (Final(): slope x, y, the trail, the drops' bodies; waits for the GPU).
    bool ReadFinal(ID3D11DeviceContext* ctx, int& width, int& height, std::vector<std::uint8_t>& texels) const;
    // Arm `arm`'s strokes so far, read back a few frames late (-1: not read).
    int StrokeCount(int arm) const { return arm >= 0 && arm < 4 ? strokeCount_[arm] : -1; }
    // The traces map read back now, four floats a texel (rain_lab --dump-traces; waits for the GPU). False: none made.
    bool ReadTraces(ID3D11DeviceContext* ctx, int& width, int& height, std::vector<float>& texels) const;
    int Width() const { return width_; }
    int Height() const { return height_; }
    // The thick water's map rows (Fog(): an eighth of the water map's, at least 16).
    int ThickHeight() const { return std::max(height_ / 8, 16); }
    int Capacity() const { return capacity_; }
    double LastStepAt() const { return lastStep_; }
    // The glass's mean cover, read back a few frames late (never stalls): the drops' bodies and the trail, 0..1.
    float DropsCover() const { return dropsCover_; }
    float TrailCover() const { return trailCover_; }
    // The drops' motion, sampled and read back a few frames late: standing and running drops (estimated over all), the running
    // ones' mean speed and the fastest (m/s).
    int StandingDrops() const { return standingDrops_; }
    int RunningDrops() const { return runningDrops_; }
    float RunningMeanSpeed() const { return runningMean_; }
    float RunningFastest() const { return runningFastest_; }

private:
    static constexpr int kMaxMips = 7; // (the rules read up to LOD 5)
    bool ready_ = false, reset_ = true;
    int width_ = 0, height_ = 0, capacity_ = 0, mips_ = 1;
    int waterIndex_ = 0, fogIndex_ = 0;
    std::uint32_t cursor_ = 0;
    double emitCarry_ = 0.0, dryFast_ = 0.0, drySlow_ = 0.0, lastStep_ = -1.0;
    double sprayCarry_ = 0.0; // (the vehicle ahead's spray: its candidates not yet issued)
    double microOldAt_ = -1e9; // the last remap that copied the micro map (its copy let go 10 s after: Remap, Step)
    std::uint32_t statsTick_ = 0; // steps counted for the counters' one step in eight (FxStep::everyStats)
    ComPtr<ID3D11Buffer> drops_;
    ComPtr<ID3D11UnorderedAccessView> dropsUav_;
    ComPtr<ID3D11ShaderResourceView> dropsSrv_;
    ComPtr<ID3D11Texture2D> water_[2], final_, fog_[2], wipers_, load_;
    ComPtr<ID3D11ShaderResourceView> waterSrv_[2], waterMipSrv_[2][kMaxMips], finalSrv_, fogSrv_[2], wipersSrv_;
    ComPtr<ID3D11RenderTargetView> waterMipRtv_[2][kMaxMips], finalRtv_, fogRtv_[2], wipersRtv_;
    ComPtr<ID3D11UnorderedAccessView> loadUav_;
    // Drops that join (shaders/fxw_sim.hlsl CSFxMerge*): the grid's heads (sized by the pane, made as needed), and per drop
    // the next of its cell, the drop it joins, what joins it.
    ComPtr<ID3D11Buffer> cellHead_, cellNext_, mergeTarget_, accum_, joinInfo_;
    ComPtr<ID3D11UnorderedAccessView> cellHeadUav_, cellNextUav_, mergeTargetUav_, accumUav_, joinInfoUav_;
    UINT cellHeadCount_ = 0;
    // The blades' second target: what this frame's pass of a worn rubber does (x the share it removes, y the film, z the rivulets it
    // lays, w laid this frame), with four mips (the thick water reads its LOD 3); cleared to a sound wipe (1, 0, 0, 0). Made on the
    // first step of a pane with blades.
    ComPtr<ID3D11Texture2D> quality_;
    ComPtr<ID3D11ShaderResourceView> qualitySrv_;
    ComPtr<ID3D11RenderTargetView> qualityRtv_;
    bool qualityFailed_ = false;
    bool MakeQuality(ID3D11DeviceContext* ctx);
    // The blades' strokes (CSFxStrokes), and three staging copies read a few frames late.
    ComPtr<ID3D11Buffer> strokes_, strokesStaging_[3];
    ComPtr<ID3D11UnorderedAccessView> strokesUav_;
    ComPtr<ID3D11ShaderResourceView> strokesSrv_;
    int strokesRing_ = 0, strokesCopies_ = 0;
    int strokeCount_[4] = {-1, -1, -1, -1};
    // What worn blades left (PSFxTraces), two in turn; made on the first step of a pane with blades and wear.
    ComPtr<ID3D11Texture2D> traces_[2];
    ComPtr<ID3D11ShaderResourceView> tracesSrv_[2];
    ComPtr<ID3D11RenderTargetView> tracesRtv_[2];
    int tracesW_ = 0, tracesH_ = 0, tracesIndex_ = 0;
    bool tracesEmpty_ = true; // (cleared, and nothing laid since)
    bool tracesFailed_ = false;
    bool MakeTraces(ID3D11DeviceContext* ctx);
    // The micro map (round 11), updated in place; the copy its remap reads (made for a remap and let go after it); its sums for the logs
    // (four counters, staging copies read kMicroRing - 1 steps late: with two frames in flight a copy of two steps before was often not
    // done, and the log stood on a stale value for tens of seconds - bench); the fresh read-backs in a row that found it next to empty,
    // and whether the rain's inputs make droplets likely (MicroShows).
    static constexpr int kMicroRing = 4;
    int microZeroReads_ = 0;
    bool microSourceLikely_ = false;
    ComPtr<ID3D11Texture2D> micro_, microOld_;
    ComPtr<ID3D11UnorderedAccessView> microUav_;
    ComPtr<ID3D11ShaderResourceView> microSrv_, microOldSrv_;
    int microW_ = 0, microH_ = 0;
    bool microEmpty_ = true; // (cleared, and not stepped since)
    ComPtr<ID3D11Buffer> microStats_, microStatsStaging_[kMicroRing];
    ComPtr<ID3D11UnorderedAccessView> microStatsUav_;
    int microStatsRing_ = 0, microStatsCopies_ = 0;
    float microCover_ = 0.0f, microRadius_ = 0.0f, microDryCover_ = 0.0f, microDryShare_ = 0.0f;
    std::uint32_t microSeed_ = 0;
    // (the surface's last mip - one texel, the pane's mean - copied each step into a ring and read three steps later)
    ComPtr<ID3D11Texture2D> meanStaging_[3];
    UINT meanMip_ = 0;
    int meanRing_ = 0, meanCopies_ = 0;
    float dropsCover_ = 0.0f, trailCover_ = 0.0f;
    ComPtr<ID3D11Buffer> stats_, statsStaging_[3];
    ComPtr<ID3D11UnorderedAccessView> statsUav_;
    int statsRing_ = 0, statsCopies_ = 0;
    int standingDrops_ = 0, runningDrops_ = 0;
    float runningMean_ = 0.0f, runningFastest_ = 0.0f;
};

} // namespace rr::gfx
