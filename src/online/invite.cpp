/**
 * @file invite.cpp
 * @brief Invites: random room ids and secrets, and the links that carry them.
 */
#include "online/invite.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <random>

namespace chess::online {

namespace {

constexpr std::string_view Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

// Base64url of `bytes` random bytes: bytes a multiple of 3, so no padding.
std::string random_text(int bytes) {
    std::random_device rd;  // the OS's entropy (crypto.getRandomValues in the browser)
    std::string out;
    for (int i = 0; i < bytes; i += 3) {
        const std::uint32_t v = rd() & 0xFFFFFFu;
        for (int shift = 18; shift >= 0; shift -= 6) out += Alphabet[(v >> shift) & 63u];
    }
    return out;
}

// URL-safe and long enough to carry `min_bits` of randomness.
bool valid_part(std::string_view s, std::size_t min_bits) {
    return s.size() * 6 >= min_bits && s.size() <= 128
           && std::ranges::all_of(s, [](char c) { return Alphabet.find(c) != std::string_view::npos; });
}

}  // namespace

Invite make_invite() {
    return {random_text(9), random_text(18)};  // 72 and 144 bits
}

std::string invite_link(const Invite& invite, std::string_view page_url) {
    return std::string(page_url) + "#join=" + invite.room + "." + invite.secret;
}

std::optional<Invite> parse_invite(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    // "join=" at the start, or as a parameter of the fragment ("#join=", "&join=").
    std::size_t at = std::string_view::npos;
    if (text.starts_with("join=")) at = 0;
    else if (const auto hash = text.find('#'); hash != std::string_view::npos) {
        for (auto p = text.find("join=", hash); p != std::string_view::npos; p = text.find("join=", p + 1))
            if (text[p - 1] == '#' || text[p - 1] == '&') { at = p; break; }
    }
    if (at == std::string_view::npos) return std::nullopt;
    std::string_view value = text.substr(at + 5);
    value = value.substr(0, value.find('&'));
    const auto dot = value.find('.');
    if (dot == std::string_view::npos) return std::nullopt;
    const std::string_view room = value.substr(0, dot), secret = value.substr(dot + 1);
    if (!valid_part(room, 64) || !valid_part(secret, 128)) return std::nullopt;
    return Invite{std::string(room), std::string(secret)};
}

std::string room_topic(const Invite& invite) { return "chess/v1/" + invite.room; }

}  // namespace chess::online
