// entries: ps:PSComposite=composite_side_ps
// The composite (composite.hlsl) compiled for a pane no blade sweeps, with the debug views: the parts left out are not in the code at all, and the
// shader takes fewer registers (RainSystem::Impl::Composite picks it).
#define RR_COMPOSITE_SIDE 1
#define RR_COMPOSITE_DEBUG 1
#include "composite.hlsl"
