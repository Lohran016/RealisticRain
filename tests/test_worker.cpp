#include "test_framework.h"

#include "utils/worker.h"

#include <atomic>
#include <chrono>
#include <thread>

using namespace rr;

RR_TEST(Worker_RunsOneJobAtATime) {
    BackgroundWorker w("test");
    std::atomic<bool> release{false};
    std::atomic<int> done{0};
    RR_CHECK(!w.Busy());
    RR_CHECK(w.TryRun([&] {
        while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        done.fetch_add(1);
    }));
    RR_CHECK(w.Busy());
    RR_CHECK(!w.TryRun([&] { done.fetch_add(10); })); // busy: dropped
    release.store(true);
    w.WaitIdle();
    RR_CHECK(!w.Busy());
    RR_CHECK_EQ(done.load(), 1);
    RR_CHECK(w.TryRun([&] { done.fetch_add(1); }));
    w.WaitIdle();
    RR_CHECK_EQ(done.load(), 2);
}

// What the job wrote is seen by the caller once the worker is idle (the handoff the wiper measurement relies on).
RR_TEST(Worker_ResultsVisibleWhenIdle) {
    BackgroundWorker w("test");
    std::vector<int> data;
    for (int round = 0; round < 50; ++round) {
        RR_CHECK(w.TryRun([&data, round] { data.push_back(round); }));
        while (w.Busy()) std::this_thread::yield();
        RR_CHECK_EQ(data.back(), round);
    }
    RR_CHECK_EQ(data.size(), size_t{50});
}

// A fault inside a job (an access violation) stops the worker; the caller goes on and is never left waiting.
RR_TEST(Worker_FaultStopsTheWorker) {
    BackgroundWorker w("test");
    RR_CHECK(w.TryRun([] {
        volatile int* nowhere = nullptr;
        *nowhere = 1;
    }));
    w.WaitIdle();
    RR_CHECK(w.Faulted());
    RR_CHECK(!w.Busy());
    RR_CHECK(!w.TryRun([] {}));
    w.Stop();
    RR_CHECK(!w.TryRun([] {}));
}

RR_TEST(Worker_StopWithoutJobs) {
    BackgroundWorker w("test");
    w.Stop(); // never started: nothing to join
    RR_CHECK(!w.TryRun([] {}));
}
