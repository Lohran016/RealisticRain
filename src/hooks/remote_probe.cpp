#include "hooks/remote_probe.h"

#include <d3d11.h>
#include <dxgi1_4.h>
#include <windows.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "utils/log.h"

using Microsoft::WRL::ComPtr;

namespace rr::hooks {
namespace {

std::wstring SystemPath(const wchar_t* name) {
    wchar_t dir[MAX_PATH] = {};
    GetSystemDirectoryW(dir, MAX_PATH);
    return std::wstring(dir) + L"\\" + name;
}

// A module's image size from its PE header (0 when it is not one).
std::uint32_t ImageSize(HMODULE module) {
    if (!module) return 0;
    const auto* base = reinterpret_cast<const std::uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    return nt->OptionalHeader.SizeOfImage;
}

std::uint32_t RvaIn(HMODULE module, const void* address) {
    const auto base = reinterpret_cast<std::uintptr_t>(module), at = reinterpret_cast<std::uintptr_t>(address);
    const std::uint32_t size = ImageSize(module);
    return (module && at > base && at - base < size) ? static_cast<std::uint32_t>(at - base) : 0u;
}

// The ProductName of a file's version resource ("OptiScaler"), empty when it has none.
std::wstring ProductName(const std::wstring& path) {
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!size) return {};
    std::vector<std::uint8_t> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    struct Translation {
        WORD language, codePage;
    }* tr = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&tr), &len) || !tr || len < sizeof(Translation)) return {};
    wchar_t key[96];
    swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\ProductName", tr->language, tr->codePage);
    wchar_t* value = nullptr;
    if (!VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&value), &len) || !value || !len) return {};
    return value;
}

std::wstring SelfPath() {
    HMODULE self = nullptr;
    wchar_t path[MAX_PATH * 2] = {};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&SelfPath), &self) ||
        !GetModuleFileNameW(self, path, static_cast<DWORD>(std::size(path))))
        return {};
    return path;
}

bool g_probed = false, g_probeOk = false;
RemoteOffsets g_offsets;
std::string g_why;

} // namespace

std::wstring DeviceSensitiveLayer() {
    const std::wstring self = SelfPath();
    if (!self.empty()) {
        const std::wstring flag = self.substr(0, self.find_last_of(L"\\/") + 1) + L"RealisticRainRemoteProbe.flag";
        if (GetFileAttributesW(flag.c_str()) != INVALID_FILE_ATTRIBUTES) return flag;
    }
    // The names OptiScaler is installed under (its setup offers these), told by its version resource, never from System32.
    static const wchar_t* const kNames[] = {L"winmm.dll", L"dxgi.dll", L"version.dll", L"dbghelp.dll", L"d3d12.dll",
                                            L"wininet.dll", L"winhttp.dll", L"OptiScaler.asi", L"OptiScaler.dll"};
    wchar_t sysDir[MAX_PATH] = {};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    const size_t sysLen = wcslen(sysDir);
    for (const wchar_t* name : kNames) {
        HMODULE m = GetModuleHandleW(name);
        if (!m) continue;
        wchar_t path[MAX_PATH * 2] = {};
        if (!GetModuleFileNameW(m, path, static_cast<DWORD>(std::size(path)))) continue;
        if (_wcsnicmp(path, sysDir, sysLen) == 0) continue;
        const std::wstring product = ProductName(path);
        if (_wcsicmp(product.c_str(), L"OptiScaler") == 0) return path;
    }
    return {};
}

bool RemoteProbe(RemoteOffsets& out, std::string& why) {
    if (g_probed) {
        out = g_offsets;
        why = g_why;
        return g_probeOk;
    }
    g_probed = true;
    const auto t0 = std::chrono::steady_clock::now();
    auto fail = [&](std::string reason) {
        g_why = std::move(reason);
        why = g_why;
        return false;
    };
    const std::wstring self = SelfPath();
    if (self.empty()) return fail("this DLL's path is unknown");
    wchar_t tmp[MAX_PATH] = {};
    if (!GetTempPathW(MAX_PATH, tmp)) return fail("no temp folder");
    const std::wstring file = std::wstring(tmp) + L"RealisticRainProbe_" + std::to_wstring(GetCurrentProcessId()) + L".txt";
    DeleteFileW(file.c_str());
    const std::wstring exe = SystemPath(L"rundll32.exe");
    std::wstring cmd = L"\"" + exe + L"\" \"" + self + L"\",RRProbeOffsets " + file;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return fail("rundll32 did not start (" + std::to_string(GetLastError()) + ")");
    const DWORD waited = WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    if (waited != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (waited != WAIT_OBJECT_0) return fail("rundll32 took more than 10 s");

    std::ifstream in(file);
    std::string key;
    unsigned long long value = 0;
    RemoteOffsets r;
    unsigned long long dxgiSize = 0, d3d11Size = 0;
    bool header = false;
    std::string line;
    while (std::getline(in, line)) {
        char name[32] = {};
        if (line == "RRPROBE 1") header = true;
        else if (sscanf_s(line.c_str(), "%31[a-z0-9]=%llx", name, static_cast<unsigned>(sizeof(name)), &value) == 2) {
            key = name;
            if (key == "present") r.present = static_cast<std::uint32_t>(value);
            else if (key == "resize") r.resize = static_cast<std::uint32_t>(value);
            else if (key == "present1") r.present1 = static_cast<std::uint32_t>(value);
            else if (key == "resize1") r.resize1 = static_cast<std::uint32_t>(value);
            else if (key == "cps") r.createPixelShader = static_cast<std::uint32_t>(value);
            else if (key == "scvt") r.swapChainVtable = static_cast<std::uint32_t>(value);
            else if (key == "dxgisize") dxgiSize = value;
            else if (key == "d3d11size") d3d11Size = value;
        }
    }
    in.close();
    DeleteFileW(file.c_str());
    if (!header || !r.present || !r.resize) return fail("no answer from rundll32 (exit code " + std::to_string(code) + ")");
    // The same files here: the system modules' image sizes must match the ones the other process saw.
    const std::uint32_t hereDxgi = ImageSize(LoadLibraryW(SystemPath(L"dxgi.dll").c_str()));
    const std::uint32_t hereD3d11 = ImageSize(LoadLibraryW(SystemPath(L"d3d11.dll").c_str()));
    if (hereDxgi != dxgiSize || (r.createPixelShader && hereD3d11 != d3d11Size))
        return fail("the system modules differ from the other process's (dxgi " + std::to_string(hereDxgi) + " vs " + std::to_string(dxgiSize) + ")");
    g_offsets = r;
    g_probeOk = true;
    out = r;
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    LogInfo("Remote probe: the DXGI/D3D11 functions found in another process in {:.0f} ms (Present at dxgi+{:#x}, ResizeBuffers +{:#x}, "
            "CreatePixelShader at d3d11+{:#x}): no temporary device made in the game",
            ms, r.present, r.resize, r.createPixelShader);
    return true;
}

const RemoteOffsets* RemoteProbeResult() { return g_probeOk ? &g_offsets : nullptr; }

void* SystemFunctionAt(const wchar_t* name, std::uint32_t rva) {
    if (!rva) return nullptr;
    HMODULE m = GetModuleHandleW(SystemPath(name).c_str());
    if (!m) m = LoadLibraryW(SystemPath(name).c_str());
    if (!m || rva >= ImageSize(m)) return nullptr;
    void* at = reinterpret_cast<std::uint8_t*>(m) + rva;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(at, &mbi, sizeof(mbi))) return nullptr;
    const DWORD exec = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (mbi.Protect & exec) ? at : nullptr;
}

} // namespace rr::hooks

