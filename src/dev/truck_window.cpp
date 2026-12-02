// The test window, opened from the plugin's panel (DIAGNOSTICS > Tests) while RealisticRainDev.dll is attached (moved here
// from the player's panel on 2026-11-04). Two kinds of test, kept apart since 2026-11-05:
//  - Glass: where the glass is - every truck of the game's ready configurations a click away, and those of the mods mounted
//    for the profile (the "Mod" group, since 2026-11-09: mod_catalog.cpp), back to the save's truck, the glass debug views
//    (mask, glass uv, depth, game glass, contact);
//  - Rain: what the water does - its debug views, the rain, the speed and the cabin's damage the blades and glass feel,
//    set for a test (the plugin's overrides, src/core/dev_api.h).
// Both save a report picture to send.

#include <windows.h>

#include <shlobj.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "dev/dev_host.h"
#include "dev/game_catalog.h"
#include "dev/mod_catalog.h"
#include "dev/truck_catalog.h"
#include "game/game_cfg.h"
#include "game/game_info.h"
#include "game/game_vehicles.h"
#include "ui/theme.h"

namespace rr::dev {
namespace {

using ui::Px;
namespace pal = ui::pal;

constexpr const char* kTestProfile = "RainTest"; // the only profile the window switches trucks in
constexpr float kPanelH = 356.0f;                // the plugin's panel height (logical pixels): the window stays above it

bool g_exported = false;      // the first switch of this game session exported the truck the player drove
std::string g_lastConfig;     // the configuration last switched to (the list's highlight)
std::string g_cheatLine, g_profile;
int g_selectTab = -1;        // a tab to show from the next frame on (dev_tab), -1 none
int g_shownTab = 0;          // the tab shown last frame (its label is drawn dark on the filled tab)
ULONGLONG g_cheatAt = 0, g_profileAt = 0;

bool IsGameVehicle(const std::string& id); // the game's own vehicles (below, after the scan's rows)

// A file of the game's folder under Documents (the running game's: Euro Truck Simulator 2 or American Truck Simulator).
std::filesystem::path GameDocumentsFile(const wchar_t* name) {
    PWSTR docs = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) return {};
    std::filesystem::path file = std::filesystem::path(docs) / game::CurrentInfo().documentsFolder / name;
    CoTaskMemFree(docs);
    return file;
}

std::filesystem::path GameLogPath() { return GameDocumentsFile(L"game.log.txt"); }

} // namespace

// The game keeps its log open for writing: a shared read of its last `tail` bytes (all of it for 0). Any thread (the mod
// trucks' scan reads it on its own).
std::string ReadGameLog(long long tail) {
    const std::filesystem::path log = GameLogPath();
    if (log.empty()) return {};
    HANDLE h = CreateFileW(log.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::string text;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (64ll << 20)) {
        const LONGLONG start = tail > 0 ? std::max<LONGLONG>(0, size.QuadPart - tail) : 0;
        LARGE_INTEGER pos{};
        pos.QuadPart = start;
        SetFilePointerEx(h, pos, nullptr, FILE_BEGIN);
        text.resize(static_cast<size_t>(size.QuadPart - start));
        DWORD read = 0;
        if (ReadFile(h, text.data(), static_cast<DWORD>(text.size()), &read, nullptr)) text.resize(read);
        else text.clear();
    }
    CloseHandle(h);
    return text;
}

namespace {

// The last line of the game's log about its cheat command ("CHEAT - ..."), read at most twice a second.
const std::string& LastCheatLine() {
    const ULONGLONG now = GetTickCount64();
    if (g_cheatAt != 0 && now - g_cheatAt < 500) return g_cheatLine;
    g_cheatAt = now;
    const std::string text = ReadGameLog(65536);
    const size_t at = text.rfind("CHEAT");
    if (at != std::string::npos) {
        const size_t b = text.rfind('\n', at), e = text.find('\n', at);
        const size_t from = b == std::string::npos ? 0 : b + 1;
        std::string line = text.substr(from, (e == std::string::npos ? text.size() : e) - from);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        g_cheatLine = line;
    }
    return g_cheatLine;
}

// Whether the game's config.cfg (written when the game ended) has g_developer above 0, which its 'cheat' command needs; read at most
// every 5 s. nullopt when the file does not say.
std::optional<bool> DeveloperFromConfig() {
    static std::optional<bool> s_value;
    static ULONGLONG s_at = 0;
    const ULONGLONG now = GetTickCount64();
    if (s_at != 0 && now - s_at < 5000) return s_value;
    s_at = now;
    s_value.reset();
    const std::filesystem::path file = GameDocumentsFile(L"config.cfg");
    if (file.empty()) return s_value;
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return s_value;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (4ll << 20)) {
        std::string text(static_cast<size_t>(size.QuadPart), '\0');
        DWORD read = 0;
        if (ReadFile(h, text.data(), static_cast<DWORD>(text.size()), &read, nullptr)) {
            text.resize(read);
            s_value = game::CfgDeveloperEnabled(text);
        }
    }
    CloseHandle(h);
    return s_value;
}

// The game profile in use: the last "Set profile finished: '<name>'" of the log, read at most every 5 s.
const std::string& ProfileName() {
    const ULONGLONG now = GetTickCount64();
    if (g_profileAt != 0 && now - g_profileAt < 5000) return g_profile;
    g_profileAt = now;
    const std::string text = ReadGameLog(0);
    static constexpr std::string_view kKey = "Set profile finished: '";
    const size_t at = text.rfind(kKey);
    if (at != std::string::npos) {
        const size_t b = at + kKey.size(), e = text.find('\'', b);
        if (e != std::string::npos) g_profile = text.substr(b, e - b);
    }
    return g_profile;
}

// The switched truck is what the game saves when it quits ('-k' does not prevent it; 2026-11-04 a switch replaced the
// RainTest save's truck): only in the test profile, and never in multiplayer.
bool SwitchAllowed() {
    const RRHostApi* h = Host();
    return h && !h->multiplayer() && ProfileName() == kTestProfile;
}

void EnableCheatTask(void*) { EnableCheatCommand(); }

