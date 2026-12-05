#pragma once
// The chess_server wire protocol, version 1: the messages a client and the
// server exchange, independent of how they are encoded.
//
//   TCP stream:  [frame][frame][frame]...          (frame.hpp)
//   frame:       u32 big-endian length | payload   (max size enforced)
//   payload:     one Envelope, encoded by a codec  (codec.hpp)
//                  binary: hand-rolled, compact (the default on the wire)
//                  JSON:   readable, used for WebSocket spectators and debugging
//                  Protobuf (Linux, proto/chess.proto): the schema-first option
//
// Every message is a plain struct. Each one lists its fields twice: once as
// names (for JSON and Protobuf) and once as a std::tie (for the code that
// walks the fields). The codecs are written once, generically, over that
// description: adding a message means adding a struct and a variant entry.
//
// Requests and replies: a client sends an Envelope with a non-zero
// request_id; the server answers with the same request_id. Server pushes
// (a move by the opponent, a new game) use request_id 0.
//
// Versioning rules (see course/track08.md and course/track12.md, part 2):
// - Message ids are never reused or reordered: new messages are appended.
// - A field is never removed or retyped; a change of meaning is a new version.
// - New fields are appended to a message and tagged with the version that
//   introduced them (`field_since`). The binary codec is positional and
//   strict, so it writes a field only to peers that negotiated a version that
//   has it; JSON is named and tolerant (unknown fields are ignored).
// - Hello/Welcome negotiate the version first. The client says the highest
//   version it speaks; a v2+ server answers min(client, server). A v1 server
//   (track 8) rejects anything but 1 with Error{UnsupportedVersion}: a v2
//   client then reconnects speaking 1 (client.cpp). Hello, Welcome and the
//   handshake Error are always encoded as version 1, so any peer can read them.
//
// History:
//   1  track 8.
//   2  track 12: Move.trace_id (client -> server: the client's trace id, so
//      one move can be followed through both logs) and MovePlayed.san (the
//      move in SAN, for spectators). ErrorCode::ShuttingDown.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

