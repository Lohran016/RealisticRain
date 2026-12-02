#include "graphics/vr_eyes.h"

#include <string>
#include <cstdlib>
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace rr::vr {
namespace {

// The start of OpenVR's IVRSystem, as openvr.h declares it (the same order in IVRSystem_012 to _022): only what is read here.
struct HmdMatrix34 {
    float m[3][4];
};
struct HmdMatrix44 {
    float m[4][4];
};
class IVRSystemStart {
public:
    virtual void GetRecommendedRenderTargetSize(std::uint32_t* width, std::uint32_t* height) = 0;
    virtual HmdMatrix44 GetProjectionMatrix(int eye, float nearZ, float farZ) = 0;
    virtual void GetProjectionRaw(int eye, float* left, float* right, float* top, float* bottom) = 0;
    virtual bool ComputeDistortion(int eye, float u, float v, void* coordinates) = 0;
    virtual HmdMatrix34 GetEyeToHeadTransform(int eye) = 0;
};
using GetGenericInterfaceFn = void*(__cdecl*)(const char* version, int* error);

bool Finite(double v) { return v == v && v > -1e6 && v < 1e6; }

} // namespace

bool QueryOpenVrEyes(Eyes& out) {
    const HMODULE module = GetModuleHandleW(L"openvr_api.dll");
    if (!module) return false;
    const auto getInterface = reinterpret_cast<GetGenericInterfaceFn>(GetProcAddress(module, "VR_GetGenericInterface"));
    if (!getInterface) return false;
    static const char* const kVersions[] = {"IVRSystem_022", "IVRSystem_021", "IVRSystem_020", "IVRSystem_019"};
    for (const char* version : kVersions) {
        int error = 0;
        auto* system = static_cast<IVRSystemStart*>(getInterface(version, &error));
        if (!system || error != 0) continue;
        Eyes e;
        for (int k = 0; k < 2; ++k) {
            Eye& eye = k == 0 ? e.left : e.right;
            const HmdMatrix34 m = system->GetEyeToHeadTransform(k); // (0 Eye_Left, 1 Eye_Right)
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j) eye.toHead[i][j] = static_cast<double>(m.m[i][j]);
            float l = 0, r = 0, t = 0, b = 0;
            system->GetProjectionRaw(k, &l, &r, &t, &b);
            // (OpenVR: top is the tangent upward with y down, so up is -top; bottom the tangent downward, down is -bottom here)
            eye.tanLeft = l;
            eye.tanRight = r;
            eye.tanUp = -t;
            eye.tanDown = -b;
        }
        bool sane = true;
        for (const Eye* eye : {&e.left, &e.right}) {
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j) sane = sane && Finite(eye->toHead[i][j]);
            sane = sane && eye->tanLeft < eye->tanRight && eye->tanDown < eye->tanUp && Finite(eye->tanLeft) && Finite(eye->tanRight);
        }
        if (!sane) continue;
        e.valid = true;
        e.source = version;
        out = e;
        return true;
    }
    return false;
}

void RelativeEye(const Eye& main, const Eye& other, double turn[3][3], double position[3]) {
    // v_head = R_e v_eye + t_e. The other eye's axes in the main eye's: R_main^T R_other (columns); a direction in the main eye's axes
    // into the other's: (R_main^T R_other)^T = R_other^T R_main. Its position in the main eye's axes: R_main^T (t_other - t_main).
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double s = 0.0;
            for (int k = 0; k < 3; ++k) s += other.toHead[k][i] * main.toHead[k][j];
            turn[i][j] = s;
        }
    const double d[3] = {other.toHead[0][3] - main.toHead[0][3], other.toHead[1][3] - main.toHead[1][3], other.toHead[2][3] - main.toHead[2][3]};
    for (int i = 0; i < 3; ++i) position[i] = main.toHead[0][i] * d[0] + main.toHead[1][i] * d[1] + main.toHead[2][i] * d[2];
}

// ---- the headset's pose (HookOpenVrPoses)
namespace {

struct TrackedDevicePose {
    HmdMatrix34 deviceToAbsolute;
    float velocity[3];
    float angularVelocity[3];
    int trackingResult;
    bool poseIsValid;
    bool deviceIsConnected;
};
static_assert(sizeof(TrackedDevicePose) == 80, "OpenVR's TrackedDevicePose_t");
using WaitGetPosesFn = int (*)(void* self, TrackedDevicePose* render, std::uint32_t renderCount, TrackedDevicePose* game, std::uint32_t gameCount);
constexpr int kWaitGetPosesIndex = 2; // IVRCompositor: SetTrackingSpace, GetTrackingSpace, WaitGetPoses, ... (_020 to _029)

std::mutex g_poseMutex;
std::mutex g_hookMutex; // (the hook set and taken off)
std::atomic<int> g_inFlight{0}; // calls inside WaitGetPosesHook (the original blocks there until the headset's next frame)
void** g_table = nullptr;
WaitGetPosesFn g_original = nullptr;
HeadPose g_pose;
double g_offset[6] = {};

// yaw about y, then pitch about x, then roll about z (the head's own axes)
void OffsetRotation(const double o[6], double out[3][3]) {
    const double k = 3.14159265358979 / 180.0;
    const double cy = std::cos(o[0] * k), sy = std::sin(o[0] * k), cp = std::cos(o[1] * k), sp = std::sin(o[1] * k), cr = std::cos(o[2] * k), sr = std::sin(o[2] * k);
    const double ry[3][3] = {{cy, 0, sy}, {0, 1, 0}, {-sy, 0, cy}};
    const double rx[3][3] = {{1, 0, 0}, {0, cp, -sp}, {0, sp, cp}};
    const double rz[3][3] = {{cr, -sr, 0}, {sr, cr, 0}, {0, 0, 1}};
    double a[3][3] = {};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int m = 0; m < 3; ++m) a[i][j] += ry[i][m] * rx[m][j];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            out[i][j] = 0.0;
            for (int m = 0; m < 3; ++m) out[i][j] += a[i][m] * rz[m][j];
        }
}

