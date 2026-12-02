// panel_preview: renders the plugin's real Alt+R panel offline to PNG files.
//
// Runs the same code the game shows - ui::Overlay (ImGui context, style, fonts, DX11 + Win32 backends) and
// ui::DrawPanel - on a real D3D11 device with a hidden window, over a background screenshot, and writes one PNG per
// panel page, per screen size and per background (the screenshot as is, "day", and darkened, "night"), plus the
// debug statistics HUD and vectors overlay drawn while the panel is closed. The plugin is Plugin::Instance() with a
// default (or given) configuration and plausible, fixed statistics and telemetry; the game is not involved.
//
//   panel_preview [--out <dir>] [--bg <image>] [--size WxH]... [--dpi <scale>|auto] [--page <id|number|hud>]...
//                 [--variant day|night]... [--hover x,y] [--frames n] [--frame-ms ms] [--config <cfg>]
//                 [--fov <the game camera's vertical FOV, deg>]
//                 [--set Section.Key=value]... [--lang <pt-BR|en|ru|zh|ja|es|pl|de|tr|ko|it|chooser>] [--rain <intensity>] [--list]
//
// --size and --page and --variant repeat; without them: 1920x1080 and 2560x1440, every page plus the HUD, day and night.
// --dpi: the overlay's DPI scale; "auto" (default) is what the overlay computes for a window on this machine's monitor.
// --hover: mouse position (pixels of the output image) for hover and tooltip states; the panel's cursor is drawn there.
// --tab: the sub-tab of the graphics page to show (0 rain, 1 quality, 2 windows).
// --click: with --hover, a left click there on the second frame (menus, popups).
// --lang: the panel's language ([General] Language); "chooser" leaves it empty, which shows the first-opening language
// chooser ("chooser:<language>" with that language highlighted).
// --stats: prints, per image, the time the overlay took to initialise (fonts included) and the size of the font atlas.
// --rain: the live rain intensity the panel shows (default 0.40, moderate rain); 1 shows a storm.
// --frames / --frame-ms: ImGui frames per image and the real time between them (layout, animations and tooltip delays
// settle in real time: ImGui's Win32 backend measures it).
// Output names: <W>x<H>_<variant>_<NN>_<page id>[_dpi<scale>][_hover].png, and <W>x<H>_<variant>_hud[...].png.

#include <d3d11.h>
#include <dxgi.h>
#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

#include <imgui.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "config/config.h"
#include "core/plugin.h"
#include "graphics/screenshot.h"
#include "simulation/rain_model.h"
#include "ui/overlay.h"
#include "ui/panel.h"
#include "utils/log.h"

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace rr {

// Declared a friend in core/plugin.h: the panel reads the plugin's statistics and telemetry, which only the render
// loop writes in the game.
struct PluginPreviewAccess {
    static RuntimeStats& Stats(Plugin& p) { return p.stats_; }
    static game::TelemetrySnapshot& Telemetry(Plugin& p) { return p.lastTelemetry_; }
    // Where the plugin's files live: whatever the panel saves goes here, never into the game's folder.
    static void SetDirectory(Plugin& p, const fs::path& dir) {
        p.dir_ = dir;
        p.cfgPath_ = dir / L"RealisticRainPlugin.cfg";
    }
};

} // namespace rr

using namespace rr;