namespace chess::net {

inline constexpr std::uint32_t ProtocolVersion = 2;     // the newest version this build speaks
inline constexpr std::uint32_t MinProtocolVersion = 1;  // the oldest it still accepts
using GameNo = std::uint64_t;

// Stable error codes (part of the protocol: never renumber).
enum class ErrorCode : std::uint32_t {
    BadRequest = 1,
    UnsupportedVersion = 2,
    AuthFailed = 3,
    NotAuthenticated = 4,
    SessionExpired = 5,
    UserExists = 6,
    NoSuchUser = 7,
    NoSuchGame = 8,
    NotYourGame = 9,
    NotYourTurn = 10,
    IllegalMove = 11,
    GameIsOver = 12,
    RateLimited = 13,
    Internal = 14,
    ShuttingDown = 15,  // v2: the server is draining; try another server or later
};
std::string_view to_string(ErrorCode code);

// --- Messages ---------------------------------------------------------------
// `id` is the type byte on the wire; it must equal the variant index + 1
// (checked by a static_assert below).

struct Hello {  // client -> server, first message
    static constexpr std::uint8_t id = 1;
    static constexpr std::string_view type_name = "hello";
    static constexpr std::array<std::string_view, 2> field_names{"version", "client"};
    std::uint32_t version = ProtocolVersion;
    std::string client;
    auto fields() { return std::tie(version, client); }
    auto fields() const { return std::tie(version, client); }
    bool operator==(const Hello&) const = default;
};

struct Welcome {  // server -> client
    static constexpr std::uint8_t id = 2;
    static constexpr std::string_view type_name = "welcome";
    static constexpr std::array<std::string_view, 2> field_names{"version", "server"};
    std::uint32_t version = ProtocolVersion;
    std::string server;
    auto fields() { return std::tie(version, server); }
    auto fields() const { return std::tie(version, server); }
    bool operator==(const Welcome&) const = default;
};

struct Register {
    static constexpr std::uint8_t id = 3;
    static constexpr std::string_view type_name = "register";
    static constexpr std::array<std::string_view, 2> field_names{"user", "password"};
    std::string user;
    std::string password;
    auto fields() { return std::tie(user, password); }
    auto fields() const { return std::tie(user, password); }
    bool operator==(const Register&) const = default;
};

struct Login {
    static constexpr std::uint8_t id = 4;
    static constexpr std::string_view type_name = "login";
    static constexpr std::array<std::string_view, 2> field_names{"user", "password"};
    std::string user;
    std::string password;
    auto fields() { return std::tie(user, password); }
    auto fields() const { return std::tie(user, password); }
    bool operator==(const Login&) const = default;
};

struct LoginOk {  // reply to Login and Resume
    static constexpr std::uint8_t id = 5;
    static constexpr std::string_view type_name = "login_ok";
    static constexpr std::array<std::string_view, 3> field_names{"user", "token", "expires_in_s"};
    std::string user;
    std::string token;  // the session token: send it in Resume after a reconnect
    std::uint32_t expires_in_s = 0;
    auto fields() { return std::tie(user, token, expires_in_s); }
    auto fields() const { return std::tie(user, token, expires_in_s); }
    bool operator==(const LoginOk&) const = default;
};

struct Resume {  // after a reconnect: "I am still this session"
    static constexpr std::uint8_t id = 6;
    static constexpr std::string_view type_name = "resume";
    static constexpr std::array<std::string_view, 1> field_names{"token"};
    std::string token;
    auto fields() { return std::tie(token); }
    auto fields() const { return std::tie(token); }
    bool operator==(const Resume&) const = default;
};

struct Ok {  // a reply with nothing to say
    static constexpr std::uint8_t id = 7;
    static constexpr std::string_view type_name = "ok";
    static constexpr std::array<std::string_view, 0> field_names{};
    auto fields() { return std::tuple<>{}; }
    auto fields() const { return std::tuple<>{}; }
    bool operator==(const Ok&) const = default;
};

struct Error {
    static constexpr std::uint8_t id = 8;
    static constexpr std::string_view type_name = "error";
    static constexpr std::array<std::string_view, 2> field_names{"code", "message"};
    std::uint32_t code = 0;  // an ErrorCode
    std::string message;
    ErrorCode error_code() const { return static_cast<ErrorCode>(code); }
    auto fields() { return std::tie(code, message); }
    auto fields() const { return std::tie(code, message); }
    bool operator==(const Error&) const = default;
};

// Challenge a user by name, or, with an empty opponent, join matchmaking.
// Also pushed by the server to tell a user they were challenged.
struct Challenge {
    static constexpr std::uint8_t id = 9;
    static constexpr std::string_view type_name = "challenge";
    static constexpr std::array<std::string_view, 1> field_names{"opponent"};
    std::string opponent;
    auto fields() { return std::tie(opponent); }
    auto fields() const { return std::tie(opponent); }
    bool operator==(const Challenge&) const = default;
};

// A game's full state: pushed when a game starts and after a Resume.
struct GameState {
    static constexpr std::uint8_t id = 10;
    static constexpr std::string_view type_name = "game_state";
    static constexpr std::array<std::string_view, 6> field_names{"game_id", "white", "black", "fen", "moves", "result"};
    GameNo game_id = 0;
    std::string white;
    std::string black;
    std::string fen;
    std::vector<std::string> moves;  // UCI
    std::string result = "*";
    auto fields() { return std::tie(game_id, white, black, fen, moves, result); }
    auto fields() const { return std::tie(game_id, white, black, fen, moves, result); }
    bool operator==(const GameState&) const = default;
};

// Play a move. `key` is an idempotency key: sending the same key twice (a
// retry after a timeout or a reconnect) plays the move once.
struct Move {
    static constexpr std::uint8_t id = 11;
    static constexpr std::string_view type_name = "move";
    static constexpr std::array<std::string_view, 4> field_names{"game_id", "uci", "key", "trace_id"};
    static constexpr std::array<std::uint32_t, 4> field_since{1, 1, 1, 2};
    GameNo game_id = 0;
    std::string uci;
    std::string key;
    // v2. `{}`: a default member initializer keeps `Move{id, uci, key}` (written
    // before the field existed) free of -Wmissing-field-initializers.
    std::string trace_id{};
    auto fields() { return std::tie(game_id, uci, key, trace_id); }
    auto fields() const { return std::tie(game_id, uci, key, trace_id); }
    bool operator==(const Move&) const = default;
};

struct MoveOk {
    static constexpr std::uint8_t id = 12;
    static constexpr std::string_view type_name = "move_ok";
    static constexpr std::array<std::string_view, 4> field_names{"game_id", "ply", "fen", "duplicate"};
    GameNo game_id = 0;
    std::uint32_t ply = 0;    // how many moves the game has after this one
    std::string fen;
    bool duplicate = false;   // true: this key was already played; nothing changed
    auto fields() { return std::tie(game_id, ply, fen, duplicate); }
    auto fields() const { return std::tie(game_id, ply, fen, duplicate); }
    bool operator==(const MoveOk&) const = default;
};

// Pushed to both players and to spectators after every move.
struct MovePlayed {
    static constexpr std::uint8_t id = 13;
    static constexpr std::string_view type_name = "move_played";
    static constexpr std::array<std::string_view, 6> field_names{"game_id", "ply", "uci", "fen", "result", "san"};
    static constexpr std::array<std::uint32_t, 6> field_since{1, 1, 1, 1, 1, 2};
    GameNo game_id = 0;
    std::uint32_t ply = 0;
    std::string uci;
    std::string fen;
    std::string result = "*";
    std::string san{};  // v2: the move in SAN ("Nf3")
    auto fields() { return std::tie(game_id, ply, uci, fen, result, san); }
    auto fields() const { return std::tie(game_id, ply, uci, fen, result, san); }
    bool operator==(const MovePlayed&) const = default;
};

struct Resign {
    static constexpr std::uint8_t id = 14;
    static constexpr std::string_view type_name = "resign";
    static constexpr std::array<std::string_view, 1> field_names{"game_id"};
    GameNo game_id = 0;
    auto fields() { return std::tie(game_id); }
    auto fields() const { return std::tie(game_id); }
    bool operator==(const Resign&) const = default;
};

struct GameOver {
    static constexpr std::uint8_t id = 15;
    static constexpr std::string_view type_name = "game_over";
    static constexpr std::array<std::string_view, 4> field_names{"game_id", "result", "reason", "archive_id"};
    GameNo game_id = 0;
    std::string result;
    std::string reason;
    std::int64_t archive_id = 0;  // the id in the game database (GET /api/games/<id>), 0 if not stored
    auto fields() { return std::tie(game_id, result, reason, archive_id); }
    auto fields() const { return std::tie(game_id, result, reason, archive_id); }
    bool operator==(const GameOver&) const = default;
};

struct Ping {
    static constexpr std::uint8_t id = 16;
    static constexpr std::string_view type_name = "ping";
    static constexpr std::array<std::string_view, 1> field_names{"nonce"};
    std::uint64_t nonce = 0;
    auto fields() { return std::tie(nonce); }
    auto fields() const { return std::tie(nonce); }
    bool operator==(const Ping&) const = default;
};

struct Pong {
    static constexpr std::uint8_t id = 17;
    static constexpr std::string_view type_name = "pong";
    static constexpr std::array<std::string_view, 1> field_names{"nonce"};
    std::uint64_t nonce = 0;
    auto fields() { return std::tie(nonce); }
    auto fields() const { return std::tie(nonce); }
    bool operator==(const Pong&) const = default;
};

using Message = std::variant<Hello, Welcome, Register, Login, LoginOk, Resume, Ok, Error, Challenge, GameState, Move,
                             MoveOk, MovePlayed, Resign, GameOver, Ping, Pong>;

struct Envelope {
    std::uint32_t request_id = 0;  // 0: a server push
    Message body;
    bool operator==(const Envelope&) const = default;
};

// The type byte must be the variant index + 1, so a decoder can index a table.
namespace detail {
template <std::size_t... I>
constexpr bool ids_match_index(std::index_sequence<I...>) {
    return ((std::variant_alternative_t<I, Message>::id == I + 1) && ...);
}
}  // namespace detail
static_assert(detail::ids_match_index(std::make_index_sequence<std::variant_size_v<Message>>{}),
              "message ids must be 1, 2, 3... in variant order");

// The protocol version that introduced field `index` of message T (1 for
// messages without a `field_since` table).
template <typename T>
constexpr std::uint32_t since_version(std::size_t index) {
    if constexpr (requires { T::field_since; }) {
        static_assert(T::field_since.size() == T::field_names.size(), "one field_since entry per field");
        return T::field_since[index];
    } else {
        (void)index;
        return 1;
    }
}

inline std::string_view type_name(const Message& m) {
    return std::visit([](const auto& msg) { return std::decay_t<decltype(msg)>::type_name; }, m);
}

inline Error make_error(ErrorCode code, std::string message) {
    return Error{static_cast<std::uint32_t>(code), std::move(message)};
}

inline std::string_view to_string(ErrorCode code) {
    switch (code) {
    case ErrorCode::BadRequest: return "bad_request";
    case ErrorCode::UnsupportedVersion: return "unsupported_version";
    case ErrorCode::AuthFailed: return "auth_failed";
    case ErrorCode::NotAuthenticated: return "not_authenticated";
    case ErrorCode::SessionExpired: return "session_expired";
    case ErrorCode::UserExists: return "user_exists";
    case ErrorCode::NoSuchUser: return "no_such_user";
    case ErrorCode::NoSuchGame: return "no_such_game";
    case ErrorCode::NotYourGame: return "not_your_game";
    case ErrorCode::NotYourTurn: return "not_your_turn";
    case ErrorCode::IllegalMove: return "illegal_move";
    case ErrorCode::GameIsOver: return "game_is_over";
    case ErrorCode::RateLimited: return "rate_limited";
    case ErrorCode::Internal: return "internal";
    case ErrorCode::ShuttingDown: return "shutting_down";
    }
    return "unknown";
}

}  // namespace chess::net
