#include "screen_ticks.hpp"
#include <android/choreographer.h>
#include <android/looper.h>
#include <pthread.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace iosmaps::ticks {
namespace {
using Clock = std::chrono::steady_clock;
std::mutex mutex;
std::condition_variable ticked;
std::uint64_t count = 0, used = 0;   // under mutex
ALooper* looper = nullptr;           // under mutex; its thread lives as long as the app
AChoreographer* screen = nullptr;    // that thread only
std::atomic<std::int64_t> wantedUntil{0};
std::atomic<bool> posted{false};

std::int64_t now() { return Clock::now().time_since_epoch().count(); }
void post();
void tick(std::int64_t, void*) {
    posted = false;
    { std::lock_guard<std::mutex> l(mutex); ++count; }
    ticked.notify_one();
    post();
}
// Asks for the next refresh only while pictures are drawn: a still map wakes nothing.
void post() { if (now() < wantedUntil && !posted.exchange(true)) AChoreographer_postFrameCallback64(screen, tick, nullptr); }
void run() {
    pthread_setname_np(pthread_self(), "core-ticks");
    ALooper* mine = ALooper_prepare(0);
    screen = AChoreographer_getInstance();
    if (!mine || !screen) return;   // wait() then goes on after 25 ms
    { std::lock_guard<std::mutex> l(mutex); looper = mine; }
    for (;;) { post(); ALooper_pollOnce(-1, nullptr, nullptr, nullptr); }
}
}

void wait() {
    static Clock::time_point last{};
    static const bool started = [] { std::thread(run).detach(); return true; }();
    (void)started;
    const auto at = Clock::now();
    wantedUntil = (at + std::chrono::milliseconds(100)).time_since_epoch().count();
    std::unique_lock<std::mutex> l(mutex);
    if (looper && !posted) ALooper_wake(looper);
    if (at - last < std::chrono::milliseconds(50)) ticked.wait_for(l, std::chrono::milliseconds(25), [] { return count != used; });
    used = count;
    last = Clock::now();
}
}