// Text wrapped at whole words. ImGui 1.93's TextWrapped cut words at the window's edge in this window ("in us|e", "the c|abin",
// "µ|m": the s139 pictures, 2026-11-05).
void WrappedText(const char* text) {
    const float width = ImGui::GetContentRegionAvail().x;
    std::string_view rest(text ? text : "");
    std::string line;
    while (true) {
        const size_t space = rest.find(' ');
        const std::string_view word = rest.substr(0, space);
        std::string trial = line.empty() ? std::string(word) : line + " " + std::string(word);
        if (!line.empty() && ImGui::CalcTextSize(trial.c_str()).x > width) {
            ImGui::TextUnformatted(line.c_str());
            line.assign(word);
        } else {
            line = std::move(trial);
        }
        if (space == std::string_view::npos) break;
        rest.remove_prefix(space + 1);
    }
    if (!line.empty()) ImGui::TextUnformatted(line.c_str());
}

template <class... Args>
void Wrapped(const char* format, Args... args) {
    char text[640];
    std::snprintf(text, sizeof(text), format, args...);
    WrappedText(text);
}


void ViewButton(const RRHostApi* h, int i, float width) {
    const int current = h->debugView();
    const bool active = i == current;
    ImGui::PushStyleColor(ImGuiCol_Button, active ? pal::kFill : pal::kControl);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? pal::kFill : pal::kHover);
    ImGui::PushStyleColor(ImGuiCol_Text, active ? pal::kWindow : pal::kText);
    if (ImGui::Button(h->debugViewName(i), ImVec2(width, Px(28)))) h->setDebugView(i);
    ImGui::PopStyleColor(3);
}

// The debug views of one kind of test (indices of the Debug.View enum, src/config/config.h).
constexpr int kGlassViews[] = {0, 4, 5, 6, 8, 9};         // none, mask, glass uv, depth, game glass, contact
constexpr int kRainViews[] = {0, 1, 2, 3, 11, 12, 10, 7}; // none, height, film, micro, droplets, wipe, refraction, cover

void ViewButtons(const RRHostApi* h, float full, const int* views, int count) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, pal::kText2);
    ImGui::TextUnformatted(Tr("VISTAS DE DEPURAÇÃO", "DEBUG VIEWS"));
    ImGui::PopStyleColor();
    const float w3 = (full - Px(12)) / 3.0f;
    int shown = 0;
    for (int k = 0; k < count; ++k) {
        if (views[k] >= h->debugViewCount()) continue;
        ImGui::PushID(views[k]);
        if (shown % 3 != 0) ImGui::SameLine();
        ViewButton(h, views[k], w3);
        ImGui::PopID();
        ++shown;
    }
}

void ReportButton(const RRHostApi* h, float width) {
    if (ImGui::Button(Tr("Salvar relato", "Save report"), ImVec2(width, Px(30)))) h->requestReport();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", Tr("Grava a imagem do jogo sem o painel e um .txt com o estado (caminhão, vidro, vista, limpador, dano da "
                                   "cabine) em RealisticRainCaptures\\relatos, ao lado da DLL. Mande os dois arquivos.",
                                   "Saves the game's picture without the panel and a .txt with the state (truck, glass, view, wipers, "
                                   "cabin damage) in RealisticRainCaptures\\relatos next to the DLL. Send both files."));
    if (const char* report = h->lastReport(); report && *report) {
        ImGui::PushStyleColor(ImGuiCol_Text, pal::kOk);
        Wrapped(Tr("Salvo: %s", "Saved: %s"), std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(report)))
                                                             .filename().string().c_str());
        ImGui::PopStyleColor();
    }
}

// The rows of the "Mod" group: one node per mod that has trucks, a row per ready configuration, switched to as the base list's
// (SwitchTruck). A truck with no ready configuration, or one the console cannot take, is shown greyed with the reason.
void DrawModRows(const game::ModCatalog& cat, const std::string& current) {
    for (const game::ModEntry& m : cat.mods) {
        if (!m.opened || m.scan.trucks.empty()) continue;
        // a std::string: the "###device" id at its end must never be cut off by a long name
        const std::string node = m.mod.name + " " + m.mod.version + (m.mod.author.empty() ? std::string() : "  \xC2\xB7  " + m.mod.author) +
                                 "###" + m.mod.device;
        ImGui::SetNextItemOpen(true, ImGuiCond_Appearing);
        const bool open = ImGui::TreeNode(node.c_str());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s\n%s%s", m.mod.device.c_str(), m.mod.workshopId.empty() ? "" : "Steam Workshop ", m.mod.workshopId.c_str());
        if (!open) continue;
        for (const game::ModTruck& t : m.scan.trucks) {
            const std::string name = t.brand.empty() ? t.model : t.brand + " " + t.model;
            const bool replaces = IsGameVehicle(t.id);
            const std::string tag = replaces ? Tr("  (substitui o do jogo)", "  (replaces the game's)") : "";
            const bool sameModel = current == t.id;
            if (t.configs.empty()) {
                const std::string label = name + Tr("  (sem configuração pronta)", "  (no ready configuration)") + tag + "##" + m.mod.device + "|" + t.folder;
                ImGui::BeginDisabled();
                ImGui::Selectable(label.c_str(), false);
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(Tr("%s\nO mod não traz um arquivo de caminhão pronto (def/vehicle/truck_company, truck_dealer, ...) para este "
                                         "modelo: não há o que o 'cheat load_truck' carregue. Compre o caminhão na concessionária do jogo.\n%s",
                                         "%s\nThe mod ships no ready truck file (def/vehicle/truck_company, truck_dealer, ...) for this model: there "
                                         "is nothing for 'cheat load_truck' to load. Buy the truck at the game's dealer.\n%s"),
                                      t.id.c_str(), m.mod.name.c_str());
                continue;
            }
            const std::vector<std::string> labels = game::ConfigLabels(t, name); // rows that read alike are told apart by folder
            for (std::size_t k = 0; k < t.configs.size(); ++k) {
                const game::ModTruckConfig& c = t.configs[k];
                const std::string label = labels[k] + tag + "##" + m.mod.device + "|" + c.path;
                const bool chosen = g_lastConfig == c.path;
                if (!c.loadable) ImGui::BeginDisabled();
                if (sameModel && !chosen) ImGui::PushStyleColor(ImGuiCol_Text, pal::kAuto);
                if (ImGui::Selectable(label.c_str(), chosen) && c.loadable) SwitchTruck(c.path.c_str());
                if (sameModel && !chosen) ImGui::PopStyleColor();
                if (!c.loadable) ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    std::string tip = c.path + "\n" + t.id + "\n" + m.mod.name + " " + m.mod.version;
                    if (c.missingParts > 0) {
                        tip += "\n" + std::format("{} {}", c.missingParts,
                                                  Tr("peça(s) da pasta do caminhão faltando no mod", "part(s) of the truck's folder missing in the mod"));
                        // a truck of the game has its own parts in the game's files, which the mod's overlay on; a truck only the mod
                        // has cannot get them from the base game (another mod might). The row stays loadable.
                        if (!replaces)
                            tip += std::string("\n") + Tr("ATENÇÃO: o jogo base não tem este caminhão e não pode fornecer essas peças: ele pode "
                                                          "carregar incompleto. O clique ainda carrega; se vier quebrado, use 'Voltar ao caminhão do "
                                                          "save' antes de sair do jogo (o jogo grava o caminhão em uso).",
                                                          "WARNING: the base game does not have this truck and cannot supply these parts: it may "
                                                          "load incomplete. Clicking still loads it; if it comes up broken, use 'Back to the save's "
                                                          "truck' before quitting (the game saves the truck in use).");
                    }
                    if (!c.loadable) tip += std::string("\n") + Tr("Não carrega pelo console: ", "The console cannot load it: ") + c.why;
                    ImGui::SetTooltip("%s", tip.c_str());
                }
            }
        }
        ImGui::TreePop();
    }

    // the mods without a truck: one line, each one in its tooltip
    int without = 0;
    std::string names;
    for (const game::ModEntry& m : cat.mods) {
        if (m.opened && !m.scan.trucks.empty()) continue;
        ++without;
        names += "- " + m.mod.name;
        if (!m.opened) names += std::string(" (") + Tr("não abriu: ", "not opened: ") + m.openError + ")";
        else if (!m.scan.notes.empty()) names += " (" + m.scan.notes[0] + ")";
        names += "\n";
    }
    if (without > 0) {
        ImGui::PushStyleColor(ImGuiCol_Text, pal::kText3);
        Wrapped(Tr("%d mods ativos sem caminhão", "%d active mods without a truck"), without);
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", names.c_str());
    }
}

