// entries: ps:PSGlassInfo=glass_info_ps ps:PSOutsideGlass=outside_glass_ps
// Replays the game's own cabin-glass draw calls into the plugin's glass buffer: for every pixel where the truck's glass
// is the visible surface, its depth and coverage. The composite then puts the water exactly on the real glass of any
// truck, occluded by whatever the game draws in front of it (the replay keeps the game's depth test).
// Input signature: SV_Position only, so it links with the game's vertex shaders (position is their first output).

cbuffer GlassCB : register(b0) {
    float4 g_viewport; // x MinDepth, y MaxDepth of the game's viewport during the draw
};

// x: depth in the projection's own [0, 1] range (the cabin is drawn into a compressed depth range of the viewport so it
//    never clips into the world; that range is undone here).
// y: 1 / clip w. The pixel shader receives the clip-space w, the view depth of the glass in metres, whatever depth
//    range or near plane the cabin pass uses. Stored inverted so that, like x with reversed depth, it grows toward the
//    eye and the max blend keeps the nearest glass; y > 0 marks coverage.
float4 PSGlassInfo(float4 pos : SV_Position) : SV_Target0 {
    float range = max(g_viewport.y - g_viewport.x, 1e-6f);
    return float4(saturate((pos.z - g_viewport.x) / range), 1.0f / max(pos.w, 1e-4f), 0.0f, 0.0f);
}

// A translucent part of the vehicle that is not its glass, within a few metres of the eye - a tinted sun visor in front of the
// windshield: 1 / view depth, into a buffer of its own (max blend: the nearest). The game draws it without depth, so the scene depth shows the
// sky through it, and a drop on the windshield in front of it bent the view by the far scene's full angle: white dots of sky on the
// dark visor (the DAF XF105, the user's report of 2026-11-11).
float4 PSOutsideGlass(float4 pos : SV_Position) : SV_Target0 {
    if (pos.w > 4.0f) discard;
    return float4(1.0f / max(pos.w, 1e-4f), 0.0f, 0.0f, 0.0f);
}