namespace {

struct Size {
    UINT w = 0, h = 0;
};

struct Options {
    fs::path out;
    fs::path bg; // an in-game screenshot shows the panel best; without one, a plain gradient
    fs::path config;
    fs::path schedule; // --schedule: a RealisticRainSchedule.cfg for the SCHEDULE page
    std::vector<Size> sizes;
    std::vector<std::string> pages, variants, sets;
    std::string lang; // empty: pt-BR (or the config's)
    float dpi = 0.0f; // 0 = auto
    bool hover = false;
    float hoverX = 0, hoverY = 0;
    bool click = false;
    int frames = 12;
    int gfxTab = 0; // --tab: sub-tab of the graphics page (0 rain, 1 quality, 2 windows)
    int frameMs = 40;
    double rain = 0.40;
    double fov = 59.84; // the game camera's vertical FOV (deg): 59.84 at the game's default settings (menu 75)
    bool list = false;
    bool stats = false;
};

std::string Narrow(const wchar_t* w) {
    std::string s;
    for (; *w; ++w) s.push_back(static_cast<char>(*w < 128 ? *w : '?'));
    return s;
}

bool ParseArgs(int argc, wchar_t** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        auto next = [&](const wchar_t*& v) {
            if (i + 1 >= argc) return false;
            v = argv[++i];
            return true;
        };
        const wchar_t* v = nullptr;
        if (a == L"--list") o.list = true;
        else if (a == L"--stats") o.stats = true;
        else if (a == L"--out") { if (!next(v)) return false; o.out = v; }
        else if (a == L"--bg") { if (!next(v)) return false; o.bg = v; }
        else if (a == L"--config") { if (!next(v)) return false; o.config = v; }
        else if (a == L"--schedule") { if (!next(v)) return false; o.schedule = v; }
        else if (a == L"--size") {
            if (!next(v)) return false;
            Size s;
            if (swscanf_s(v, L"%ux%u", &s.w, &s.h) != 2 || s.w < 320 || s.h < 240 || s.w > 8192 || s.h > 8192) return false;
            o.sizes.push_back(s);
        } else if (a == L"--dpi") {
            if (!next(v)) return false;
            if (std::wstring(v) == L"auto") o.dpi = 0.0f;
            else if (swscanf_s(v, L"%f", &o.dpi) != 1 || o.dpi < 0.5f || o.dpi > 4.0f) return false;
        } else if (a == L"--page") { if (!next(v)) return false; o.pages.push_back(Narrow(v)); }
        else if (a == L"--variant") {
            if (!next(v)) return false;
            const std::string s = Narrow(v);
            if (s != "day" && s != "night") return false;
            o.variants.push_back(s);
        } else if (a == L"--hover") {
            if (!next(v)) return false;
            if (swscanf_s(v, L"%f,%f", &o.hoverX, &o.hoverY) != 2) return false;
            o.hover = true;
        } else if (a == L"--tab") {
            if (!next(v)) return false;
            o.gfxTab = _wtoi(v);
        } else if (a == L"--click") {
            o.click = true;
        } else if (a == L"--frames") {
            if (!next(v)) return false;
            o.frames = _wtoi(v);
            if (o.frames < 1 || o.frames > 600) return false;
        } else if (a == L"--frame-ms") {
            if (!next(v)) return false;
            o.frameMs = _wtoi(v);
            if (o.frameMs < 0 || o.frameMs > 1000) return false;
        } else if (a == L"--rain") {
            if (!next(v)) return false;
            o.rain = _wtof(v);
            if (o.rain < 0.0 || o.rain > 1.0) return false;
        } else if (a == L"--fov") {
            if (!next(v)) return false;
            o.fov = _wtof(v);
            if (o.fov < 15.0 || o.fov > 130.0) return false;
        } else if (a == L"--lang") { if (!next(v)) return false; o.lang = Narrow(v); }
        else if (a == L"--set") { if (!next(v)) return false; o.sets.push_back(Narrow(v)); }
        else return false;
    }
    if (o.out.empty()) {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        o.out = fs::path(tmp) / L"rr_panel_preview";
    }
    if (o.sizes.empty()) o.sizes = {{1920, 1080}, {2560, 1440}};
    if (o.variants.empty()) o.variants = {"day", "night"};
    return true;
}

struct Image {
    UINT width = 0, height = 0;
    std::vector<std::uint8_t> bgra;
};

// Decodes any WIC-supported image resized to width x height, as BGRA8.
bool LoadImageFile(const fs::path& file, UINT width, UINT height, Image& out) {
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) ||
        FAILED(f->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(f->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), width, height, WICBitmapInterpolationModeFant)) || FAILED(f->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;
    out.width = width;
    out.height = height;
    out.bgra.resize(static_cast<size_t>(width) * height * 4);
    return SUCCEEDED(conv->CopyPixels(nullptr, width * 4, static_cast<UINT>(out.bgra.size()), out.bgra.data()));
}

// Stand-in when the background cannot be read: an overcast sky over a dark dashboard.
Image GradientImage(UINT width, UINT height) {
    Image img{width, height, std::vector<std::uint8_t>(static_cast<size_t>(width) * height * 4)};
    for (UINT y = 0; y < height; ++y) {
        const float t = static_cast<float>(y) / static_cast<float>(height);
        const bool dash = t > 0.72f;
        const float l = dash ? 0.10f : 0.78f - 0.35f * t;
        for (UINT x = 0; x < width; ++x) {
            std::uint8_t* p = &img.bgra[(static_cast<size_t>(y) * width + x) * 4];
            p[0] = static_cast<std::uint8_t>(255.0f * std::min(1.0f, l * 1.06f));
            p[1] = static_cast<std::uint8_t>(255.0f * l);
            p[2] = static_cast<std::uint8_t>(255.0f * l * 0.96f);
            p[3] = 255;
        }
    }
    return img;
}