// The game's own vehicles for the list: one entry per scanned vehicle with the rows it shows (the first of each cabin and chassis,
// game_vehicles.h) and their labels, made once per scan.
struct GameRows {
    struct Vehicle {
        const game::ModTruck* truck = nullptr;
        std::vector<std::size_t> rows;       // indices into truck->configs
        std::vector<std::string> labels;     // one per row
    };
    const game::GameVehicleScan* scan = nullptr;
    std::vector<Vehicle> vehicles;           // in the scan's order
    int total = 0;
};

const GameRows& RowsOf(const std::shared_ptr<const game::GameVehicleScan>& scan) {
    static GameRows s_rows;
    static std::shared_ptr<const game::GameVehicleScan> s_keep; // keeps the scan alive while its pointers are in s_rows
    if (s_rows.scan == scan.get()) return s_rows;
    s_rows = {};
    s_keep = scan;
    s_rows.scan = scan.get();
    if (!scan) return s_rows;
    for (const game::ModTruck& t : scan->vehicles) {
        GameRows::Vehicle v;
        v.truck = &t;
        v.rows = game::DistinctConfigs(t);
        game::ModTruck shown = t; // only the rows shown, so their labels tell cabins and chassis apart without the file names
        shown.configs.clear();
        for (const std::size_t i : v.rows) shown.configs.push_back(t.configs[i]);
        v.labels = game::ConfigLabels(shown, t.car || t.bus ? t.brand + " " + t.model : t.model);
        s_rows.total += static_cast<int>(v.rows.size());
        s_rows.vehicles.push_back(std::move(v));
    }
    return s_rows;
}

// Whether the game itself has a vehicle with this model id (its archives' scan, the hand-made table when the scan has none).
bool IsGameVehicle(const std::string& id) {
    const std::shared_ptr<const game::GameVehicleScan> scan = GameVehicles();
    if (scan && !scan->Empty())
        return std::any_of(scan->vehicles.begin(), scan->vehicles.end(), [&](const game::ModTruck& t) { return t.id == id; });
    return std::any_of(TruckCatalog().begin(), TruckCatalog().end(), [&](const TruckEntry& e) { return id == std::string("vehicle.") + e.id; });
}

// One vehicle of the game: a node with a row per cabin and chassis, switched to like the base list's rows.
void DrawGameVehicle(const GameRows::Vehicle& v, const std::string& current) {
    const game::ModTruck& t = *v.truck;
    const std::string name = t.car || t.bus ? t.brand + " " + t.model : t.model;
    ImGui::SetNextItemOpen(current == t.id, ImGuiCond_Appearing);
    const std::string node = name + "###" + t.id;
    const bool open = ImGui::TreeNode(node.c_str());
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(Tr("%s\n%zu configurações prontas no jogo, %zu linhas aqui (a primeira de cada cabine e chassi).",
                             "%s\n%zu ready configurations in the game, %zu rows here (the first of each cabin and chassis)."),
                          t.id.c_str(), t.configs.size(), v.rows.size());
    if (!open) return;
    const bool sameModel = current == t.id;
    for (std::size_t k = 0; k < v.rows.size(); ++k) {
        const game::ModTruckConfig& c = t.configs[v.rows[k]];
        const std::string label = v.labels[k] + "##" + c.path;
        const bool chosen = g_lastConfig == c.path;
        if (!c.loadable) ImGui::BeginDisabled();
        if (sameModel && !chosen) ImGui::PushStyleColor(ImGuiCol_Text, pal::kAuto);
        if (ImGui::Selectable(label.c_str(), chosen) && c.loadable) {
            if (t.car) SwitchCar(c.path.c_str());
            else SwitchTruck(c.path.c_str());
        }
        if (sameModel && !chosen) ImGui::PopStyleColor();
        if (!c.loadable) ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            std::string tip = c.path + "\n" + t.id;
            if (t.car)
                tip += std::string("\n") + Tr("Carro: carregado por 'cheat load_car'. Nunca foi testado no jogo.",
                                              "Car: loaded by 'cheat load_car'. Never tried in the game.");
            if (!c.loadable) tip += std::string("\n") + Tr("Não carrega pelo console: ", "The console cannot load it: ") + c.why;
            ImGui::SetTooltip("%s", tip.c_str());
        }
    }
    ImGui::TreePop();
}

