/**
 * @file session.hpp
 * @brief One online game between two copies of the app: the protocol that
 *        keeps both boards and clocks in step over an unreliable transport.
 *
 * The host is the source of truth for the move list, the clocks and the
 * result; the guest proposes its moves and mirrors the host. Every message
 * carries an HMAC-SHA256 tag keyed by the invite's secret, so only the two
 * players can speak in the room. Every move carries its ply number, so a
 * duplicate is ignored, a gap is asked for again, and after a reconnect the
 * host replays exactly what the guest missed.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/clock.hpp"
#include "app/game_controller.hpp"
#include "core/game.hpp"
#include "online/invite.hpp"
#include "online/transport.hpp"

namespace chess::online {

/** @brief HMAC-SHA256: returns the 32-byte tag of `data` under `key`. Injected, so this library needs no crypto of its own. */
using MacFn = std::function<std::string(std::string_view key, std::string_view data)>;

/** @brief Which end of the game this app is. */
enum class Role { Host, Guest };

/** @brief The game the host offers: always the standard start position. */
struct GameSetup {
    Color host_color = Color::White;
    TimeControl time_control{};  // disabled: untimed
    bool operator==(const GameSetup&) const = default;
};

/** @brief The clocks as the host keeps them. */
struct ClockState {
    Millis white{0};
    Millis black{0};
    bool running = false;          // whether `active`'s clock runs
    Color active = Color::White;   // the side to move
    bool operator==(const ClockState&) const = default;
};

/**
 * @brief What the host keeps on disk to pick the game up after a restart:
 *        the room, the committed moves, the result and the clocks.
 *
 * A running clock is saved as its deadline in wall-clock time, so the time
 * the host's app was closed counts against the side to move, as it would
 * have on a board.
 */
struct HostSave {
    Invite invite;
    GameSetup setup;
    std::vector<std::string> moves;  // the committed log, UCI
    GameEnd result;
    bool clock_started = false;      // the clock starts when the guest first says hello
    Millis white{0};                 // time left when saved (the running side's is its deadline instead)
    Millis black{0};
    Color active = Color::White;
    bool running = false;
    std::int64_t deadline_ms = 0;    // Unix time in ms when the running side's flag falls
    std::uint64_t seq = 0;           // our last message number: a restart numbers above it
    bool operator==(const HostSave&) const = default;
};

/**
 * @brief The guest's estimate of the host's clock, from time probes (NTP's
 *        four timestamps). The true offset is within delay / 2 of `offset`.
 */
struct TimeSync {
    int samples = 0;   // probes answered so far
    Millis offset{0};  // host clock minus guest clock, from the kept sample with the shortest round trip
    Millis delay{0};   // that sample's round trip, less the host's time between receiving and replying
    Millis shift{0};   // how much earlier than its arrival the last host state was read: its time in transit
    bool operator==(const TimeSync&) const = default;
};

/** @brief The state of the connection to the room. */
enum class Connection { Connecting, Connected, Reconnecting };

/** @brief Receives a session's changes, on the owner's thread. */
class SessionListener {
public:
    virtual ~SessionListener() = default;
    /** @brief The guest learned the host's game (once). */
    virtual void setup_received() {}
    /** @brief The move list changed: moves were appended, or (guest) rebuilt from the host's. */
    virtual void moves_changed() {}
    /** @brief New clock values arrived (guest) or a move pressed the clock (host). */
    virtual void clocks_changed() {}
    /** @brief The game ended. */
    virtual void result_changed() {}
    /** @brief The connection's state changed, the host first heard the guest (joined()), or peer_silent() changed. */
    virtual void connection_changed() {}
};

/** @brief What a session dropped, for tests and diagnostics. */
struct SessionStats {
    int bad_tag = 0;        // forged, tampered, another room or malformed
    int rejected_move = 0;  // illegal, out of turn, or after the end
    int duplicates = 0;     // a move we already had (replays, resends)
    int gaps = 0;           // a move from the future: we asked for the missing ones
};

/**
 * @brief One side of an online game.
 *
 * All calls and listener callbacks are on the owner's thread.
 */
class Session {
public:
    /**
     * @brief Creates the session; nothing is sent until start().
     * @param role Host or guest.
     * @param invite The room and its secret.
     * @param transport The room's message stream; must outlive the session.
     * @param mac HMAC-SHA256.
     * @param clock Where the time comes from (the host's clock); must outlive the session.
     */
    Session(Role role, Invite invite, Transport& transport, MacFn mac, const ClockSource& clock);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    /**
     * @brief Host only, before start(): the game to offer.
     * @param setup Colours and time control.
     */
    void host(const GameSetup& setup);
    /** @brief Connects; on every (re)connect the session says hello and recovers. */
    void start();

    /**
     * @brief Host: what to keep on disk; save it whenever a listener hears of a change.
     * @param now_ms Unix time in ms, to turn the running clock into a deadline.
     * @return The save.
     */
    HostSave save(std::int64_t now_ms) const;
    /**
     * @brief Host only, before start(): picks up a saved game. The running
     *        side's time is what is left before its deadline; if that has
     *        passed, the game ends on time and the guest hears so on connect.
     * @param save From save(), possibly in an earlier run of the app.
     * @param now_ms Unix time in ms.
     * @return False if the save is for another room or its moves don't replay.
     */
    bool restore(const HostSave& save, std::int64_t now_ms);

    /**
     * @brief The local player's move.
     * @param m The move.
     * @return False if it isn't our turn, the move is illegal, or the game is over.
     */
    bool play(const Move& m);
    /** @brief The local player resigns. */
    void resign();
    /**
     * @brief Host: ends the game on time if a flag fell. Guest: repeats its
     *        hello until the setup arrives, then probes the host's clock (a
     *        heartbeat in an untimed game). Both: notice a silent other side.
     *        Call it often (the UI's clock timer).
     */
    void tick();

    /** @brief The moves so far (the guest's includes its unconfirmed move). */
    const Game& game() const;
    /** @brief The game's setup; nullopt on the guest until the host's first message. */
    std::optional<GameSetup> setup() const;
    /** @brief This app's colour; only meaningful once setup() is known. */
    Color my_color() const;
    /**
     * @brief The clocks now. The guest runs the active side locally from when
     *        the host read it (by the time probes' estimate; from the state's
     *        arrival before there is one).
     */
    ClockState clocks() const;
    /** @brief Guest: the estimate of the host's clock (all zero on the host). */
    TimeSync time_sync() const;
    /** @brief The result: Outcome::Ongoing while the game goes on. */
    GameEnd result() const;
    /** @brief The connection's state. */
    Connection connection() const;
    /** @brief The other side has been heard: for the host a message from the guest, for the guest the setup. */
    bool joined() const;
    /**
     * @brief The other app has gone quiet: nothing from it for a while
     *        although our own link is up (its app closed, or its network
     *        went). Only after it joined and while the game goes on; the
     *        guest's heartbeat (its time probes) keeps a quiet game heard.
     *        Changes are told through connection_changed().
     */
    bool peer_silent() const;
    /** @brief What was dropped so far. */
    const SessionStats& stats() const;

    /** @brief Adds a listener; it must outlive the session or be removed first. */
    void add_listener(SessionListener* l);
    /** @brief Removes a listener. */
    void remove_listener(SessionListener* l);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess::online