void ApplyOffset(TrackedDevicePose* poses, std::uint32_t count, const double o[6]) {
    if (!poses || count == 0) return;
    HmdMatrix34& m = poses[0].deviceToAbsolute;
    double r[3][3];
    OffsetRotation(o, r);
    double n[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) n[i][j] = m.m[i][0] * r[0][j] + m.m[i][1] * r[1][j] + m.m[i][2] * r[2][j];
    for (int i = 0; i < 3; ++i) {
        m.m[i][3] += static_cast<float>(m.m[i][0] * o[3] + m.m[i][1] * o[4] + m.m[i][2] * o[5]);
        for (int j = 0; j < 3; ++j) m.m[i][j] = static_cast<float>(n[i][j]);
    }
}

int WaitGetPosesHook(void* self, TrackedDevicePose* render, std::uint32_t renderCount, TrackedDevicePose* game, std::uint32_t gameCount) {
    struct InFlight {
        InFlight() { g_inFlight.fetch_add(1); }
        ~InFlight() { g_inFlight.fetch_sub(1); }
    } inFlight;
    const int result = g_original ? g_original(self, render, renderCount, game, gameCount) : 1;
    double o[6];
    {
        std::lock_guard lock(g_poseMutex);
        for (int i = 0; i < 6; ++i) o[i] = g_offset[i];
    }
    const bool offset = o[0] != 0.0 || o[1] != 0.0 || o[2] != 0.0 || o[3] != 0.0 || o[4] != 0.0 || o[5] != 0.0;
    if (offset) {
        ApplyOffset(render, renderCount, o);
        ApplyOffset(game, gameCount, o);
    }
    // (the render poses, predicted for the frame's display; the game poses when it asks for those only)
    const TrackedDevicePose* hmd = render && renderCount > 0 ? &render[0] : game && gameCount > 0 ? &game[0] : nullptr;
    if (hmd && hmd->poseIsValid) {
        std::lock_guard lock(g_poseMutex);
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) g_pose.rot[i][j] = hmd->deviceToAbsolute.m[i][j];
            g_pose.pos[i] = hmd->deviceToAbsolute.m[i][3];
        }
        g_pose.valid = true;
        ++g_pose.count;
    }
    return result;
}

} // namespace

bool HookOpenVrPoses() {
    std::lock_guard lock(g_hookMutex);
    if (g_table) return true;
    // (tests only: RealisticRainNoVrPoseHook.flag beside the plugin leaves the compositor alone - does the hook change how the game is
    // paced? 2026-11-13; a file, as the game is started by Steam and no variable of the test's reaches it)
    {
        HMODULE self = nullptr;
        wchar_t path[MAX_PATH] = {};
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&HookOpenVrPoses), &self) &&
            GetModuleFileNameW(self, path, MAX_PATH) > 0) {
            std::wstring flag(path);
            flag = flag.substr(0, flag.find_last_of(L"\\/") + 1) + L"RealisticRainNoVrPoseHook.flag";
            if (GetFileAttributesW(flag.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
        }
    }
    const HMODULE module = GetModuleHandleW(L"openvr_api.dll");
    if (!module) return false;
    const auto getInterface = reinterpret_cast<GetGenericInterfaceFn>(GetProcAddress(module, "VR_GetGenericInterface"));
    if (!getInterface) return false;
    for (int v = 29; v >= 20; --v) {
        char name[32];
        std::snprintf(name, sizeof(name), "IVRCompositor_0%d", v);
        int error = 0;
        void* compositor = getInterface(name, &error);
        if (!compositor || error != 0) continue;
        void** table = *static_cast<void***>(compositor);
        DWORD old = 0;
        if (!VirtualProtect(&table[kWaitGetPosesIndex], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
        g_original = reinterpret_cast<WaitGetPosesFn>(table[kWaitGetPosesIndex]);
        table[kWaitGetPosesIndex] = reinterpret_cast<void*>(&WaitGetPosesHook);
        VirtualProtect(&table[kWaitGetPosesIndex], sizeof(void*), old, &old);
        g_table = table;
        return true;
    }
    return false;
}

void UnhookOpenVrPoses() {
    std::lock_guard lock(g_hookMutex);
    if (!g_table || !g_original) return;
    DWORD old = 0;
    if (VirtualProtect(&g_table[kWaitGetPosesIndex], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
        g_table[kWaitGetPosesIndex] = reinterpret_cast<void*>(g_original);
        VirtualProtect(&g_table[kWaitGetPosesIndex], sizeof(void*), old, &old);
    }
    g_table = nullptr;
    // A call already inside the hook waits in the original for the headset's next frame and comes back through this DLL: let it out
    // before the plugin goes (at most 0.5 s; a frame is 11-14 ms).
    for (int i = 0; i < 50 && g_inFlight.load() > 0; ++i) Sleep(10);
}

HeadPose LastHeadPose() {
    std::lock_guard lock(g_poseMutex);
    return g_pose;
}

void SetPoseOffset(const double offset[6]) {
    std::lock_guard lock(g_poseMutex);
    for (int i = 0; i < 6; ++i) g_offset[i] = offset[i];
}

} // namespace rr::vr
