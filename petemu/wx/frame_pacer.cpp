#include "frame_pacer.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#elif defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif

namespace {
using Clock = FramePacer::Clock;
inline void CpuRelax() {
#ifdef _WIN32
    YieldProcessor();
#elif defined(__x86_64__) || defined(__i386__)
    _mm_pause();
#else
    std::this_thread::yield();
#endif
}
}

struct FramePacer::Impl {
    std::function<void()> wake;
    std::mutex mutex;
    std::condition_variable cv;           // non-Windows sleep; Windows uses event_
    bool armed = false, stop = false;
    Clock::time_point deadline{};
    std::atomic<std::uint64_t> generation{0};   // bumped by every Arm/Disarm/Stop: aborts a sleep or spin in progress
    std::thread thread;
    bool started = false;
#ifdef _WIN32
    HANDLE event = nullptr, timer = nullptr;
    bool periodRaised = false;
    // Sleep margin: the high-resolution timer is accurate to ~0.5 ms, the 1 ms fallback is coarser.
    static constexpr std::chrono::microseconds margin{1000};
#else
    static constexpr std::chrono::microseconds margin{200};
#endif

    void Poke() {
#ifdef _WIN32
        generation.fetch_add(1, std::memory_order_release);
        if (event) SetEvent(event);
#else
        // Under the mutex: a waiter between its predicate check and blocking cannot miss the change.
        { std::lock_guard<std::mutex> lock(mutex); generation.fetch_add(1, std::memory_order_release); }
        cv.notify_all();
#endif
    }

    // Returns when `target` is reached or the generation moved on.
    void SleepUntil(Clock::time_point target, std::uint64_t gen) {
#ifdef _WIN32
        const auto left = target - Clock::now();
        if (left <= Clock::duration::zero()) return;
        LARGE_INTEGER due; due.QuadPart = -(std::chrono::duration_cast<std::chrono::nanoseconds>(left).count() / 100);
        if (due.QuadPart == 0) return;
        if (!SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) return;
        HANDLE handles[2] = { timer, event };
        for (;;) {
            if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0) return;
            // The event may be stale (set by the Arm that this sleep already reflects): keep sleeping unless something changed.
            if (generation.load(std::memory_order_acquire) != gen) { CancelWaitableTimer(timer); return; }
        }
#else
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait_until(lock, target, [&] { return stop || generation.load(std::memory_order_acquire) != gen; });
#endif
    }

    void Run() {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);   // it sleeps nearly always
#endif
        for (;;) {
            Clock::time_point d; std::uint64_t gen;
            {
                std::unique_lock<std::mutex> lock(mutex);
                if (stop) return;
                gen = generation.load(std::memory_order_acquire);
                if (!armed) {
#ifdef _WIN32
                    lock.unlock(); WaitForSingleObject(event, INFINITE); continue;   // an Arm/Stop sets the event
#else
                    cv.wait(lock, [&] { return stop || armed; }); continue;
#endif
                }
                d = deadline;
            }
            const auto target = d - margin;
            if (Clock::now() < target) SleepUntil(target, gen);
            if (generation.load(std::memory_order_acquire) != gen) continue;   // re-armed or stopped meanwhile
            while (Clock::now() < d) {                                         // never wake early
                if (generation.load(std::memory_order_acquire) != gen) break;
                CpuRelax();
            }
            if (generation.load(std::memory_order_acquire) != gen) continue;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (stop) return;
                if (!armed || deadline != d) continue;
                armed = false;
            }
            wake();
        }
    }
};

FramePacer::FramePacer() : impl_(new Impl) {}
FramePacer::~FramePacer() { Stop(); }

void FramePacer::Start(std::function<void()> wake) {
    Impl& i = *impl_;
    if (i.started) return;
    i.wake = std::move(wake);
    {
        std::lock_guard<std::mutex> lock(i.mutex);
        i.stop = false; i.armed = false;
    }
#ifdef _WIN32
    i.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);   // auto-reset
    i.timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!i.timer) {   // pre-Windows 10 1803: ordinary timer, made precise by a 1 ms system tick
        i.timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
        if (timeBeginPeriod(1) == TIMERR_NOERROR) i.periodRaised = true;
    }
    if (!i.event || !i.timer) {
        if (i.event) CloseHandle(i.event);
        if (i.timer) CloseHandle(i.timer);
        if (i.periodRaised) timeEndPeriod(1);
        i.event = i.timer = nullptr; i.periodRaised = false;
        return;   // no pacer: the wxTimer safety net keeps the emulator running
    }
#endif
    i.started = true;
    i.thread = std::thread([&i] { i.Run(); });
}

void FramePacer::Arm(Clock::time_point deadline) {
    Impl& i = *impl_;
    if (!i.started) return;
    { std::lock_guard<std::mutex> lock(i.mutex); i.armed = true; i.deadline = deadline; }
    i.Poke();
}

void FramePacer::Disarm() {
    Impl& i = *impl_;
    if (!i.started) return;
    { std::lock_guard<std::mutex> lock(i.mutex); i.armed = false; }
    i.Poke();
}

void FramePacer::Stop() {
    Impl& i = *impl_;
    if (!i.started) return;
    { std::lock_guard<std::mutex> lock(i.mutex); i.stop = true; }
    i.Poke();
    i.thread.join();
    i.started = false;
#ifdef _WIN32
    CloseHandle(i.event); CloseHandle(i.timer);
    if (i.periodRaised) timeEndPeriod(1);
    i.event = i.timer = nullptr; i.periodRaised = false;
#endif
}
