#pragma once
// The air conditioning's blower, heard: the fan and its air (src/audio/air_voice.h makes the samples: no sound file), played in
// stereo through the default audio device on its own thread. It is meant to sit under the engine and not call attention to itself.
//
// The device is opened the first time the blower runs and closed after a few seconds of silence. The level is applied to the
// samples: no volume call of the system is ever made (on Windows that would move the whole game's volume).

#include <atomic>
#include <chrono>
#include <thread>

namespace rr {

class AirSound {
public:
    AirSound() = default;
    ~AirSound(); // stops the thread and closes the device; quick, the DLL can be unloaded right after
    AirSound(const AirSound&) = delete;
    AirSound& operator=(const AirSound&) = delete;

    // Once per frame. blowerLevel 0..1 (how hard the blower runs now: the fan's speed, so its pitch too), volume 0..1 (the
    // setting; at 1 its RMS is about -25 dBFS), audible false while the game is paused or in the background. Any audio failure
    // is logged once and ignored.
    void Update(float blowerLevel, float volume, bool audible);

private:
    void Run();

    std::thread thread_;
    std::atomic<float> level_{0.0f};  // the blower's speed the worker's voice follows
    std::atomic<float> volume_{0.0f}; // the setting, 0 while not audible
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false}; // set by Update before the thread starts, cleared by the thread as its last act
    std::atomic<bool> failed_{false};  // the device could not be used: no new attempt for a while
    std::atomic<long long> retryAtTicks_{0}; // steady_clock ticks before which Update does not try again
    std::atomic<bool> failureLogged_{false};
};

} // namespace rr
