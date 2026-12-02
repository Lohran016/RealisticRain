// entries: ps:PSComposite=composite_play_ps
// The composite (composite.hlsl) compiled for every part but the debug views: the parts left out are not in the code at all, and the
// shader takes fewer registers (RainSystem::Impl::Composite picks it).
#define RR_COMPOSITE_SIDE 0
#define RR_COMPOSITE_DEBUG 0
#include "composite.hlsl"
