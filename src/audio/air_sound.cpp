#include "audio/air_sound.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "audio/air_voice.h"
#include "utils/log.h"

namespace rr {
namespace {

constexpr int kBufferFrames = 1920;  // 40 ms
constexpr int kBufferCount = 4;      // 160 ms queued: far shorter than the fan's own spin-up
constexpr double kIdleSeconds = 4.0; // silence before the device is closed
constexpr float kAudibleLevel = 0.0005f;

long long NowTicks() { return std::chrono::steady_clock::now().time_since_epoch().count(); }
long long AfterSeconds(int s) { return (std::chrono::steady_clock::now() + std::chrono::seconds(s)).time_since_epoch().count(); }

} // namespace

AirSound::~AirSound() {
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
}

void AirSound::Update(float blowerLevel, float volume, bool audible) {
    const float level = std::isfinite(blowerLevel) ? std::clamp(blowerLevel, 0.0f, 1.0f) : 0.0f;
    const float vol = audible && std::isfinite(volume) ? std::clamp(volume, 0.0f, 1.0f) : 0.0f;
    level_.store(level, std::memory_order_relaxed);
    volume_.store(vol, std::memory_order_relaxed);
    if (level <= kAudibleLevel || vol <= kAudibleLevel || running_.load()) return;
    // The thread ended on its own (silence, or no device): collect it before starting another. A failure holds off the next
    // attempt for a while, so a machine with no audio device is not asked every frame.
    if (failed_.load() && NowTicks() < retryAtTicks_.load()) return;
    if (thread_.joinable()) thread_.join();
    failed_.store(false);
    stop_.store(false);
    running_.store(true);
    try {
        thread_ = std::thread([this] { Run(); });
    } catch (...) {
        running_.store(false);
        failed_.store(true);
        retryAtTicks_.store(AfterSeconds(30));
        if (!failureLogged_.exchange(true)) LogWarn("Air conditioning sound: the audio thread could not be started; no sound");
    }
}

void AirSound::Run() {
    HWAVEOUT device = nullptr;
    std::array<WAVEHDR, kBufferCount> headers{};
    std::array<std::vector<std::int16_t>, kBufferCount> data;
    int prepared = 0;
    bool ok = false;
    try {
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = AirVoice::kRate;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = static_cast<WORD>(fmt.nChannels * fmt.wBitsPerSample / 8);
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        // CALLBACK_NULL: this thread looks at the buffers itself, so no driver thread ever calls back into the DLL.
        const MMRESULT r = waveOutOpen(&device, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL);
        if (r != MMSYSERR_NOERROR) {
            device = nullptr;
            if (!failureLogged_.exchange(true))
                LogWarn("Air conditioning sound: no audio device could be opened (waveOutOpen {}); no sound", static_cast<unsigned>(r));
        } else {
            ok = true;
            LogDebug("Air conditioning sound: audio device opened");
            for (int i = 0; i < kBufferCount; ++i) {
                data[i].assign(static_cast<size_t>(kBufferFrames) * 2, 0);
                headers[i].lpData = reinterpret_cast<LPSTR>(data[i].data());
                headers[i].dwBufferLength = static_cast<DWORD>(data[i].size() * sizeof(std::int16_t));
                if (waveOutPrepareHeader(device, &headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                    ok = false;
                    break;
                }
                ++prepared;
            }
            if (!ok && !failureLogged_.exchange(true)) LogWarn("Air conditioning sound: the audio buffers could not be prepared; no sound");
        }
        if (ok) {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            AirVoice voice;
            long long silentFrames = 0;
            while (!stop_.load()) {
                for (int i = 0; i < kBufferCount && !stop_.load(); ++i) {
                    if (headers[i].dwFlags & WHDR_INQUEUE) continue;
                    const float level = level_.load(std::memory_order_relaxed), volume = volume_.load(std::memory_order_relaxed);
                    voice.Fill(data[i].data(), kBufferFrames, level, volume);
                    // Only a settled silence counts: while the fan still runs down the sound is not over.
                    if ((level <= kAudibleLevel || volume <= kAudibleLevel) && voice.Silent()) silentFrames += kBufferFrames;
                    else silentFrames = 0;
                    if (waveOutWrite(device, &headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                        ok = false;
                        if (!failureLogged_.exchange(true)) LogWarn("Air conditioning sound: writing to the audio device failed; the device is closed");
                        stop_.store(true);
                        break;
                    }
                }
                if (silentFrames >= static_cast<long long>(kIdleSeconds * AirVoice::kRate)) break; // closed; Update reopens it when needed
                Sleep(10);
            }
        }
    } catch (...) {
        ok = false;
    }
    if (device) {
        waveOutReset(device); // gives every queued buffer back
        for (int i = 0; i < prepared; ++i) waveOutUnprepareHeader(device, &headers[i], sizeof(WAVEHDR));
        waveOutClose(device);
        LogDebug("Air conditioning sound: audio device closed");
    }
    if (!ok) {
        failed_.store(true);
        retryAtTicks_.store(AfterSeconds(30));
    }
    running_.store(false);
}

} // namespace rr