// Run by rundll32 in a process of its own (rr::hooks::RemoteProbe): the temporary device and swap chain made here, each
// function's place inside its system module written to the file named on the command line. Nothing of the game is touched.
extern "C" void CALLBACK RRProbeOffsetsW(HWND, HINSTANCE, LPWSTR cmdLine, int) {
    using namespace rr::hooks;
    std::wstring file = cmdLine ? cmdLine : L"";
    while (!file.empty() && (file.back() == L' ' || file.back() == L'"')) file.pop_back();
    while (!file.empty() && (file.front() == L' ' || file.front() == L'"')) file.erase(file.begin());
    if (file.empty()) return;
    HMODULE dxgi = LoadLibraryW(SystemPath(L"dxgi.dll").c_str());
    HMODULE d3d11 = LoadLibraryW(SystemPath(L"d3d11.dll").c_str());
    if (!dxgi || !d3d11) return;
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    using CreateDeviceFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
                                            D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    auto createFactory = reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    auto createDevice = reinterpret_cast<CreateDeviceFn>(GetProcAddress(d3d11, "D3D11CreateDevice"));
    if (!createFactory || !createDevice) return;
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(createFactory(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(factory.GetAddressOf())))) return;
    ComPtr<IDXGIAdapter> warp;
    factory->EnumWarpAdapter(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(warp.GetAddressOf()));
    ComPtr<ID3D11Device> dev;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    const HRESULT hrDev = warp ? createDevice(warp.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &dev, nullptr, nullptr)
                               : createDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &dev, nullptr, nullptr);
    if (FAILED(hrDev) || !dev) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RealisticRainProbeWindow";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"RealisticRain probe", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return;
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Width = 64;
    desc.BufferDesc.Height = 64;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain> sc;
    if (SUCCEEDED(factory->CreateSwapChain(dev.Get(), &desc, &sc)) && sc) {
        auto vt = [](void* o, int i) { return (*static_cast<void***>(o))[i]; };
        ComPtr<IDXGISwapChain1> sc1;
        ComPtr<IDXGISwapChain3> sc3;
        sc.As(&sc1);
        sc.As(&sc3);
        FILE* f = nullptr;
        if (_wfopen_s(&f, file.c_str(), L"w") == 0 && f) {
            std::fprintf(f, "RRPROBE 1\n");
            std::fprintf(f, "present=%x\n", RvaIn(dxgi, vt(sc.Get(), 8)));
            std::fprintf(f, "resize=%x\n", RvaIn(dxgi, vt(sc.Get(), 13)));
            if (sc1) std::fprintf(f, "present1=%x\n", RvaIn(dxgi, vt(sc1.Get(), 22)));
            if (sc3) std::fprintf(f, "resize1=%x\n", RvaIn(dxgi, vt(sc3.Get(), 39)));
            std::fprintf(f, "cps=%x\n", RvaIn(d3d11, vt(dev.Get(), 15)));
            // (the table itself, when every interface of the object uses the one table: the slots 8, 13, 22 and 39 are in it)
            void* table = *reinterpret_cast<void**>(sc.Get());
            if ((!sc1 || *reinterpret_cast<void**>(sc1.Get()) == table) && (!sc3 || *reinterpret_cast<void**>(sc3.Get()) == table))
                std::fprintf(f, "scvt=%x\n", RvaIn(dxgi, table));
            std::fprintf(f, "dxgisize=%x\n", ImageSize(dxgi));
            std::fprintf(f, "d3d11size=%x\n", ImageSize(d3d11));
            std::fclose(f);
        }
    }
    sc.Reset();
    dev.Reset();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
