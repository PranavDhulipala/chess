#pragma once
// Chess clocks. No Qt, no threads: the clock never ticks by itself. It reads
// the time from an injected ClockSource whenever it is asked, so a test can
// use ManualClock and move time forward by hand ("advance 3 s, press, the
// increment is added"), and the app uses SteadyClock.

#include <array>
#include <chrono>
#include <optional>
#include <string>

#include "core/types.hpp"

namespace chess {

using Millis = std::chrono::milliseconds;

// Where "now" comes from. Injected so time is under the test's control.
class ClockSource {
public:
    using TimePoint = std::chrono::steady_clock::time_point;
    virtual ~ClockSource() = default;
    virtual TimePoint now() const = 0;
};

// The real time (monotonic: never jumps when the wall clock is changed).
class SteadyClock final : public ClockSource {
public:
    TimePoint now() const override { return std::chrono::steady_clock::now(); }
};

// Time that only moves when you say so. For tests.
class ManualClock final : public ClockSource {
public:
    TimePoint now() const override { return now_; }
    void advance(Millis d) { now_ += d; }

private:
    TimePoint now_{};
};

// "5+3": 5 minutes each, 3 seconds added after every move.
struct TimeControl {
    Millis base{0};
    Millis increment{0};
    bool enabled() const { return base > Millis::zero(); }
    bool operator==(const TimeControl&) const = default;
};

class ChessClock {
public:
    ChessClock() = default;
    ChessClock(TimeControl tc, const ClockSource& source) : tc_(tc), source_(&source) {}

    const TimeControl& time_control() const { return tc_; }
    bool enabled() const { return tc_.enabled() && source_ != nullptr; }

    // Both sides get the base time; `to_move`'s clock starts running.
    void start(Color to_move);
    // The running side finished its move: charge it, add the increment,
    // start the other side's clock.
    void press();
    void pause();
    void resume();
    void stop() { pause(); }

    bool running() const { return running_; }
    Color active() const { return active_; }  // whose clock is (or would be) running
    // Time left for `c`, including the time used since its clock started. Can go below zero.
    Millis remaining(Color c) const;
    bool flagged(Color c) const { return enabled() && remaining(c) <= Millis::zero(); }

    // For undo: the times and whose turn it was. restore() keeps running/paused as it is.
    struct Snapshot {
        std::array<Millis, 2> remaining{};
        Color active = Color::White;
    };
    Snapshot snapshot() const;
    void restore(const Snapshot& s);

private:
    static std::size_t index(Color c) { return c == Color::White ? 0 : 1; }

    TimeControl tc_{};
    const ClockSource* source_ = nullptr;
    std::array<Millis, 2> remaining_{};  // as of `since_` for the active side
    Color active_ = Color::White;
    bool running_ = false;
    ClockSource::TimePoint since_{};     // when the active side's clock last started
};

// "4:59", "1:02:03", and tenths under ten seconds: "0:09.3". Negative shows as 0:00.0.
std::string format_clock(Millis t);

}  // namespace chess