// The game's vehicles as groups: a header per truck brand (a node per model inside it) and one for the cars. `cars` selects which.
void DrawGameGroups(const GameRows& rows, const std::string& current) {
    std::string currentBrand;
    bool currentCar = false, currentBus = false;
    for (const GameRows::Vehicle& v : rows.vehicles)
        if (v.truck->id == current) {
            currentBrand = v.truck->brand;
            currentCar = v.truck->car;
            currentBus = v.truck->bus;
        }
    // trucks, by brand
    const std::string* brand = nullptr;
    bool brandOpen = false;
    for (const GameRows::Vehicle& v : rows.vehicles) {
        if (v.truck->car || v.truck->bus) continue;
        if (!brand || *brand != v.truck->brand) {
            brand = &v.truck->brand;
            ImGui::SetNextItemOpen(!currentCar && !currentBus && *brand == currentBrand, ImGuiCond_Appearing);
            brandOpen = ImGui::CollapsingHeader((*brand + "###brand." + *brand).c_str());
        }
        if (brandOpen) DrawGameVehicle(v, current);
    }
    // the buses (Euro Truck Simulator 2's: MAN Lion's Coach, Scania Touring, Volvo 9700), switched to as trucks are (cheat load_truck)
    const bool anyBus = std::any_of(rows.vehicles.begin(), rows.vehicles.end(), [](const GameRows::Vehicle& v) { return v.truck->bus; });
    if (anyBus) {
        ImGui::SetNextItemOpen(currentBus, ImGuiCond_Appearing);
        if (ImGui::CollapsingHeader(Tr("Ônibus###rr.buses", "Buses###rr.buses")))
            for (const GameRows::Vehicle& v : rows.vehicles)
                if (v.truck->bus) DrawGameVehicle(v, current);
    }
    // the cars (American Truck Simulator's Road Trip: Ford)
    const bool anyCar = std::any_of(rows.vehicles.begin(), rows.vehicles.end(), [](const GameRows::Vehicle& v) { return v.truck->car; });
    if (!anyCar) return;
    ImGui::SetNextItemOpen(currentCar, ImGuiCond_Appearing);
    if (!ImGui::CollapsingHeader(Tr("Carros###rr.cars", "Cars###rr.cars"))) return;
    for (const GameRows::Vehicle& v : rows.vehicles)
        if (v.truck->car) DrawGameVehicle(v, current);
}

// The "Mod" group after the game's brands: the trucks of the mods mounted for this profile (mod_catalog.cpp). The header, the
// state of the search and the Refresh button stay usable outside the test profile; the rows follow the base list (`allowed`).
void DrawModGroup(const game::ModCatalog* cat, const std::string& current, bool allowed) {
    static std::uint64_t s_openedFor = 0; // the scan the group was opened for (the current truck is a mod's); scan ids start at 1
    bool mine = false;
    if (cat)
        for (const game::ModEntry& m : cat->mods)
            for (const game::ModTruck& t : m.scan.trucks) mine = mine || t.id == current;
    if (cat && mine && s_openedFor != cat->scanId) {
        ImGui::SetNextItemOpen(true);
        s_openedFor = cat->scanId;
    }
    char header[64];
    std::snprintf(header, sizeof(header), Tr("Mod (%d)###rr.mods", "Mod (%d)###rr.mods"), cat ? cat->Rows() : 0);
    if (!ImGui::CollapsingHeader(header)) return;

    // the state of the search, and the button that does it again
    ImGui::PushStyleColor(ImGuiCol_Text, pal::kText3);
    WrappedText(Tr("Só os mods ativos neste perfil são procurados: o jogo não carrega os outros.",
                   "Only the mods active in this profile are searched: the game cannot load the others."));
    int withTrucks = 0;
    if (cat)
        for (const game::ModEntry& m : cat->mods) withTrucks += m.scan.trucks.empty() ? 0 : 1;
    if (ModTrucksFaulted())
        WrappedText(Tr("A busca parou por uma falha nesta sessão do jogo (veja o RealisticRainPlugin.log).",
                       "The search stopped on a fault for this game session (see RealisticRainPlugin.log)."));
    else if (!cat)
        WrappedText(Tr("Procurando os caminhões dos mods deste perfil...", "Looking for the trucks of this profile's mods..."));
    else if (!cat->note.empty())
        Wrapped(Tr("Não deu para ler: %s", "Could not read: %s"), cat->note.c_str());
    else
        switch (game::WhyNoMods(cat->log)) {
        case game::NoMods::NoProfile:
            WrappedText(Tr("O log do jogo ainda não mostra um perfil carregado.", "The game's log shows no profile loaded yet."));
            break;
        case game::NoMods::None:
            Wrapped(Tr("Nenhum mod ativo no perfil %s.", "No active mod in the profile %s."), cat->log.profile.c_str());
            break;
        case game::NoMods::MountsMissing:
            Wrapped(Tr("O log diz que o perfil %s tem %d mods ativos, mas não mostra quais foram montados: não dá para saber.",
                       "The log says the profile %s has %d active mods, but does not show which were mounted: cannot tell."),
                    cat->log.profile.c_str(), cat->log.declaredActive);
            break;
        case game::NoMods::Unknown:
            Wrapped(Tr("Não dá para saber os mods do perfil %s: o log não traz a linha '[mods] Active' nem a do pacote de mods "
                       "(o jogo ainda pode estar carregando).",
                       "Cannot tell the mods of the profile %s: the log has neither the '[mods] Active' line nor the mod pool line "
                       "(the game may still be loading)."),
                    cat->log.profile.c_str());
            break;
        case game::NoMods::HasMods:
            Wrapped(Tr("Perfil %s: %d mods ativos, %d com caminhão (lidos em %.0f ms).", "Profile %s: %d active mods, %d with a truck (read in %.0f ms)."),
                    cat->log.profile.c_str(), static_cast<int>(cat->mods.size()), withTrucks, cat->scanMs);
            break;
        }
    ImGui::PopStyleColor();
    const bool busy = ModTrucksBusy();
    if (busy) ImGui::BeginDisabled();
    if (ImGui::Button(Tr("Atualizar###rr.mods.refresh", "Refresh###rr.mods.refresh"))) RefreshModTrucks();
    if (busy) ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", Tr("Lê de novo o log do jogo e os arquivos dos mods ativos. A lista também se atualiza sozinha quando um perfil é "
                                   "carregado de novo (outro conjunto de mods).",
                                   "Reads the game's log and the active mods' files again. The list also updates by itself when a profile is "
                                   "loaded again (another set of mods)."));
    if (!cat) return;

    if (!allowed) ImGui::BeginDisabled();
    DrawModRows(*cat, current);
    if (!allowed) ImGui::EndDisabled();
}

