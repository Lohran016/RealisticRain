// entries: ps:PSComposite=composite_fx_ps
// The composite (composite.hlsl) with the reference water (FxLook: the reference water's own maps - src/graphics/fx_water.h - and its
// own glass material) in place of this plugin's water, for a pane the blades sweep, without the debug views
// (RainSystem::Impl::Composite picks it while the reference water runs).
#define RR_COMPOSITE_SIDE 0
#define RR_COMPOSITE_DEBUG 0
#define RR_COMPOSITE_LOOK 2
#include "composite.hlsl"
