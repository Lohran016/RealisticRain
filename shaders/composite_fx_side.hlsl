// entries: ps:PSComposite=composite_fx_side_ps
// The composite (composite.hlsl) with the reference water (FxLook) in place of this plugin's water, for a pane without blades,
// without the debug views (RainSystem::Impl::Composite picks it while the reference water runs).
#define RR_COMPOSITE_SIDE 1
#define RR_COMPOSITE_DEBUG 0
#define RR_COMPOSITE_LOOK 2
#include "composite.hlsl"