// The glass tests: where the glass is - the trucks to switch between, the glass debug views, a report.
void DrawGlassTab(const RRHostApi* h, float full) {
    const char* truck = h->truckId();
    const bool allowed = SwitchAllowed();
    ImGui::PushStyleColor(ImGuiCol_Text, pal::kText2);
    Wrapped(Tr("Caminhão atual: %s", "Current truck: %s"), truck && *truck ? truck : "-");
    const std::string& line = LastCheatLine();
    if (!line.empty()) Wrapped(Tr("Jogo: %s", "Game: %s"), line.c_str());
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_Text, allowed ? pal::kText2 : pal::kFault);
    if (h->multiplayer())
        WrappedText(Tr("Indisponível no multiplayer (TruckersMP): nenhum comando é enviado ao jogo.",
                                    "Not available in multiplayer (TruckersMP): no command is sent to the game."));
    else if (!allowed)
        Wrapped(Tr("A troca de caminhão só funciona no perfil de teste %s (perfil atual: %s): o jogo grava no save o "
                              "caminhão trocado.",
                              "Switching trucks only works in the test profile %s (current profile: %s): the game saves the "
                              "switched truck."),
                           kTestProfile, ProfileName().empty() ? "?" : ProfileName().c_str());
    else
        WrappedText(Tr("Antes de sair do jogo, volte ao caminhão do save: o jogo grava o caminhão em uso.",
                                    "Before quitting the game, go back to the save's truck: the game saves the truck in use."));
    ImGui::PopStyleColor();
    // the game's 'cheat' command runs only while g_developer is above 0 (global config.cfg); the file is a hint, the running game may differ
    if (allowed && DeveloperFromConfig() == std::optional<bool>(false)) {
        ImGui::PushStyleColor(ImGuiCol_Text, pal::kFault);
        WrappedText(Tr("O config.cfg do jogo diz g_developer 0: o comando 'cheat' (a troca de veículo) não faz nada enquanto ele for 0. "
                       "Nada é mudado aqui; ajuste na configuração do jogo se quiser trocar.",
                       "The game's config.cfg says g_developer 0: the 'cheat' command (the vehicle switch) does nothing while it is 0. "
                       "Nothing is changed here; set it in the game's configuration to switch."));
        ImGui::PopStyleColor();
    }

    const float half = (full - Px(6)) * 0.5f;
    if (!g_exported || !allowed) ImGui::BeginDisabled();
    if (ImGui::Button(Tr("Voltar ao caminhão do save", "Back to the save's truck"), ImVec2(half, Px(30)))) RestoreSaveTruck();
    if (!g_exported || !allowed) ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", Tr("Carrega o caminhão que você dirigia antes da primeira troca (exportado nessa hora).",
                                   "Loads the truck you drove before the first switch (exported at that moment)."));
    ImGui::SameLine();
    ReportButton(h, half);

    ViewButtons(h, full, kGlassViews, static_cast<int>(std::size(kGlassViews)));

    // The plugin without the engine's memory, for a drive (RROverride kRROverrideEngineMemory): the vehicle starts over, its
    // windshield on the pane the game's raindrop draws place, its windows measured, its wipers by the draws' lanes - what a game
    // version the reader does not know gets. Works in any profile (nothing is sent to the game); lasts for the session.
    {
        RRRainState st{};
        if (h->rainState && h->rainState(&st)) {
            bool noMemory = st.overrideEngineMemory >= 0.0f && st.overrideEngineMemory < 0.5f;
            ImGui::Spacing();
            if (ImGui::Checkbox(Tr("Sem ler a memória do jogo (como em outra versão)", "Without the game's memory (as in another version)"), &noMemory))
                h->setOverride(kRROverrideEngineMemory, noMemory ? 0.0 : -1.0);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", Tr("Teste: o plugin deixa de ler os vidros e as palhetas na memória do jogo e o veículo recomeça desse jeito\n"
                                           "(para-brisa pelo painel do desenho de gotas do jogo, janelas medidas, limpadores pelas faixas do jogo).\n"
                                           "O modo fica escrito no alto da tela. Vale até desmarcar ou fechar o jogo.",
                                           "Test: the plugin stops reading the glass and the blades from the game's memory and the vehicle starts over\n"
                                           "that way (windshield by the pane of the game's raindrop draws, windows measured, wipers by the game's lanes).\n"
                                           "The mode is written at the top of the screen. Lasts until unticked or the game quits."));
            static const char* const kSourcePt[] = {"medido no próprio vidro, aos poucos", "painel lido da memória do jogo", "painel do desenho de gotas do jogo"};
            static const char* const kSourceEn[] = {"measured on its glass, view by view", "the pane read from the game's memory", "the pane of the game's raindrop draws"};
            const int src = st.windshieldSource >= 0 && st.windshieldSource <= 2 ? st.windshieldSource : 0;
            ImGui::PushStyleColor(ImGuiCol_Text, pal::kText3);
            Wrapped(Tr("Para-brisa agora: %s.", "Windshield now: %s."), h->portuguese() ? kSourcePt[src] : kSourceEn[src]);
            ImGui::PopStyleColor();
        }
    }

    PollModTrucks();     // the mods' trucks, found off this thread
    PollGameVehicles();  // the game's own, once per session (its archives)
    const std::shared_ptr<const game::ModCatalog> mods = ModTrucks();
    const std::shared_ptr<const game::GameVehicleScan> vehicles = GameVehicles();
    // The hand-made table of Euro Truck Simulator 2's trucks stays only as the fallback when the scan found nothing there; never
    // for another game (its rows would be wrong).
    const bool useTable = vehicles && vehicles->Empty() && game::Current() != game::GameId::Ats;
    const GameRows& rows = RowsOf(vehicles);
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, pal::kText2);
    ImGui::Text(Tr("VEÍCULOS (%d)", "VEHICLES (%d)"), (useTable ? static_cast<int>(TruckCatalog().size()) : rows.total) + (mods ? mods->Rows() : 0));
    ImGui::PopStyleColor();
    if (ImGui::BeginChild("##rr.trucks.list", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
        if (!allowed) ImGui::BeginDisabled();
        const char* brand = nullptr;
        bool brandOpen = false;
        const std::string current = truck ? truck : "";
        // the state of the game's own list, and its groups
        ImGui::PushStyleColor(ImGuiCol_Text, pal::kText3);
        if (GameVehiclesFaulted())
            WrappedText(Tr("A busca nos arquivos do jogo parou por uma falha (veja o RealisticRainPlugin.log).",
                           "The search in the game's archives stopped on a fault (see RealisticRainPlugin.log)."));
        else if (!vehicles)
            WrappedText(Tr("Procurando os veículos nos arquivos do jogo...", "Looking for the vehicles in the game's archives..."));
        else if (vehicles->Empty())
            Wrapped(useTable ? Tr("Nenhum veículo achado nos arquivos do jogo: a lista abaixo é a tabela de caminhões do ETS2.%s",
                                  "No vehicle found in the game's archives: the list below is the table of ETS2's trucks.%s")
                             : Tr("Nenhum veículo achado nos arquivos do jogo.%s", "No vehicle found in the game's archives.%s"),
                    vehicles->notes.empty() ? "" : (" " + vehicles->notes[0]).c_str());
        else
            Wrapped(Tr("%s: %d caminhões e %d carros nos arquivos do jogo (%d configurações, %.0f ms).",
                       "%s: %d trucks and %d cars in the game's archives (%d configurations, %.0f ms)."),
                    game::CurrentInfo().displayName, vehicles->Trucks(), vehicles->Cars(), vehicles->Configs(), vehicles->scanMs);
        ImGui::PopStyleColor();
        if (!useTable) DrawGameGroups(rows, current);
        for (const TruckEntry& tr : TruckCatalog()) {
            if (!useTable) break;
            const std::string id(tr.id);
            if (!brand || std::strcmp(brand, tr.brand) != 0) {
                brand = tr.brand;
                const bool mine = current.rfind("vehicle." + id.substr(0, id.find('.')), 0) == 0;
                ImGui::SetNextItemOpen(mine, ImGuiCond_Appearing);
                brandOpen = ImGui::CollapsingHeader(brand);
            }
            if (!brandOpen) continue;
            char label[160];
            std::snprintf(label, sizeof(label), "%s  \xC2\xB7  %s##%s", tr.model, tr.cabin, tr.config);
            const bool chosen = g_lastConfig == tr.config;
            const bool sameModel = current == "vehicle." + id;
            if (sameModel && !chosen) ImGui::PushStyleColor(ImGuiCol_Text, pal::kAuto);
            if (ImGui::Selectable(label, chosen)) SwitchTruck(tr.config);
            if (sameModel && !chosen) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr.config);
        }
        if (!allowed) ImGui::EndDisabled();
        DrawModGroup(mods.get(), current, allowed); // its header and Refresh button are not greyed with the rows
    }
    ImGui::EndChild();
}

