/**
 * @file clock.hpp
 * @brief Chess clocks, and the time source they read.
 *
 * No Qt, no threads: the clock never ticks by itself. It reads the time from
 * an injected ClockSource whenever it is asked, so a test can use ManualClock
 * and move time forward by hand ("advance 3 s, press, the increment is
 * added"), and the app uses SteadyClock.
 */
#pragma once

#include <array>
#include <chrono>
#include <optional>
#include <string>

#include "core/types.hpp"

namespace chess {

using Millis = std::chrono::milliseconds;

/** @brief Where "now" comes from. Injected so time is under the test's control. */
class ClockSource {
public:
    using TimePoint = std::chrono::steady_clock::time_point;
    virtual ~ClockSource() = default;
    /** @brief The current time. */
    virtual TimePoint now() const = 0;
};

/** @brief The real time (monotonic: never jumps when the wall clock is changed). */
class SteadyClock final : public ClockSource {
public:
    TimePoint now() const override { return std::chrono::steady_clock::now(); }
};

/** @brief Time that only moves when told to. For tests. */
class ManualClock final : public ClockSource {
public:
    TimePoint now() const override { return now_; }
    /**
     * @brief Moves the time forward.
     * @param d How far.
     */
    void advance(Millis d) { now_ += d; }

private:
    TimePoint now_{};
};

/** @brief A time control such as "5+3": 5 minutes each, 3 seconds added after every move. */
struct TimeControl {
    Millis base{0};
    Millis increment{0};
    /** @brief Whether there is a clock at all (a base time above zero). */
    bool enabled() const { return base > Millis::zero(); }
    bool operator==(const TimeControl&) const = default;
};

/**
 * @brief The two clocks of a game. A default-constructed clock, or one with a
 *        disabled time control, never runs but still tracks whose turn it is.
 */
class ChessClock {
public:
    ChessClock() = default;
    /**
     * @brief Creates a stopped clock.
     * @param tc The time control.
     * @param source Where the time comes from; must outlive the clock.
     */
    ChessClock(TimeControl tc, const ClockSource& source) : tc_(tc), source_(&source) {}

    /** @brief Whether the clock keeps time (a time control and a source). */
    bool enabled() const { return tc_.enabled() && source_ != nullptr; }

    /**
     * @brief Gives both sides the base time and starts one side's clock.
     * @param to_move The side whose clock starts.
     */
    void start(Color to_move);
    /**
     * @brief The running side finished its move: charges it, adds the
     *        increment and starts the other side's clock.
     */
    void press();
    /** @brief Stops the running clock, keeping the time used so far. */
    void pause();
    /** @brief Restarts the active side's clock after pause(). */
    void resume();

    /** @brief Whether a clock is running. */
    bool running() const { return running_; }
    /** @brief Whose clock is (or would be) running. */
    Color active() const { return active_; }
    /**
     * @brief Time left for a side, including the time used since its clock started.
     * @param c The side.
     * @return The time left; below zero once the flag has fallen.
     */
    Millis remaining(Color c) const;
    /** @brief Whether `c` has run out of time. */
    bool flagged(Color c) const { return enabled() && remaining(c) <= Millis::zero(); }

    /** @brief The times and whose turn it was, for undo. */
    struct Snapshot {
        std::array<Millis, 2> remaining{};
        Color active = Color::White;
    };
    /** @brief The current times and active side. */
    Snapshot snapshot() const;
    /**
     * @brief Sets the times and active side back to a snapshot. Running or
     *        paused stays as it is.
     * @param s The snapshot.
     */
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

/**
 * @brief Formats a clock time for display.
 * @param t The time.
 * @return "4:59", "1:02:03", or with tenths under ten seconds: "0:09.3".
 *         A negative time shows as "0:00.0".
 */
std::string format_clock(Millis t);

}  // namespace chess
