#include "simulation/shader_identity.h"

#include <cstring>

namespace rr::sim {

bool DxbcDigest(const void* bytecode, std::size_t size, ShaderDigest& out) {
    out = ShaderDigest{};
    if (!bytecode || size < 20) return false;
    const auto* b = static_cast<const unsigned char*>(bytecode);
    if (b[0] != 'D' || b[1] != 'X' || b[2] != 'B' || b[3] != 'C') return false;
    std::memcpy(&out.lo, b + 4, 8);
    std::memcpy(&out.hi, b + 12, 8);
    return static_cast<bool>(out);
}

std::string DigestText(const ShaderDigest& d) {
    static const char kHex[] = "0123456789abcdef";
    unsigned char bytes[16];
    std::memcpy(bytes, &d.lo, 8);
    std::memcpy(bytes + 8, &d.hi, 8);
    std::string text(32, '0');
    for (int i = 0; i < 16; ++i) {
        text[static_cast<std::size_t>(i) * 2] = kHex[bytes[i] >> 4];
        text[static_cast<std::size_t>(i) * 2 + 1] = kHex[bytes[i] & 15];
    }
    return text;
}

bool ParseDigest(std::string_view text, ShaderDigest& out) {
    out = ShaderDigest{};
    if (text.size() != 32) return false;
    unsigned char bytes[16];
    for (int i = 0; i < 16; ++i) {
        int v = 0;
        for (int k = 0; k < 2; ++k) {
            const char c = text[static_cast<std::size_t>(i) * 2 + static_cast<std::size_t>(k)];
            const int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (h < 0) return false;
            v = v * 16 + h;
        }
        bytes[i] = static_cast<unsigned char>(v);
    }
    std::memcpy(&out.lo, bytes, 8);
    std::memcpy(&out.hi, bytes + 8, 8);
    return true;
}

const char* GameShaderName(GameShader kind) {
    switch (kind) {
    case GameShader::Raindrops: return "raindrops";
    default: return "unknown";
    }
}

GameShader GameShaderOfName(std::string_view name) { return name == "raindrops" ? GameShader::Raindrops : GameShader::Unknown; }

GameShader GameShaderTable::Kind(const ShaderDigest& d) const {
    if (!d) return GameShader::Unknown;
    for (const Entry& e : entries_)
        if (e.digest == d) return e.kind;
    return GameShader::Unknown;
}

bool GameShaderTable::Learn(const ShaderDigest& d, GameShader kind, std::string_view game, bool builtIn, bool* conflict) {
    if (conflict) *conflict = false;
    if (!d || kind == GameShader::Unknown) return false;
    for (const Entry& e : entries_) {
        if (!(e.digest == d)) continue;
        if (e.kind != kind && conflict) *conflict = true;
        return false;
    }
    entries_.push_back(Entry{d, kind, std::string(game), builtIn});
    return true;
}

std::string GameShaderTable::Serialize() const {
    std::string text;
    for (const Entry& e : entries_) {
        if (e.builtIn) continue;
        text += GameShaderName(e.kind);
        text += ' ';
        text += DigestText(e.digest);
        if (!e.game.empty()) {
            text += ' ';
            text += e.game;
        }
        text += '\n';
    }
    return text;
}

namespace {
// The digests measured in the games themselves, on the developer's PC, in sessions of the plugin's own (the frame's structure
// showed the shader, the creation hook gave its digest: never copied from anywhere). A digest is content - it holds for every
// installation that hands Direct3D the same bytes, and says nothing where a mod replaces the shader or a game version ships
// another: there the frame's structure still shows it, and it is learnt on that PC (GameShaderTable::Load).
struct BuiltIn {
    const char* digest;
    GameShader kind;
    const char* game; // where it was measured, and the session
};
constexpr BuiltIn kBuiltIn[] = {
    {"844db95aba6a7d1afd8b450a1ebf4b56", GameShader::Raindrops, "eurotrucks2 1.62.3.3 (session e392, 2026-11-15)"},
};
} // namespace

int GameShaderTable::LearnBuiltIn() {
    int taken = 0;
    for (const BuiltIn& b : kBuiltIn) {
        ShaderDigest d;
        if (ParseDigest(b.digest, d) && Learn(d, b.kind, b.game, true)) ++taken;
    }
    return taken;
}

int GameShaderTable::Load(std::string_view text) {
    int taken = 0;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        if (line.empty() || line.front() == '#') continue;
        const std::size_t s1 = line.find(' ');
        if (s1 == std::string_view::npos) continue;
        const GameShader kind = GameShaderOfName(line.substr(0, s1));
        std::string_view rest = line.substr(s1 + 1);
        const std::size_t s2 = rest.find(' ');
        ShaderDigest d;
        if (kind == GameShader::Unknown || !ParseDigest(rest.substr(0, s2), d) || !d) continue;
        const std::string_view game = s2 == std::string_view::npos ? std::string_view{} : rest.substr(s2 + 1);
        if (Learn(d, kind, game)) ++taken;
    }
    return taken;
}

} // namespace rr::sim