// One input of the rain tests: the game's value (checkbox on) or the test's, set by a slider or one of the presets.
// `scale`: the slider's unit per override unit (100 for a share shown in %).
void OverrideRow(const RRHostApi* h, int which, const char* gameLabel, float current, float overrideValue, float lo, float hi, float scale,
                 const char* fmt, const float* presets, const char* const* presetLabels, int presetCount, float full) {
    ImGui::PushID(which);
    bool useGame = overrideValue < 0.0f;
    if (ImGui::Checkbox(gameLabel, &useGame)) h->setOverride(which, useGame ? -1.0 : static_cast<double>(current));
    if (!useGame) {
        float v = overrideValue * scale;
        ImGui::SetNextItemWidth(full);
        if (ImGui::SliderFloat("##v", &v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp)) h->setOverride(which, v / scale);
    }
    const float w = (full - Px(6) * static_cast<float>(presetCount - 1)) / static_cast<float>(presetCount);
    for (int i = 0; i < presetCount; ++i) {
        if (i > 0) ImGui::SameLine();
        const bool on = !useGame && std::abs(overrideValue - presets[i]) < 1e-3f;
        ImGui::PushID(i);
        ImGui::PushStyleColor(ImGuiCol_Button, on ? pal::kFill : pal::kControl);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? pal::kFill : pal::kHover);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? pal::kWindow : pal::kText);
        if (ImGui::Button(presetLabels[i], ImVec2(w, Px(26)))) h->setOverride(which, presets[i]);
        ImGui::PopStyleColor(3);
        ImGui::PopID();
    }
    ImGui::PopID();
}

void SectionTitle(const char* text) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, pal::kText2);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

