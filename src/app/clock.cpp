#include "app/clock.hpp"

#include <format>

namespace chess {

void ChessClock::start(Color to_move) {
    remaining_ = {tc_.base, tc_.base};
    active_ = to_move;
    running_ = enabled();
    if (running_) since_ = source_->now();
}

Millis ChessClock::remaining(Color c) const {
    // BEGIN SOLUTION(track7): Time left for c: the stored time, minus the time used since since_ if c's clock is running.
    const Millis stored = remaining_[index(c)];
    if (!running_ || c != active_) return stored;
    return stored - std::chrono::duration_cast<Millis>(source_->now() - since_);
    // STUB return remaining_[index(c)];
    // END SOLUTION
}

void ChessClock::press() {
    if (!enabled()) {
        active_ = ~active_;
        return;
    }
    // BEGIN SOLUTION(track7): Charge the active side for the time it used, add the increment, switch sides and restart the timer.
    remaining_[index(active_)] = remaining(active_) + tc_.increment;
    active_ = ~active_;
    since_ = source_->now();
    // STUB active_ = ~active_;
    // END SOLUTION
}

void ChessClock::pause() {
    if (!running_) return;
    remaining_[index(active_)] = remaining(active_);
    running_ = false;
}

void ChessClock::resume() {
    if (running_ || !enabled()) return;
    since_ = source_->now();
    running_ = true;
}

ChessClock::Snapshot ChessClock::snapshot() const {
    return {{remaining(Color::White), remaining(Color::Black)}, active_};
}

void ChessClock::restore(const Snapshot& s) {
    remaining_ = s.remaining;
    active_ = s.active;
    if (running_) since_ = source_->now();
}

std::string format_clock(Millis t) {
    using namespace std::chrono;
    if (t < Millis::zero()) t = Millis::zero();
    const auto total_s = duration_cast<seconds>(t).count();
    const auto h = total_s / 3600, m = (total_s / 60) % 60, s = total_s % 60;
    if (t < 10s) return std::format("0:{:02}.{}", s, (t.count() / 100) % 10);
    if (h > 0) return std::format("{}:{:02}:{:02}", h, m, s);
    return std::format("{}:{:02}", m, s);
}

}  // namespace chess
