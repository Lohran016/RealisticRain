#pragma once
// The game's own shaders told by their CONTENT, without Direct3D: unit tested (2026-11-15, the design notes).
//
// The plugin finds its way in the game's frame by the frame's STRUCTURE: which swap chain presents, which context draws most,
// which blend states the glass pass uses, which kind of target the raindrops are drawn into. Every layer that sits between the
// game and the screen changes that structure - a driver's frame generation presents through a device of its own, an injector adds
// passes, an upscaler changes the sizes - and five of the six "no water at all" logs players sent (2026-11-10 to 12) were the
// plugin attached to the device that presents instead of the one the game draws on.
//
// None of those layers changes the game's shaders. A compiled shader is a DXBC container, and the container carries in its header
// (bytes 4 to 19) the compiler's own 16-byte digest of its content: the same bytes for the same shader in every installation of
// the same game build, whatever device creates it and whatever is installed around the game. A shader seen at its creation
// (hooks/shader_hooks.cpp: ID3D11Device::CreatePixelShader) is known from then on by that digest; the device that creates the
// game's raindrop shader is the game's device, and a draw with it is a raindrop draw in any pass.
//
// Which digests are the game's is LEARNT, not copied from anywhere: the frame's structure, where it is recognised (the game's
// raindrop pass), shows which shader the raindrops are drawn with; its digest goes to the log and to a small file beside the
// plugin, so that the next session - and, once the digests measured on the developer's PC are built in, every player's - knows
// it from its first frame.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rr::sim {

// The digest a DXBC container carries at offset 4 (two 64-bit halves, as the bytes lie in the file).
struct ShaderDigest {
    std::uint64_t lo = 0, hi = 0;
    bool operator==(const ShaderDigest&) const = default;
    explicit operator bool() const { return lo != 0 || hi != 0; }
};

// False when the bytes are no DXBC container: fewer than 20 of them, another magic, or a digest of zeros (no compiler leaves one).
bool DxbcDigest(const void* bytecode, std::size_t size, ShaderDigest& out);
// 32 hexadecimal digits, in the order of the file's bytes; ParseDigest reads them back (false: not 32 hex digits).
std::string DigestText(const ShaderDigest& d);
bool ParseDigest(std::string_view text, ShaderDigest& out);

// What a shader of the game's is for. Only kinds the plugin acts on.
enum class GameShader : int {
    Unknown = 0,
    Raindrops = 1, // the pixel shader of the game's raindrops on the cab glass (one draw per pane in view)
};
const char* GameShaderName(GameShader kind);
GameShader GameShaderOfName(std::string_view name);

// The digests known to be the game's: built in (measured, per game build) and learnt on this PC.
class GameShaderTable {
public:
    struct Entry {
        ShaderDigest digest;
        GameShader kind = GameShader::Unknown;
        std::string game; // where it was seen: "eurotrucks2 1.62.3.3"
        bool builtIn = false;
    };
    GameShader Kind(const ShaderDigest& d) const;
    // A digest shown to be of that kind. True when it was not known (it is then worth a log line and a save). A digest known as
    // another kind keeps the kind it has: the first evidence stands, and the caller is told by `conflict`.
    bool Learn(const ShaderDigest& d, GameShader kind, std::string_view game, bool builtIn = false, bool* conflict = nullptr);
    // The learnt entries (not the built-in ones) as lines "<kind> <32 hex digits> <game>", and the reading of such lines back
    // (returns how many were taken; lines that do not parse are skipped).
    std::string Serialize() const;
    int Load(std::string_view text);
    // The digests measured in the games themselves (shader_identity.cpp: kBuiltIn), as built-in entries. Returns how many
    // were taken (all of them, on a table that held none).
    int LearnBuiltIn();
    const std::vector<Entry>& Entries() const { return entries_; }

private:
    std::vector<Entry> entries_;
};

} // namespace rr::sim