// The rain tests: the water itself - its debug views, the rain, the speed and the cabin's damage the blades feel.
void DrawRainTab(const RRHostApi* h, float full) {
    RRRainState st{};
    const bool running = h->rainState && h->rainState(&st);
    ImGui::PushStyleColor(ImGuiCol_Text, pal::kText2);
    WrappedText(Tr("O que muda aqui vale só para esta sessão do jogo e não mexe no save: o dano da cabine é o que as "
                                "palhetas e o vidro sentem, não o do caminhão.",
                                "What changes here lasts for this game session only and leaves the save alone: the cabin damage is "
                                "what the blades and the glass feel, not the truck's."));
    ImGui::PopStyleColor();
    if (!running) {
        ImGui::PushStyleColor(ImGuiCol_Text, pal::kFault);
        WrappedText(Tr("A simulação da chuva não está rodando.", "The rain simulation is not running."));
        ImGui::PopStyleColor();
        return;
    }
    ReportButton(h, full);
    ViewButtons(h, full, kRainViews, static_cast<int>(std::size(kRainViews)));

    SectionTitle(Tr("DANO DA CABINE (PALHETAS E VIDRO)", "CABIN DAMAGE (BLADES AND GLASS)"));
    {
        char label[96];
        std::snprintf(label, sizeof(label), Tr("Dano do jogo (%.0f %%)", "The game's damage (%.0f %%)"), st.cabinWearGame * 100.0f);
        static constexpr float kWear[] = {0.0f, 0.1f, 0.25f, 0.5f, 1.0f};
        static constexpr const char* kWearLabels[] = {"0 %", "10 %", "25 %", "50 %", "100 %"};
        OverrideRow(h, kRROverrideCabinWear, label, st.cabinWearGame, st.overrideCabinWear, 0.0f, 100.0f, 100.0f, "%.0f %%", kWear, kWearLabels,
                    static_cast<int>(std::size(kWear)), full);
        ImGui::PushStyleColor(ImGuiCol_Text, pal::kText2);
        Wrapped(Tr("Palhetas: dano %.2f, desgaste das linhas %.2f, película %.1f µm (+%.1f µm na água), ponta sem "
                              "contato %.0f mm, trepidação %.2f, vidro picado %.3f",
                              "Blades: damage %.2f, line wear %.2f, film %.1f µm (+%.1f µm in water), tip off the glass %.0f mm, "
                              "chatter %.2f, pitted glass %.3f"),
                           st.bladeDamage, st.streakWear, st.filmUm, st.filmWetUm, st.tipMissMm, st.chatter, st.pits);
        ImGui::PopStyleColor();
    }

    SectionTitle(Tr("CHUVA", "RAIN"));
    {
        char label[96];
        std::snprintf(label, sizeof(label), Tr("Chuva do clima (agora %.2f, %.1f mm/h)", "The weather's rain (now %.2f, %.1f mm/h)"), st.rain,
                      st.rainMmH);
        static constexpr float kRain[] = {0.0f, 0.15f, 0.45f, 0.85f};
        static constexpr const char* kRainPt[] = {"Seco", "Garoa", "Moderada", "Forte"};
        static constexpr const char* kRainEn[] = {"Dry", "Drizzle", "Moderate", "Heavy"};
        OverrideRow(h, kRROverrideRain, label, st.rain, st.overrideRain, 0.0f, 1.0f, 1.0f, "%.2f", kRain, h->portuguese() ? kRainPt : kRainEn,
                    static_cast<int>(std::size(kRain)), full);
    }

    SectionTitle(Tr("VELOCIDADE (O AR NO VIDRO, A PALHETA QUE LEVANTA)", "SPEED (THE AIR ON THE GLASS, THE BLADES' LIFT)"));
    {
        char label[96];
        std::snprintf(label, sizeof(label), Tr("A do caminhão (%.0f km/h)", "The truck's (%.0f km/h)"), st.speedKmh);
        static constexpr float kSpeed[] = {0.0f, 50.0f, 90.0f, 120.0f};
        static constexpr const char* kSpeedLabels[] = {"0", "50", "90", "120"};
        OverrideRow(h, kRROverrideSpeedKmh, label, st.speedKmh, st.overrideSpeedKmh, 0.0f, 150.0f, 1.0f, "%.0f km/h", kSpeed, kSpeedLabels,
                    static_cast<int>(std::size(kSpeed)), full);
    }

    SectionTitle(Tr("VEÍCULO NA CONTRAMÃO", "VEHICLE THE OTHER WAY"));
    {
        // A test's vehicle: sent 120 m ahead at the speed chosen, on the side chosen, 3.7 m across (the next lane).
        static float speed = 80.0f;
        static int side = -1;
        ImGui::PushStyleColor(ImGuiCol_Text, pal::kText2);
        Wrapped(Tr("Pista com %.2f mm de água; o que a profundidade mostra: %d objetos seguidos, %d na contramão; %d passagens.",
                   "Road with %.2f mm of water; what the depth shows: %d objects followed, %d the other way; %d passes."),
                st.roadWaterMm, st.trafficTracks, st.trafficOncoming, st.trafficPasses);
        if (st.lastPass[0])
            Wrapped(Tr("Última: %s, há %.0f s; água no para-brisa agora %.0f µm/s.", "Last: %s, %.0f s ago; water on the windshield now %.0f µm/s."),
                    st.lastPass, st.lastPassAgo, st.sheetFlux);
        ImGui::PopStyleColor();
        ImGui::SetNextItemWidth(full);
        ImGui::SliderFloat("##rr.oncoming.speed", &speed, 30.0f, 130.0f, Tr("a %.0f km/h", "at %.0f km/h"), ImGuiSliderFlags_AlwaysClamp);
        const float half = (full - Px(6)) * 0.5f;
        const char* sides[2] = {Tr("Pela esquerda", "On the left"), Tr("Pela direita", "On the right")};
        for (int k = 0; k < 2; ++k) {
            if (k) ImGui::SameLine();
            const bool on = (k == 0) == (side < 0);
            ImGui::PushStyleColor(ImGuiCol_Button, on ? pal::kFill : pal::kControl);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? pal::kFill : pal::kHover);
            ImGui::PushStyleColor(ImGuiCol_Text, on ? pal::kWindow : pal::kText);
            if (ImGui::Button(sides[k], ImVec2(half, Px(26)))) side = k == 0 ? -1 : 1;
            ImGui::PopStyleColor(3);
        }
        static constexpr const char* kKindsPt[] = {"Carro", "Van", "Ônibus", "Caminhão"};
        static constexpr const char* kKindsEn[] = {"Car", "Van", "Bus", "Truck"};
        const float q = (full - Px(18)) * 0.25f;
        for (int k = 0; k < 4; ++k) {
            if (k) ImGui::SameLine();
            ImGui::PushID(k);
            if (ImGui::Button(h->portuguese() ? kKindsPt[k] : kKindsEn[k], ImVec2(q, Px(30))) && h->testVehicle)
                h->testVehicle(k, speed, 120.0, 3.7 * side);
            ImGui::PopID();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", Tr("Manda um veículo de teste 120 m à frente, na faixa ao lado: a água que ele joga no vidro ao passar "
                                       "depende do tipo, das duas velocidades e da água na pista (chuva).",
                                       "Sends a test vehicle 120 m ahead in the next lane: the water it throws on the glass as it passes "
                                       "depends on its kind, both speeds and the water on the road (rain)."));
    }

    SectionTitle(Tr("LIMPADOR", "WIPERS"));
    ImGui::PushStyleColor(ImGuiCol_Text, pal::kText2);
    Wrapped(Tr("Estado: %s. Ligue e mude a velocidade pelo jogo: as palhetas do jogo é que limpam.",
                          "State: %s. Switch them and their speed in the game: the game's blades are the ones that wipe."),
                       st.wipers);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    if (ImGui::Button(Tr("Tudo como no jogo", "Everything as in the game"), ImVec2(full, Px(30)))) {
        h->setOverride(kRROverrideCabinWear, -1.0);
        h->setOverride(kRROverrideRain, -1.0);
        h->setOverride(kRROverrideSpeedKmh, -1.0);
    }
}

} // namespace

