#pragma once
// The system DXGI / Direct3D 11 functions the plugin hooks, found in ANOTHER process: rundll32 runs this DLL's exported
// RRProbeOffsetsW, which makes the temporary WARP device and swap chain there and writes each function's place inside its
// module (the same file is mapped in every process, so the place is the same in the game). Used only when a layer in the game
// breaks on a temporary device made inside it: OptiScaler 0.9.5 together with RivaTuner made ETS2 fall in its next Present
// whenever a plugin made one (ours, or SnowyMoon's 0SnowyDLSS5.dll) - an access violation in the system dxgi.dll (a player's
// log 2026-11-16; reproduced 2026-11-17, docs/TROUBLESHOOTING.md). Without such a layer nothing here runs.

#include <cstdint>
#include <string>

namespace rr::hooks {

struct RemoteOffsets { // places from the start of the system module (RVA)
    std::uint32_t present = 0, resize = 0, present1 = 0, resize1 = 0; // dxgi.dll: IDXGISwapChain 8, 13; IDXGISwapChain1 22; 3 39
    std::uint32_t createPixelShader = 0;                                // d3d11.dll: ID3D11Device 15
    std::uint32_t swapChainVtable = 0; // dxgi.dll: the window swap chain's method table (IDXGISwapChain..4 share it), 0 unknown
};

// The layer in this process that breaks when a plugin makes a temporary D3D11 device (its file path), empty when none is loaded.
// RealisticRainRemoteProbe.flag beside the plugin forces the remote probe (tests).
std::wstring DeviceSensitiveLayer();

// Runs the probe in another process once and keeps the result. False with `why` when it could not.
bool RemoteProbe(RemoteOffsets& out, std::string& why);

// The kept result of a remote probe that worked; null when none ran or it failed.
const RemoteOffsets* RemoteProbeResult();

// The address in this process of `rva` inside the system module `name` (dxgi.dll, d3d11.dll), checked to lie in its code;
// null when it does not.
void* SystemFunctionAt(const wchar_t* name, std::uint32_t rva);

} // namespace rr::hooks
