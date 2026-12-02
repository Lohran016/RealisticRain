#pragma once
// One background thread for CPU work the render thread must never wait for (the wiper arms' measurement: a RANSAC over a
// few thousand points takes up to 11 ms on a fast CPU, a visible hitch every few frames on a slow one). A job is taken only
// while the thread is idle: work offered while it is busy is dropped, and the caller offers fresher work later.
//
// What a job works on belongs to the job while the worker is busy: the caller touches it only once Busy() is false (or after
// WaitIdle), so no lock is held across a job - a fault inside one (structured exception, no destructors run) cannot leave
// a lock taken. A fault is logged and stops the worker for the session instead of ending the game; the data the job was
// working on is then not to be trusted (Faulted).

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace rr {

class BackgroundWorker {
public:
    explicit BackgroundWorker(const char* name) : name_(name) {}
    ~BackgroundWorker() { Stop(); }
    BackgroundWorker(const BackgroundWorker&) = delete;
    BackgroundWorker& operator=(const BackgroundWorker&) = delete;

    // Hands `job` to the thread (started on first use) when it is idle; false (the job dropped) while one is queued or
    // running, after a fault, or after Stop.
    bool TryRun(std::function<void()> job);
    // A job is queued or running.
    bool Busy() const;
    // A job faulted: the worker takes no more.
    bool Faulted() const;
    // Waits until no job is queued or running (at most one job's time).
    void WaitIdle();
    // Waits for the job in progress and ends the thread. Never from the worker itself, nor under the loader lock.
    void Stop();

private:
    void Loop();
    const char* name_;
    mutable std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::function<void()> job_;
    bool running_ = false, stop_ = false, faulted_ = false;
    std::thread thread_;
};

} // namespace rr
