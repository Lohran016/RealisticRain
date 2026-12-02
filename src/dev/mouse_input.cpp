// Mouse input given to the game's DirectInput reads while it has the input (the plugin's input hooks call these, see
// hooks::MouseInjector): motion (head pitch for roof windows), the wheel, and a button held (the middle one zooms the
// interior camera). For the test scripts (harness: look, mouse_wheel, mouse_button). Moved here from the player's plugin on
// 2026-11-04.

#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>

#include <dinput.h>

#include <atomic>
#include <cstring>

#include "dev/dev_host.h"

namespace rr::dev {
namespace {

std::atomic<long> g_x{0}, g_y{0}, g_z{0}; // counts not yet given to the game
// At most this much a read and axis, as a real mouse moves (40); while the harness aims the head (look_to) a fast flick's
// worth (400): a 68 deg turn then takes two reads instead of twenty.
std::atomic<long> g_perRead{40};
// Button holds: until when, and what the buffered reads have still to be told (0 nothing, 1 the press, 2 the release).
std::atomic<unsigned long long> g_holdUntil[3] = {};
std::atomic<int> g_holdEvents[3] = {};

long Take(std::atomic<long>& pending) {
    long v = pending.load(std::memory_order_relaxed);
    for (;;) {
        if (v == 0) return 0;
        const long limit = g_perRead.load(std::memory_order_relaxed);
        const long take = v > limit ? limit : (v < -limit ? -limit : v);
        if (pending.compare_exchange_weak(v, v - take, std::memory_order_relaxed)) return take;
    }
}

} // namespace

void InjectMotion(long dx, long dy) {
    g_x.fetch_add(dx, std::memory_order_relaxed);
    g_y.fetch_add(dy, std::memory_order_relaxed);
}
void InjectWheel(long counts) { g_z.fetch_add(counts, std::memory_order_relaxed); }
void SetMotionPerRead(long counts) { g_perRead.store(counts > 0 ? counts : 40, std::memory_order_relaxed); }
bool MotionPending() { return g_x.load(std::memory_order_relaxed) != 0 || g_y.load(std::memory_order_relaxed) != 0; }
void InjectButton(int button, unsigned ms) {
    if (button < 0 || button > 2) return;
    g_holdUntil[button].store(GetTickCount64() + ms, std::memory_order_relaxed);
    g_holdEvents[button].store(1, std::memory_order_relaxed);
}

bool MouseActive() {
    if (g_x.load(std::memory_order_relaxed) || g_y.load(std::memory_order_relaxed) || g_z.load(std::memory_order_relaxed)) return true;
    for (const auto& ev : g_holdEvents)
        if (ev.load(std::memory_order_relaxed)) return true;
    const unsigned long long now = GetTickCount64();
    for (const auto& until : g_holdUntil)
        if (until.load(std::memory_order_relaxed) > now) return true;
    return false;
}

void MouseState(void* state, unsigned size) {
    if (!state || (size != sizeof(DIMOUSESTATE) && size != sizeof(DIMOUSESTATE2))) return;
    auto* m = static_cast<DIMOUSESTATE*>(state);
    m->lX += Take(g_x);
    m->lY += Take(g_y);
    m->lZ += Take(g_z);
    const unsigned long long now = GetTickCount64();
    for (int b = 0; b < 3; ++b)
        if (g_holdUntil[b].load(std::memory_order_relaxed) > now) m->rgbButtons[b] = 0x80;
}

unsigned MouseData(void* records, unsigned recordSize, unsigned count, unsigned capacity) {
    if (!records || recordSize < sizeof(DIDEVICEOBJECTDATA)) return count;
    auto append = [&](DWORD ofs, DWORD value) {
        auto* e = reinterpret_cast<DIDEVICEOBJECTDATA*>(static_cast<BYTE*>(records) + static_cast<size_t>(count) * recordSize);
        std::memset(e, 0, recordSize);
        e->dwOfs = ofs;
        e->dwData = value;
        e->dwTimeStamp = GetTickCount();
        ++count;
    };
    for (int axis = 0; axis < 3 && count < capacity; ++axis) {
        const long v = Take(axis == 0 ? g_x : (axis == 1 ? g_y : g_z));
        if (v) append(axis == 0 ? DIMOFS_X : (axis == 1 ? DIMOFS_Y : DIMOFS_Z), static_cast<DWORD>(v));
    }
    const unsigned long long now = GetTickCount64();
    for (int b = 0; b < 3 && count < capacity; ++b) {
        int ev = g_holdEvents[b].load(std::memory_order_relaxed);
        if (ev == 0 || (ev == 2 && g_holdUntil[b].load(std::memory_order_relaxed) > now)) continue;
        if (!g_holdEvents[b].compare_exchange_strong(ev, ev == 1 ? 2 : 0, std::memory_order_relaxed)) continue;
        append(DIMOFS_BUTTON0 + b, ev == 1 ? 0x80u : 0x00u);
    }
    return count;
}

} // namespace rr::dev