void SelectTestTab(int tab) { g_selectTab = tab; }

namespace {

// 'cheat load_truck' for a truck's configuration, 'cheat load_car' for a car's (both names are in the game's executable).
bool SwitchVehicle(const char* config, bool car) {
    const RRHostApi* h = Host();
    if (!h || !config || !*config || !SwitchAllowed()) return false;
    h->runOnGameThread(&EnableCheatTask, nullptr); // runs before the console commands below
    if (!g_exported) {
        h->queueConsole("cheat export_truck"); // what the player drove, for 'Back to the save's truck'
        g_exported = true;
    }
    h->queueConsole(std::format("cheat {} {} -k", car ? "load_car" : "load_truck", config).c_str());
    g_lastConfig = config;
    g_cheatAt = 0;
    LogInfo("{} test: switching to {}", car ? "Car" : "Truck", config);
    return true;
}

} // namespace

bool SwitchTruck(const char* config) { return SwitchVehicle(config, false); }
bool SwitchCar(const char* config) { return SwitchVehicle(config, true); }

bool RestoreSaveTruck() {
    const RRHostApi* h = Host();
    if (!h || !g_exported || !SwitchAllowed()) return false;
    h->runOnGameThread(&EnableCheatTask, nullptr);
    h->queueConsole("cheat load_truck /home/exported_truck.sii -k");
    g_lastConfig.clear();
    g_cheatAt = 0;
    LogInfo("Truck test: back to the truck exported before the first switch");
    return true;
}

void DrawTruckWindow(bool* open) {
    const RRHostApi* h = Host();
    if (!h || !h->imguiContext) {
        if (open) *open = false;
        return;
    }
    // The plugin's ImGui: its context and allocator (this DLL has its own copy of Dear ImGui's code).
    ImGui::SetAllocatorFunctions(reinterpret_cast<ImGuiMemAllocFunc>(h->imguiAlloc), reinterpret_cast<ImGuiMemFreeFunc>(h->imguiFree),
                                 h->imguiAllocUser);
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(h->imguiContext));

    const ImGuiIO& io = ImGui::GetIO();
    const float height = std::max(Px(320), std::min(Px(760), io.DisplaySize.y - Px(kPanelH) - Px(40)));
    ImGui::SetNextWindowPos(Px(16, 16), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(Px(420), height), ImGuiCond_FirstUseEver);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, pal::kWindow);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, Px(14, 12));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, Px(6, 6));
    h->pushUiFont(14.0f);
    const bool visible = ImGui::Begin(Tr("Testes###rr_trucks", "Tests###rr_trucks"), open, ImGuiWindowFlags_NoSavedSettings);
    // The tabs in the panel's colours: the chosen one filled, as the panel's chosen segments.
    ImGui::PushStyleColor(ImGuiCol_Tab, pal::kControl);
    ImGui::PushStyleColor(ImGuiCol_TabHovered, pal::kHover);
    ImGui::PushStyleColor(ImGuiCol_TabSelected, pal::kFill);
    ImGui::PushStyleColor(ImGuiCol_TabSelectedOverline, pal::kAuto);
    ImGui::PushStyleColor(ImGuiCol_TabDimmed, pal::kControl);
    ImGui::PushStyleColor(ImGuiCol_TabDimmedSelected, pal::kFill);
    ImGui::PushStyleColor(ImGuiCol_TabDimmedSelectedOverline, pal::kAuto);
    if (visible && ImGui::BeginTabBar("##rr.tests.tabs")) {
        // Two kinds of test, apart: where the glass is (trucks, calibration) and what the water does on it.
        const int select = std::exchange(g_selectTab, -1);
        ImGui::PushStyleColor(ImGuiCol_Text, g_shownTab == 0 ? pal::kWindow : pal::kText);
        const bool glass = ImGui::BeginTabItem(Tr("Vidro###glass", "Glass###glass"), nullptr, select == 0 ? ImGuiTabItemFlags_SetSelected : 0);
        ImGui::PopStyleColor();
        if (glass) {
            g_shownTab = 0;
            DrawGlassTab(h, ImGui::GetContentRegionAvail().x);
            ImGui::EndTabItem();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, g_shownTab == 1 ? pal::kWindow : pal::kText);
        const bool rainTab = ImGui::BeginTabItem(Tr("Chuva###rain", "Rain###rain"), nullptr, select == 1 ? ImGuiTabItemFlags_SetSelected : 0);
        ImGui::PopStyleColor();
        if (rainTab) {
            g_shownTab = 1;
            if (ImGui::BeginChild("##rr.rain.tab", ImVec2(0, 0))) DrawRainTab(h, ImGui::GetContentRegionAvail().x);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::PopStyleColor(7);
    ImGui::End();
    h->popUiFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

} // namespace rr::dev
