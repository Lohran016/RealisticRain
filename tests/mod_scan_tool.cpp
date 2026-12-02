// rr_tests --mod-scan <game.log.txt> [--all]: the developer tools' mod truck discovery (src/dev/mod_catalog.cpp) run outside
// the game, on a copy or the live file of the game's log and the mods it names (read only, opened shared). Prints the mods of
// the last profile selection with their trucks and ready configurations; --all also scans every device the log ever mounted
// (the mod manager's reading included) and each one's manifest.sii, to try every archive format on this PC. Not a unit test:
// a check by hand; nothing of it ships.

#include <chrono>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <algorithm>
#include <fstream>

#include "game/game_log.h"
#include "game/game_texture.h"
#include "game/glass_maps.h"
#include "game/game_vehicles.h"
#include "game/mod_device.h"
#include "game/mod_trucks.h"
#include "game/sii.h"

using namespace rr::game;

namespace {

void PrintScan(const ModScan& scan) {
    std::printf("    %s, %zu entries; %d .sii read, %d skipped; %zu trucks\n", scan.kind.c_str(), scan.entries, scan.siiRead, scan.siiSkipped,
                scan.trucks.size());
    for (const ModTruck& t : scan.trucks) {
        std::printf("    TRUCK %s  (folder %s): %s %s, %zu ready configurations\n", t.id.c_str(), t.folder.c_str(), t.brand.c_str(), t.model.c_str(),
                    t.configs.size());
        for (const ModTruckConfig& c : t.configs)
            std::printf("      %s  cabin %s, chassis %s, %d accessories, %d parts missing in the mod%s%s\n", c.path.c_str(),
                        c.cabin.empty() ? "-" : c.cabin.c_str(), c.chassis.empty() ? "-" : c.chassis.c_str(), c.accessories, c.missingParts,
                        c.loadable ? "" : ", NOT LOADABLE: ", c.loadable ? "" : c.why.c_str());
    }
    for (const std::string& n : scan.notes) std::printf("    note: %s\n", n.c_str());
}

} // namespace