// Night: the same cabin, much darker and bluer (a dark cabin at night is the hardest case for contrast after daylight).
Image Darkened(const Image& day) {
    Image n = day;
    for (size_t i = 0; i < n.bgra.size(); i += 4) {
        n.bgra[i + 0] = static_cast<std::uint8_t>(n.bgra[i + 0] * 0.24f);
        n.bgra[i + 1] = static_cast<std::uint8_t>(n.bgra[i + 1] * 0.17f);
        n.bgra[i + 2] = static_cast<std::uint8_t>(n.bgra[i + 2] * 0.14f);
    }
    return n;
}

// Plausible values of a drive in moderate rain (in the style of the in-game test s42: DAF XF, game's own wipers).
void FillGameState(Plugin& p, UINT width, UINT height, double rain, double fov) {
    RuntimeStats& s = PluginPreviewAccess::Stats(p);
    const RuntimeStats::Schedule schedule = s.schedule; // (--schedule's moment, set before the jobs)
    s = RuntimeStats{};
    s.schedule = schedule;
    s.fps = 160.0;
    s.frameMs = 1000.0 / 160.0;
    s.cpuPluginMs = 0.27;
    s.projectionScanMs = 0.007;
    s.gpuSimMs = 0.55;
    s.gpuCompositeMs = 0.35;
    s.gpuTotalMs = 0.90;
    s.frames = 26050;
    s.backBufferWidth = width;
    s.backBufferHeight = height;
    s.backBufferFormat = "BGRA8";
    s.injection = "before HUD";
    s.depthInfo = std::format("{}x{} near 0.200 far 4000 reversed", width, height);
    s.gameFovDeg = fov; // the main camera's vertical FOV: 59.84 measured at the game's default settings
    s.glassInfo = "game glass d=1.01 rake=11.1 w=2.28 h=0.77 bottom=-0.54 x=+0.78; left measured 1.15x0.78 at 1.24; right mirrored 1.15x0.78 at 1.24";
    s.glassDraws = 16;
    s.interiorCamera = true;
    s.cameraSource = "game";
    s.activeDrops = 21480;
    s.dropCapacity = 131072;
    s.waterVolumeMl = 112.6;
    s.rainIntensity = rain;
    s.rainRateMmH = sim::RainRateFromIntensity(rain);
    s.coverFactor = 0.0;
    s.coverSource = "depth: open sky";
    s.rainSource = "game";
    s.wiperState = "slow - game's blades (read), arms from the game's blades";
    s.wiperTrack = "blade cover 99% of 908 texels/frame | a0 game 100% tracked 100% borrowed 0% missing 0% lost 0% still 1% angles -2..87 deg | "
                   "a1 game 100% tracked 100% | a2 game 100% tracked 100%";
    s.wiperDrive = "game";
    s.wiperArmsMeasured = true;
    s.wiperArmCount = 3;
    s.wiperArmsFromGame = true;
    s.gameBlades = "game rain seen, pane placed (2891 views, 12 left out), lane 0: 2891 samples, pivot (-0.922, -0.087) m, blade 0.223..0.725 m "
                   "from the pivot, stroke seen 90 deg | lane 1: 2967 samples, pivot (-0.295, -0.091) m | lane 2: 2760 samples, pivot (+0.319, -0.092) m";
    s.impactsPerSecond = 98400.0;

    // Truck heading north at 62 km/h (vehicle space: x right, y up, z backwards); wind 3.4 m/s from the south-west.
    const Vec3 velocity(0.0, 0.0, -17.2), wind(2.4, 0.0, -2.4);
    s.vehicleVelocity = velocity;
    s.windWorld = wind;
    s.relativeAir = wind - velocity;
    s.rainRelative = Vec3(0.0, -6.5, 0.0) + s.relativeAir;
    s.gravityGlass = Vec3(0.0, -9.628, 0.0);
    s.inertialGlass = Vec3(0.04, -0.12, 0.0);
    s.glassWidth = 2.28;
    s.glassHeight = 0.77;
    s.airGlass = Vec3(0.6, 5.4, 0.0);
    s.dropVelocityGlass = Vec3(0.012, 0.055, 0.0);
    s.wiperArms = 3;
    const double pivotX[3] = {-0.922, -0.295, 0.319}, pivotY[3] = {-0.087, -0.091, -0.092};
    for (int a = 0; a < 3; ++a) {
        s.wiperPivotX[a] = pivotX[a];
        s.wiperPivotY[a] = pivotY[a];
        s.wiperLength[a] = 0.725;
        s.wiperAngle[a] = 0.95; // mid-stroke
    }
    s.memoryReport = "console=true environment=true rainAtVehicle=true camera=true wiper=true (781 ms)";
    s.gameRainIntensity = 0.42;
    s.gameRainAtVehicle = 0.42;
    s.gameWeather = 1;
    s.gameCamera = 2; // interior
    s.gameWiperMode = 2; // slow

    game::TelemetrySnapshot& t = PluginPreviewAccess::Telemetry(p);
    t = game::TelemetrySnapshot{};
    t.sdkActive = true;
    t.paused = false;
    t.hasTruckConfig = true;
    t.telemetryFrames = 412345;
    t.speed = 17.2;
    t.linearVelocity = velocity;
    t.headOffsetPosition = Vec3(0.0, -0.08, 0.08);
    t.wipers = true;
    t.lightLowBeam = true;
    t.electricEnabled = true;
    t.engineEnabled = true;
    t.gameTimeMinutes = 2 * 1440 + 17 * 60 + 42;
    t.headPosition = Vec3(-0.7746, 1.5620, 0.2963);
    t.hasCabin = true;
    strcpy_s(t.truckBrandId, "daf");
    strcpy_s(t.truckBrand, "DAF");
    strcpy_s(t.truckId, "vehicle.daf.xf_euro6");
    strcpy_s(t.truckName, "XF");
}

