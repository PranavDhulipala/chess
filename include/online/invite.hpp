/**
 * @file invite.hpp
 * @brief The invite to an online game: a room id (public, names the topic)
 *        and a secret (authenticates every message), carried in a link.
 *
 * The link puts both after '#', which browsers never send to the server:
 * https://pranavdhulipala.github.io/chess/#join=<room>.<secret>
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace chess::online {

/** @brief The page the browser build is served from, the default for invite links. */
inline constexpr std::string_view DefaultPageUrl = "https://pranavdhulipala.github.io/chess/";

/** @brief A room id and its secret, both URL-safe text. */
struct Invite {
    std::string room;    // names the topic; anyone on the broker can see it
    std::string secret;  // known only to the two players
    bool operator==(const Invite&) const = default;
};

/**
 * @brief A new invite with a random room id (at least 64 bits) and secret (at least 128 bits).
 * @return The invite.
 */
Invite make_invite();

/**
 * @brief The link a friend opens to join.
 * @param invite The invite.
 * @param page_url The page, e.g. DefaultPageUrl.
 * @return page_url + "#join=<room>.<secret>".
 */
std::string invite_link(const Invite& invite, std::string_view page_url = DefaultPageUrl);

/**
 * @brief Reads an invite from a link, its fragment ("#join=...") or "join=...".
 * @param text What the player pasted or the page's location.
 * @return The invite, or nullopt if there is none or it is malformed.
 */
std::optional<Invite> parse_invite(std::string_view text);

/**
 * @brief The room's MQTT topic.
 * @param invite The invite.
 * @return "chess/v1/<room>".
 */
std::string room_topic(const Invite& invite);

}  // namespace chess::online
