#include "utils/worker.h"

#include "utils/log.h"
#include "utils/seh.h"

namespace rr {

bool BackgroundWorker::TryRun(std::function<void()> job) {
    std::lock_guard lock(mutex_);
    if (stop_ || faulted_ || running_ || job_) return false;
    if (!thread_.joinable()) thread_ = std::thread([this] { Loop(); });
    job_ = std::move(job);
    wake_.notify_one();
    return true;
}

bool BackgroundWorker::Busy() const {
    std::lock_guard lock(mutex_);
    return running_ || static_cast<bool>(job_);
}

bool BackgroundWorker::Faulted() const {
    std::lock_guard lock(mutex_);
    return faulted_;
}

void BackgroundWorker::WaitIdle() {
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [this] { return !running_ && !job_; });
}

void BackgroundWorker::Stop() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
        job_ = nullptr;
    }
    wake_.notify_one();
    idle_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void BackgroundWorker::Loop() {
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || static_cast<bool>(job_); });
            if (stop_) return;
            job = std::move(job_);
            job_ = nullptr;
            running_ = true;
        }
        unsigned long code = 0;
        const bool clean = GuardedInvoke([&] { job(); }, &code);
        {
            std::lock_guard lock(mutex_);
            running_ = false;
            if (!clean) faulted_ = true;
        }
        idle_.notify_all();
        if (!clean) {
            LogError("Exception {:#010x} in the {} worker; it stops for this session", code, name_);
            return;
        }
    }
}

} // namespace rr