HWND CreateHiddenWindow() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"rr_panel_preview";
    RegisterClassExW(&wc);
    // Never shown: ImGui's Win32 backend only needs a window; display size and mouse come from this tool.
    return CreateWindowExW(0, wc.lpszClassName, L"panel_preview", WS_POPUP, 0, 0, 1920, 1080, nullptr, nullptr, wc.hInstance, nullptr);
}

struct Target {
    ComPtr<ID3D11Texture2D> color;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11Texture2D> backgrounds[2]; // day, night
};

bool CreateTarget(ID3D11Device* dev, const Image& day, const Image& night, Target& t) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = day.width;
    d.Height = day.height;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; // the game's back buffer is BGRA8; the plugin draws the UI through a UNORM view
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &t.color)) || FAILED(dev->CreateRenderTargetView(t.color.Get(), nullptr, &t.rtv))) return false;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const Image* imgs[2] = {&day, &night};
    for (int i = 0; i < 2; ++i) {
        D3D11_SUBRESOURCE_DATA init{imgs[i]->bgra.data(), imgs[i]->width * 4, 0};
        if (FAILED(dev->CreateTexture2D(&d, &init, &t.backgrounds[i]))) return false;
    }
    return true;
}

struct Job {
    int page = -1; // -1: the closed panel's debug HUD and vectors
    std::string name;
};

