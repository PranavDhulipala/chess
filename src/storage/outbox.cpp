#include "storage/outbox.hpp"

#include <condition_variable>
#include <mutex>

namespace chess::storage {

Result<int> OutboxDispatcher::dispatch_once() {
    // BEGIN SOLUTION(track12): Read a batch of pending events. For each, in order: publish (an exception counts as failure); on failure record the attempt and stop; on success mark it dispatched. Return how many were delivered.
    auto events = repo_.pending_events(batch_size_);
    if (!events) return std::unexpected(events.error());
    int delivered = 0;
    for (const auto& event : *events) {
        bool ok = false;
        try {
            ok = publish_(event);
        } catch (...) {
            ok = false;
        }
        if (!ok) {
            if (auto r = repo_.record_failed_attempt(event.id); !r) return std::unexpected(r.error());
            break;  // keep the order: later events wait for this one
        }
        // Published. If we crash (or this fails) right here, the event stays
        // pending and is published again: at-least-once.
        if (auto r = repo_.mark_dispatched(event.id); !r) return std::unexpected(r.error());
        ++delivered;
    }
    return delivered;
    // STUB return not_implemented();
    // END SOLUTION
}

void OutboxDispatcher::run(std::stop_token stop, std::chrono::milliseconds interval) {
    std::mutex mutex;
    std::condition_variable_any wake;
    while (!stop.stop_requested()) {
        if (auto r = dispatch_once(); !r) ++errors_;
        std::unique_lock lock(mutex);
        // Returns early when stop is requested: shutdown does not wait an interval.
        wake.wait_for(lock, stop, interval, [] { return false; });
    }
}

Result<IdempotentConsumer> IdempotentConsumer::open(Database& db) {
    auto r = db.exec(R"sql(
CREATE TABLE IF NOT EXISTS processed_events (
    event_id     INTEGER PRIMARY KEY,
    processed_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ', 'now'))
))sql");
    if (!r) return std::unexpected(r.error());
    return IdempotentConsumer(db);
}

Result<bool> IdempotentConsumer::handle(const OutboxEvent& event,
                                        const std::function<Result<void>(Database&)>& apply) {
    // BEGIN SOLUTION(track12): In one transaction: INSERT OR IGNORE the event id; if no row changed it is a duplicate (return false); otherwise run apply and commit. If apply fails, the guard rolls back the id too, so a retry runs it again.
    auto tx = Transaction::begin(*db_);
    if (!tx) return std::unexpected(tx.error());
    auto mark = db_->prepare("INSERT OR IGNORE INTO processed_events(event_id) VALUES (?)");
    if (!mark) return std::unexpected(mark.error());
    if (auto r = mark->bind_all(event.id); !r) return std::unexpected(r.error());
    if (auto r = mark->run(); !r) return std::unexpected(r.error());
    if (db_->changes() == 0) return false;  // seen before: the guard rolls back (nothing to undo)
    if (auto r = apply(*db_); !r) return std::unexpected(r.error());
    if (auto r = tx->commit(); !r) return std::unexpected(r.error());
    return true;
    // STUB (void)event; (void)apply;
    // STUB return not_implemented();
    // END SOLUTION
}

}  // namespace chess::storage
