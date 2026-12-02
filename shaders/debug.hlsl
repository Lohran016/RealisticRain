// entries: ps:PSSolid=debug_solid_ps
// Debug: paints replayed game geometry in a solid colour (used to identify which draw calls are the cabin glass).
// The input signature is SV_Position only, so it links with any vertex shader that outputs the position first.

cbuffer SolidCB : register(b0) { float4 g_color; };

float4 PSSolid(float4 pos : SV_Position) : SV_Target { return g_color; }
