/**
 * @file protocol.hpp
 * @brief The messages two sessions exchange, their encoding and their
 *        authentication tag.
 *
 * A message on the wire is one line of JSON, a newline, and the hex
 * HMAC-SHA256 of that JSON under the invite's secret:
 *
 *   {"v":1,"room":"q3Xk...","role":"guest","seq":4,"type":"move","ply":3,"uci":"e7e5"}
 *   9f2c...(64 hex digits)
 *
 * The tag covers the exact bytes of the JSON, so the room id, the sender's
 * role and the payload can't be changed without the secret. The session
 * uses this; it is public so tests can build forged and replayed messages.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "online/invite.hpp"
#include "online/session.hpp"

namespace chess::online {

/** @brief "I am here and have this many moves" (either side, on every connect). */
struct Hello {
    int moves = 0;
    bool operator==(const Hello&) const = default;
};

/** @brief The guest's move for ply `ply` (the number of moves before it). */
struct MoveProposal {
    int ply = 0;
    std::string uci;
    bool operator==(const MoveProposal&) const = default;
};

/** @brief The guest resigns. */
struct ResignRequest {
    bool operator==(const ResignRequest&) const = default;
};

/** @brief The host's game: the moves from ply `from` on, the clocks and the result. */
struct HostState {
    GameSetup setup;
    int from = 0;                    // ply of moves[0]; the host has from + moves.size() moves
    std::vector<std::string> moves;  // UCI
    ClockState clocks;
    GameEnd result;
    std::optional<int> rejected;     // the guest's proposal for this ply was refused
    bool operator==(const HostState&) const = default;
};

/** @brief Any message's content. A host sends Hello or HostState; a guest Hello, MoveProposal or ResignRequest. */
using Payload = std::variant<Hello, HostState, MoveProposal, ResignRequest>;

/** @brief A message: who sent it, its number in the sender's stream, and its content. */
struct Message {
    Role from = Role::Host;
    std::uint64_t seq = 0;  // counts up from 1 per sender; lets the guest ignore stale host states
    Payload payload;
    bool operator==(const Message&) const = default;
};

/**
 * @brief Encodes and signs a message for a room.
 * @param msg The message.
 * @param invite The room (written into the message) and the secret (the key).
 * @param mac HMAC-SHA256.
 * @return The bytes to publish.
 */
std::string encode(const Message& msg, const Invite& invite, const MacFn& mac);

/**
 * @brief Checks and decodes a message.
 * @param wire The bytes received.
 * @param invite The room the message must be for, and the secret its tag must match.
 * @param mac HMAC-SHA256.
 * @return The message, or nullopt if the tag is wrong, it is for another room,
 *         or it is malformed (including a payload its sender's role may not send).
 */
std::optional<Message> decode(std::string_view wire, const Invite& invite, const MacFn& mac);

}  // namespace chess::online
