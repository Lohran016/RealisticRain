// entries: ps:PSSealFxMap=seal_fx_map
// The reference water's seal of a door window by the engine's pane, its maps' pass (shaders/seal.hlsl PSSealFxMap): a file of its own
// because a pixel shader has no group memory, and seal.hlsl's CSSealField uses some.
#define RR_SEAL_PIXEL 1
#include "seal.hlsl"
