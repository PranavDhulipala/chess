#pragma once
// The transactional outbox: finished games are never lost on their way to
// other services (the rating service, the server, a message broker...).
//
// The problem: "save the game, then publish an event" is two systems. If we
// crash between the two steps, the event is lost; publish first and crash
// before saving, and others hear about a game that does not exist.
//
// The pattern:
//  1. add_game() writes the event into the `outbox` table in the SAME
//     transaction as the game. Either both exist or neither does.
//  2. OutboxDispatcher polls the outbox, publishes each event, and only then
//     marks it dispatched. A crash after publishing but before marking means
//     the event is published again: delivery is AT LEAST ONCE.
//  3. So consumers must be idempotent: IdempotentConsumer records the ids it
//     has processed, in the same transaction as the effect of processing,
//     and skips an id it has already seen. At-least-once delivery plus an
//     idempotent consumer gives exactly-once *effects*.

#include <atomic>
#include <chrono>
#include <functional>
#include <stop_token>

#include "storage/repository.hpp"
#include "storage/sqlite.hpp"

namespace chess::storage {

// Delivers one event somewhere. Returns false (or throws) if it could not.
using Publisher = std::function<bool(const OutboxEvent&)>;

class OutboxDispatcher {
public:
    OutboxDispatcher(GameRepository& repository, Publisher publish, int batch_size = 100)
        : repo_(repository), publish_(std::move(publish)), batch_size_(batch_size) {}

    // Publishes pending events in order. Stops at the first event that fails
    // to publish (it is retried next time; later events wait, so consumers
    // see events in order). Returns the number of events delivered.
    Result<int> dispatch_once();

    // Calls dispatch_once() every `interval` until stop is requested.
    // Errors are counted (error_count) and retried on the next round.
    void run(std::stop_token stop, std::chrono::milliseconds interval);

    int error_count() const { return errors_.load(); }

private:
    GameRepository& repo_;
    Publisher publish_;
    int batch_size_;
    std::atomic<int> errors_{0};
};

class IdempotentConsumer {
public:
    // Creates the `processed_events` table in the consumer's own database.
    static Result<IdempotentConsumer> open(Database& db);

    // Runs `apply` at most once per event id. `apply` gets the consumer's
    // database and runs inside the same transaction that records the id.
    // Returns true if the event was applied, false if it was a duplicate.
    Result<bool> handle(const OutboxEvent& event, const std::function<Result<void>(Database&)>& apply);

private:
    explicit IdempotentConsumer(Database& db) : db_(&db) {}
    Database* db_;
};

}  // namespace chess::storage