bool Wanted(const Options& o, int page, const char* id) {
    if (o.pages.empty()) return true;
    for (const auto& w : o.pages) {
        if (page < 0 && w == "hud") return true;
        if (page >= 0 && (w == id || w == std::to_string(page + 1))) return true;
    }
    return false;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    Options opt;
    if (!ParseArgs(argc, argv, opt)) {
        std::fprintf(stderr,
                     "usage: panel_preview [--out dir] [--bg image] [--size WxH]... [--dpi scale|auto] [--page id|number|hud]...\n"
                     "                     [--variant day|night]... [--hover x,y] [--frames n] [--frame-ms ms] [--config cfg]\n"
                     "                     [--set Section.Key=value]... [--lang pt-BR|en|ru|zh|ja|es|pl|de|tr|ko|it|chooser] [--rain intensity] [--list]\n");
        return 2;
    }
    if (opt.list) {
        for (int i = 0; i < ui::PanelPageCount(); ++i) std::printf("%d  %s\n", i + 1, ui::PanelPageId(i));
        std::printf("hud (panel closed, debug mode: statistics HUD and vectors)\n");
        return 0;
    }
    ImGui_ImplWin32_EnableDpiAwareness(); // like a DPI-aware game: "auto" then reports the monitor's real scale
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::error_code ec;
    fs::create_directories(opt.out, ec);
    // The plugin's own files (log, a config the panel might save) go to a sandbox, never into the game's folder.
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const fs::path sandbox = fs::path(tmp) / L"rr_panel_preview_plugin";
    fs::create_directories(sandbox, ec);
    Log::Init(sandbox / L"panel_preview.log", LogLevel::Info);

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2, D3D11_SDK_VERSION, &dev,
                                 nullptr, &ctx))) {
        std::fprintf(stderr, "No D3D11 hardware device\n");
        return 1;
    }
    const HWND hwnd = CreateHiddenWindow();
    if (!hwnd) {
        std::fprintf(stderr, "CreateWindow failed\n");
        return 1;
    }

    Plugin& plugin = Plugin::Instance();
    PluginPreviewAccess::SetDirectory(plugin, sandbox);
    Config& cfg = plugin.MutableConfig();
    if (!opt.config.empty()) {
        const ConfigLoadResult r = LoadConfig(opt.config, cfg);
        if (!r.fileExisted) {
            std::fprintf(stderr, "Cannot read %ls\n", opt.config.c_str());
            return 1;
        }
        for (const auto& w : r.warnings) std::fprintf(stderr, "config: %s\n", w.c_str());
    }
    // The language chooser shows only when the language is unset: Portuguese unless --set General.Language=en (or empty, for
    // the chooser itself).
    if (cfg.language.empty()) cfg.language = "pt-BR";
    if (!opt.lang.empty()) {
        if (opt.lang.rfind("chooser", 0) == 0) { // "chooser" or "chooser:<language>"
            cfg.language = "";
            if (opt.lang.size() > 8) ui::SetChooserLang(ui::LangFromSetting(opt.lang.substr(8)));
        } else {
            cfg.language = opt.lang;
        }
    }
    if (!opt.schedule.empty()) {
        // --schedule <RealisticRainSchedule.cfg>: the SCHEDULE page with these rains, seen at Monday 17:50 of the schedule's clock.
        std::ifstream in(opt.schedule, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (text.empty()) {
            std::fprintf(stderr, "Cannot read %ls\n", opt.schedule.c_str());
            return 1;
        }
        const sim::ScheduleParse parsed = sim::ParseSchedule(text);
        for (const auto& w : parsed.warnings) std::fprintf(stderr, "schedule: %s\n", w.c_str());
        plugin.MutableSchedule() = parsed.schedule;
        RuntimeStats::Schedule& ss = PluginPreviewAccess::Stats(plugin).schedule;
        const double minutes = 17 * 60 + 50;
        const sim::ScheduleState st = sim::Evaluate(parsed.schedule, minutes);
        ss.enabled = parsed.schedule.enabled;
        ss.state = parsed.schedule.enabled ? "on" : "off";
        ss.owns = parsed.schedule.enabled;
        ss.minutes = minutes;
        ss.weekday = 0;
        ss.phase = static_cast<int>(st.phase);
        ss.intensity = st.intensity;
        ss.slot = st.slot;
    }
    for (const auto& s : opt.sets) {
        const size_t dot = s.find('.'), eq = s.find('=');
        if (dot == std::string::npos || eq == std::string::npos || eq < dot) {
            std::fprintf(stderr, "malformed --set %s\n", s.c_str());
            return 2;
        }
        const auto r = ParseConfigText(std::format("[{}]\n{}={}\n", s.substr(0, dot), s.substr(dot + 1, eq - dot - 1), s.substr(eq + 1)), cfg);
        for (const auto& w : r.warnings) std::fprintf(stderr, "--set %s: %s\n", s.c_str(), w.c_str());
    }
    const Config baseConfig = cfg;

    std::vector<Job> jobs;
    for (int i = 0; i < ui::PanelPageCount(); ++i) {
        const char* id = ui::PanelPageId(i);
        if (Wanted(opt, i, id ? id : "")) jobs.push_back({i, std::format("{:02}_{}", i + 1, id ? id : "page")});
    }
    if (Wanted(opt, -1, "")) jobs.push_back({-1, "hud"});
    if (jobs.empty()) {
        std::fprintf(stderr, "No page matches --page (see --list)\n");
        return 2;
    }
    const std::string dpiTag = opt.dpi > 0.0f ? std::format("_dpi{:.0f}", opt.dpi * 100.0f) : "";
    const float dpiUsed = opt.dpi > 0.0f ? opt.dpi : ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd);
    std::printf("panel_preview: %d page(s), DPI scale %.2f%s, %d frames x %d ms per image\n", ui::PanelPageCount(), dpiUsed,
                opt.dpi > 0.0f ? "" : " (auto)", opt.frames, opt.frameMs);

    std::vector<fs::path> written;
    int failures = 0;
    for (const Size& size : opt.sizes) {
        Image day;
        if (opt.bg.empty() || !LoadImageFile(opt.bg, size.w, size.h, day)) {
            if (!opt.bg.empty()) std::fprintf(stderr, "Cannot load background %ls; using a plain gradient\n", opt.bg.c_str());
            day = GradientImage(size.w, size.h);
        }
        const Image night = Darkened(day);
        Target target;
        if (!CreateTarget(dev.Get(), day, night, target)) {
            std::fprintf(stderr, "Creating %ux%u textures failed\n", size.w, size.h);
            return 1;
        }
        SetWindowPos(hwnd, nullptr, 0, 0, static_cast<int>(size.w), static_cast<int>(size.h), SWP_NOZORDER | SWP_NOACTIVATE);
        FillGameState(plugin, size.w, size.h, opt.rain, opt.fov);

        for (const std::string& variant : opt.variants) {
            ID3D11Texture2D* bg = target.backgrounds[variant == "night" ? 1 : 0].Get();
            for (const Job& job : jobs) {
                const bool open = job.page >= 0;
                cfg = baseConfig;
                if (!open) {
                    cfg.debugMode = true;
                    cfg.showStats = true;
                    cfg.showVectors = true;
                }
                // A fresh overlay per image: the panel as it looks when opened, independent of the previous image.
                ui::Overlay overlay;
                const auto initAt = std::chrono::steady_clock::now();
                if (!overlay.Init(hwnd, dev.Get(), ctx.Get(), opt.dpi)) {
                    std::fprintf(stderr, "Overlay initialisation failed\n");
                    return 1;
                }
                overlay.SetOpen(open);
                if (open) ui::SetPanelPage(job.page);
                ui::SetGraphicsTab(opt.gfxTab);
                for (int f = 0; f < opt.frames; ++f) {
                    ctx->CopyResource(target.color.Get(), bg);
                    if (opt.hover) ImGui::GetIO().AddMousePosEvent(opt.hoverX, opt.hoverY);
                    if (opt.hover && opt.click && (f == 1 || f == 2)) ImGui::GetIO().AddMouseButtonEvent(0, f == 1);
                    overlay.Render(target.rtv.Get(), size.w, size.h, [&] { ui::DrawPanel(plugin, open); }, true);
                    ctx->Flush();
                    if (opt.frameMs > 0 && f + 1 < opt.frames) Sleep(static_cast<DWORD>(opt.frameMs));
                }
                if (opt.stats) {
                    const double initMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - initAt).count();
                    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
                    std::string tex;
                    double mb = 0.0;
                    for (const ImTextureData* td : atlas->TexList) {
                        tex += std::format(" {}x{}", td->Width, td->Height);
                        mb += static_cast<double>(td->Width) * td->Height * td->BytesPerPixel / (1024.0 * 1024.0);
                    }
                    std::printf("stats %s: overlay init + %d frames %.0f ms, font atlas%s = %.2f MB\n", job.name.c_str(), opt.frames, initMs, tex.c_str(), mb);
                }
                const fs::path file = opt.out / std::format("{}x{}_{}_{}{}{}.png", size.w, size.h, variant, job.name, dpiTag, opt.hover ? "_hover" : "");
                if (gfx::SaveTextureAsPng(dev.Get(), ctx.Get(), target.color.Get(), file)) written.push_back(file);
                else {
                    std::fprintf(stderr, "Writing %s failed\n", file.string().c_str());
                    ++failures;
                }
                overlay.SetOpen(false);
                overlay.Shutdown();
            }
        }
    }
    cfg = baseConfig;
    for (const auto& f : written) std::printf("%s\n", f.string().c_str());
    DestroyWindow(hwnd);
    Log::Shutdown();
    CoUninitialize();
    return failures ? 1 : 0;
}
