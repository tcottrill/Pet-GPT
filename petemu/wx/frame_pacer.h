#pragma once
#include <chrono>
#include <functional>
#include <memory>

// Wakes a callback at an exact steady_clock deadline from its own thread. wxTimer on Windows is
// WM_TIMER (>= 10 ms, ~15.6 ms system tick), too coarse for 60/50 Hz frames. The thread sleeps
// on a high-resolution primitive until shortly before the deadline and spins the rest, so the
// wake is never early. It touches no UI object: `wake` must be cheap and thread-safe.
class FramePacer {
public:
    using Clock = std::chrono::steady_clock;
    FramePacer();
    ~FramePacer();
    FramePacer(const FramePacer&) = delete;
    FramePacer& operator=(const FramePacer&) = delete;
    void Start(std::function<void()> wake);   // wake runs on the pacer thread
    void Arm(Clock::time_point deadline);     // replaces any pending deadline; a past one fires at once
    void Disarm();                            // no pending deadline
    void Stop();                              // joins the thread; safe to call twice
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
