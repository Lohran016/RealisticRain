// entries: ps:PSComposite=composite_look_side_ps
// The composite (composite.hlsl) with the water's look rebuilt after the user's reference (LookWater) in place of the look until
// 2026-11-15, for a pane no blade sweeps, without the debug views (RainSystem::Impl::Composite picks it by the look in use; with a
// debug view on, the shaders of the older look draw).
#define RR_COMPOSITE_SIDE 1
#define RR_COMPOSITE_DEBUG 0
#define RR_COMPOSITE_LOOK 1
#include "composite.hlsl"