int RunModScanTool(int argc, char** argv) {
    if (argc < 1) {
        std::printf("usage: rr_tests --mod-scan <game.log.txt> [--all]\n"
                    "       rr_tests --mod-scan --device <archive or folder>      (one device scanned)\n"
                    "       rr_tests --mod-scan --list <archive or folder> <dir>  (one folder of it listed)\n"
                    "       rr_tests --mod-scan --tex <archive> <path.tobj> <out.pgm>  (one glass texture read, written as a PGM)\n"
                    "       rr_tests --mod-scan --glass-maps <game root> <game.log.txt or -> <path.tobj> [...]  (glass textures as the plugin finds them)\n");
        return 2;
    }
    if (std::strcmp(argv[0], "--glass-maps") == 0 && argc >= 4) {
        // the textures of glass panes as the plugin loads them (src/game/glass_maps.h)
        const std::filesystem::path root(std::u8string(reinterpret_cast<const char8_t*>(argv[1]), std::strlen(argv[1])));
        const std::filesystem::path log =
            std::strcmp(argv[2], "-") == 0 ? std::filesystem::path() : std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(argv[2]), std::strlen(argv[2])));
        std::vector<GlassMapRequest> panes;
        for (int i = 3; i < argc; ++i) panes.push_back({argv[i], ""});
        const auto t0 = std::chrono::steady_clock::now();
        const GlassMapSources sources = ListGlassMapSources(root, log);
        std::string summary;
        const std::vector<GlassMapResult> maps = LoadGlassMaps(panes, sources, &summary);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%s; %.1f ms\n", summary.c_str(), ms);
        for (std::size_t i = 0; i < maps.size(); ++i) {
            std::size_t set = 0;
            for (const char c : maps[i].mask.pixels) set += static_cast<unsigned char>(c) > 127 ? 1 : 0;
            std::printf("  %s: %dx%d, %.1f %% over 127 - %s\n", panes[i].mask.c_str(), maps[i].mask.width, maps[i].mask.height,
                        maps[i].mask.pixels.empty() ? 0.0 : 100.0 * static_cast<double>(set) / static_cast<double>(maps[i].mask.pixels.size()),
                        maps[i].maskNote.c_str());
        }
        return 0;
    }
    if (std::strcmp(argv[0], "--tex") == 0 && argc >= 4) {
        std::string err;
        auto archive = OpenModDevice(argv[1], err);
        if (!archive) {
            std::printf("NOT OPENED: %s\n", err.c_str());
            return 1;
        }
        GameImage img;
        std::string why;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = ReadGameTexture8(*archive, argv[2], img, &why);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!ok) {
            std::printf("NOT READ: %s\n", why.c_str());
            return 1;
        }
        const auto [lo, hi] = std::minmax_element(img.pixels.begin(), img.pixels.end(), [](char a, char b) { return static_cast<unsigned char>(a) < static_cast<unsigned char>(b); });
        std::size_t set = 0;
        for (const char c : img.pixels) set += static_cast<unsigned char>(c) > 127 ? 1 : 0;
        std::printf("%dx%d, min %d, max %d, %.1f %% over 127 (%.2f ms)\n", img.width, img.height, static_cast<unsigned char>(*lo), static_cast<unsigned char>(*hi),
                    100.0 * static_cast<double>(set) / static_cast<double>(img.pixels.size()), ms);
        std::ofstream pgm(argv[3], std::ios::binary);
        pgm << "P5\n" << img.width << " " << img.height << "\n255\n";
        pgm.write(img.pixels.data(), static_cast<std::streamsize>(img.pixels.size()));
        return pgm ? 0 : 1;
    }
    if (std::strcmp(argv[0], "--game") == 0 && argc >= 2) {
        // the game's own vehicles, as the developer tools' brand groups find them (src/game/game_vehicles.h): `--game <game root>`
        const std::filesystem::path root(std::u8string(reinterpret_cast<const char8_t*>(argv[1]), std::strlen(argv[1])));
        const auto t0 = std::chrono::steady_clock::now();
        const std::vector<std::string> archives = ListVehicleArchives(root);
        const std::filesystem::path locale = root / "locale.scs";
        std::error_code ec;
        const std::string localeDevice = std::filesystem::exists(locale, ec) ? locale.string() : std::string();
        const GameVehicleScan scan = ScanGameVehicles(archives, localeDevice, &OpenModDevice);
        const double totalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("root %s: %zu archives, %d trucks, %d cars, %d ready configurations; locale %s (%zu strings%s%s); scan %.1f ms, with the listing %.1f ms\n",
                    argv[1], scan.archives.size(), scan.Trucks(), scan.Cars(), scan.Configs(), scan.localeLoaded ? "read" : "NOT read", scan.localeStrings,
                    scan.localeLoaded ? "" : ": ", scan.localeLoaded ? "" : scan.localeWhy.c_str(), scan.scanMs, totalMs);
        for (const ArchiveScanInfo& a : scan.archives)
            std::printf("  %-40s %-10s %7zu entries  %2d trucks %2d cars %3d configs  %6.1f ms%s%s\n", a.name.c_str(), a.kind.c_str(), a.entries, a.trucks,
                        a.cars, a.configs, a.ms, a.error.empty() ? "" : "  ERROR: ", a.error.c_str());
        for (const ModTruck& v : scan.vehicles) {
            const std::vector<std::size_t> shown = DistinctConfigs(v);
            std::printf("%s %-34s => \"%s %s\" (%s) %zu configs, %zu shown\n", v.car ? "CAR  " : "TRUCK", v.id.c_str(), v.brand.c_str(), v.model.c_str(),
                        v.folder.c_str(), v.configs.size(), shown.size());
            if (argc > 2 && std::strcmp(argv[2], "--configs") == 0)
                for (const std::size_t i : shown)
                    std::printf("        %s  cabin %s chassis %s%s\n", v.configs[i].path.c_str(), v.configs[i].cabin.c_str(), v.configs[i].chassis.c_str(),
                                v.configs[i].loadable ? "" : "  NOT LOADABLE");
        }
        for (const std::string& n : scan.notes) std::printf("note: %s\n", n.c_str());
        return 0;
    }
    if (std::strcmp(argv[0], "--cat") == 0 && argc >= 3) {
        // one file of an archive as text (a .sii unscrambled), for reading the game's own data by hand
        std::string err;
        auto archive = OpenModDevice(argv[1], err);
        if (!archive) {
            std::printf("NOT OPENED: %s\n", err.c_str());
            return 1;
        }
        const ReadResult r = archive->Read(argv[2], 8u << 20);
        if (!r.ok()) {
            std::printf("NOT READ: %s %s\n", ReadStatusName(r.status), r.why.c_str());
            return 1;
        }
        std::string text;
        if (!SiiToText(r.data, text)) text = r.data;
        std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }
    if ((std::strcmp(argv[0], "--device") == 0 && argc >= 2) || (std::strcmp(argv[0], "--list") == 0 && argc >= 3)) {
        std::string err;
        const auto s0 = std::chrono::steady_clock::now();
        auto archive = OpenModDevice(argv[1], err);
        if (!archive) {
            std::printf("NOT OPENED: %s\n", err.c_str());
            return 1;
        }
        if (std::strcmp(argv[0], "--list") == 0) {
            std::vector<ArchiveEntry> list;
            const bool ok = archive->List(argv[2], list);
            std::printf("%s (%s, %zu entries) %s: %s, %zu names\n", argv[1], archive->Kind(), archive->EntryCount(), argv[2], ok ? "listed" : "NOT LISTED",
                        list.size());
            for (const ArchiveEntry& e : list) std::printf("  %s%s\n", e.name.c_str(), e.directory ? "/" : "");
            return ok ? 0 : 1;
        }
        const ModScan scan = ScanModArchive(*archive);
        PrintScan(scan);
        std::printf("    %.1f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s0).count());
        return 0;
    }
    const bool all = argc > 1 && std::strcmp(argv[1], "--all") == 0;
    const std::string logPath = argv[0];
    std::string why;
    const ByteSource src = FileSource(std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(logPath.data()), logPath.size())), &why);
    if (!src.read || src.size > (64ull << 20)) {
        std::printf("cannot read %s: %s\n", logPath.c_str(), why.c_str());
        return 1;
    }
    std::string text(static_cast<std::size_t>(src.size), '\0');
    if (!text.empty() && !src.read(0, text.data(), text.size())) {
        std::printf("cannot read %s\n", logPath.c_str());
        return 1;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const ModLogState state = ParseActiveMods(text);
    const double parseMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("log: %zu bytes, parsed in %.2f ms\n", text.size(), parseMs);
    std::printf("profile selected: %s '%s' at byte %zu; [mods] Active %d; mod pool %d packs, %d files; %zu mods\n",
                state.profileSelected ? "yes" : "no", state.profile.c_str(), state.selectionAt, state.declaredActive, state.poolPacks,
                state.poolFiles, state.mods.size());
    const ModCatalog cat = BuildModCatalog(state, &OpenModDevice);
    std::printf("catalog: %d trucks, %d rows, scanned in %.1f ms\n", cat.Trucks(), cat.Rows(), cat.scanMs);
    for (const ModEntry& m : cat.mods) {
        std::printf("MOD \"%s\" %s by %s [%s, workshop %s, package %s]\n  device %s\n", m.mod.name.c_str(), m.mod.version.c_str(),
                    m.mod.author.empty() ? "?" : m.mod.author.c_str(), m.mod.source.c_str(), m.mod.workshopId.empty() ? "-" : m.mod.workshopId.c_str(),
                    m.mod.package.c_str(), m.mod.device.c_str());
        if (!m.opened) std::printf("    NOT OPENED: %s\n", m.openError.c_str());
        else PrintScan(m.scan);
    }
    if (!all) return 0;

    // every device the log mounted to the mod pool, once
    std::printf("\n--all: every device of the log\n");
    std::set<std::string> seen;
    std::size_t pos = 0;
    static constexpr std::string_view kKey = "[fs] device ", kEnd = " mounted to mod pool.";
    while ((pos = text.find(kKey, pos)) != std::string::npos) {
        const std::size_t end = text.find(kEnd, pos);
        const std::size_t eol = text.find('\n', pos);
        if (end == std::string::npos || (eol != std::string::npos && end > eol)) {
            pos += kKey.size();
            continue;
        }
        const std::string device = text.substr(pos + kKey.size(), end - pos - kKey.size());
        pos = end;
        if (!seen.insert(device).second) continue;
        std::printf("DEVICE %s\n", device.c_str());
        const auto s0 = std::chrono::steady_clock::now();
        std::string err;
        auto archive = OpenModDevice(device, err);
        if (!archive) {
            std::printf("    NOT OPENED: %s\n", err.c_str());
            continue;
        }
        const ReadResult manifest = archive->Read("manifest.sii", kMaxSiiBytes);
        std::string mtext, mwhy;
        const bool mok = manifest.ok() && SiiToText(manifest.data, mtext, &mwhy);
        std::printf("    manifest.sii: %s, %zu bytes, format %s, text %s%s\n", ReadStatusName(manifest.status), manifest.data.size(),
                    manifest.ok() ? SiiFormatName(DetectSiiFormat(manifest.data)) : "-", mok ? "ok" : "no ", mok ? "" : mwhy.c_str());
        const ModScan scan = ScanModArchive(*archive);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s0).count();
        PrintScan(scan);
        std::printf("    %.1f ms\n", ms);
    }
    return 0;
}
