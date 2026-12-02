#include "game/glass_maps.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <system_error>

#include "game/game_log.h"
#include "game/mod_archive.h"
#include "game/mod_device.h"

namespace rr::game {
namespace {

std::string Utf8Of(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

std::string FileNameOf(const std::string& device) {
    const std::size_t at = device.find_last_of("/\\");
    return at == std::string::npos ? device : device.substr(at + 1);
}

// The game's log, read shared while the game writes it; empty when it cannot be read.
std::string ReadLog(const std::filesystem::path& file) {
    const ByteSource src = FileSource(file);
    if (!src.read || src.size == 0 || src.size > (64ull << 20)) return {};
    std::string text(static_cast<std::size_t>(src.size), '\0');
    if (!src.read(0, text.data(), text.size())) return {};
    return text;
}

} // namespace

GlassMapSources ListGlassMapSources(const std::filesystem::path& gameRoot, const std::filesystem::path& gameLog) {
    GlassMapSources out;
    int mods = 0;
    if (!gameLog.empty()) {
        const ModLogState state = ParseActiveMods(ReadLog(gameLog));
        // (mounted from the lowest priority to the highest: the last one's file is the one the game takes)
        for (auto it = state.mods.rbegin(); it != state.mods.rend(); ++it)
            if (!it->device.empty()) {
                out.devices.push_back(it->device);
                ++mods;
            }
    }
    std::vector<std::pair<int, std::string>> archives; // (rank, path)
    std::error_code ec;
    if (!gameRoot.empty())
        for (std::filesystem::directory_iterator it(gameRoot, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code fileEc;
            if (!it->is_regular_file(fileEc) || fileEc) continue;
            const std::string name = LowerAscii(Utf8Of(it->path().filename()));
            if (name.size() < 5 || name.compare(name.size() - 4, 4, ".scs") != 0) continue;
            // Vehicles' files first: the base game's vehicle archive, then the dlc archives; the map, the sounds and the rest last
            // (their tables are the largest and hold no interior).
            const int rank = name == "base_vehicle.scs" ? 0 : name.rfind("dlc_", 0) == 0 ? 1 : name == "base.scs" || name == "base_share.scs" ? 2 : 3;
            archives.emplace_back(rank, Utf8Of(it->path()));
        }
    std::sort(archives.begin(), archives.end());
    for (auto& a : archives) out.devices.push_back(std::move(a.second));
    out.note = std::to_string(mods) + " mod device(s), " + std::to_string(archives.size()) + " game archive(s)";
    return out;
}

std::vector<GlassMapResult> LoadGlassMaps(const std::vector<GlassMapRequest>& panes, const GlassMapSources& sources, std::string* summary) {
    std::vector<GlassMapResult> out(panes.size());
    // Each distinct path once (a left and a right window may share a mask; many panes name none).
    struct Wanted {
        GameImage image;
        std::string note;
        bool done = false;
    };
    std::map<std::string, Wanted> wanted;
    for (const GlassMapRequest& r : panes) {
        if (!r.mask.empty()) wanted[r.mask];
        if (!r.depth.empty()) wanted[r.depth];
    }
    std::size_t missing = wanted.size();
    int opened = 0, read = 0, failed = 0;
    for (const std::string& device : sources.devices) {
        if (missing == 0) break;
        std::string why;
        std::unique_ptr<ModArchive> archive = OpenModDevice(device, why);
        if (!archive) continue; // (an archive that cannot be opened: the next one)
        ++opened;
        for (auto& [path, w] : wanted) {
            if (w.done || !archive->Exists(path)) continue;
            // The first device that holds the file is the one the game takes it from: read or not, the search ends here.
            w.done = true;
            --missing;
            std::string fail;
            if (ReadGameTexture8(*archive, path, w.image, &fail) && w.image.width > 0 && w.image.height > 0 &&
                w.image.pixels.size() == static_cast<std::size_t>(w.image.width) * static_cast<std::size_t>(w.image.height)) {
                w.note = FileNameOf(device);
                ++read;
            } else {
                w.image = GameImage{};
                w.note = "not read from " + FileNameOf(device) + " (" + (fail.empty() ? "no image" : fail) + ")";
                ++failed;
            }
        }
    }
    for (auto& [path, w] : wanted)
        if (!w.done) w.note = "in none of the game's archives";
    for (std::size_t i = 0; i < panes.size(); ++i) {
        if (!panes[i].mask.empty()) {
            const Wanted& w = wanted[panes[i].mask];
            out[i].mask = w.image;
            out[i].maskNote = w.note;
        }
        if (!panes[i].depth.empty()) {
            const Wanted& w = wanted[panes[i].depth];
            out[i].depth = w.image;
            out[i].depthNote = w.note;
        }
    }
    if (summary)
        *summary = std::to_string(wanted.size()) + " texture(s) asked, " + std::to_string(read) + " read, " + std::to_string(failed) + " unreadable, " +
                   std::to_string(missing) + " not found; " + std::to_string(opened) + " of " + std::to_string(sources.devices.size()) + " device(s) opened (" +
                   sources.note + ")";
    return out;
}

GameImage SmoothGlassMask(const GameImage& mask, int scale, double sigma) {
    GameImage out;
    if (mask.width <= 0 || mask.height <= 0 || mask.width > 2048 || mask.height > 2048 ||
        mask.pixels.size() != static_cast<std::size_t>(mask.width) * static_cast<std::size_t>(mask.height))
        return out;
    scale = std::clamp(scale, 1, 8);
    const int w = mask.width * scale, h = mask.height * scale;
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    std::vector<float> a(n), b(n);
    for (int y = 0; y < h; ++y) {
        const std::size_t row = static_cast<std::size_t>(y / scale) * static_cast<std::size_t>(mask.width);
        for (int x = 0; x < w; ++x)
            a[static_cast<std::size_t>(y) * w + x] = static_cast<float>(static_cast<unsigned char>(mask.pixels[row + static_cast<std::size_t>(x / scale)])) / 255.0f;
    }
    // A Gaussian of `sigma` original texels, as two passes; past the picture its border's texels go on (a glass that fills its
    // pane to the edge stays whole there).
    const double s = std::max(sigma, 0.05) * scale;
    const int r = std::max(1, static_cast<int>(std::ceil(3.0 * s)));
    std::vector<float> kernel(static_cast<std::size_t>(2 * r + 1));
    double sum = 0.0;
    for (int i = -r; i <= r; ++i) sum += kernel[static_cast<std::size_t>(i + r)] = static_cast<float>(std::exp(-0.5 * i * i / (s * s)));
    for (float& k : kernel) k = static_cast<float>(k / sum);
    for (int y = 0; y < h; ++y) {
        const float* in = a.data() + static_cast<std::size_t>(y) * w;
        float* to = b.data() + static_cast<std::size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            float v = 0.0f;
            for (int i = -r; i <= r; ++i) v += kernel[static_cast<std::size_t>(i + r)] * in[std::clamp(x + i, 0, w - 1)];
            to[x] = v;
        }
    }
    out.width = w;
    out.height = h;
    out.pixels.resize(n);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float v = 0.0f;
            for (int i = -r; i <= r; ++i) v += kernel[static_cast<std::size_t>(i + r)] * b[static_cast<std::size_t>(std::clamp(y + i, 0, h - 1)) * w + x];
            out.pixels[static_cast<std::size_t>(y) * w + x] = static_cast<char>(static_cast<unsigned char>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)));
        }
    return out;
}

} // namespace rr::game
