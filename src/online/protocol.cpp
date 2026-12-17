/**
 * @file protocol.cpp
 * @brief Writing and checking the session's messages: compact JSON plus an
 *        HMAC tag over its exact bytes.
 */
#include "online/protocol.hpp"

#include <array>
#include <cmath>
#include <format>

#include "app/json.hpp"

namespace chess::online {

namespace {

// Enough for the longest game (a few thousand plies) with room to spare;
// anything bigger is someone else's junk.
constexpr std::size_t MaxWire = std::size_t{64} * 1024;
constexpr int MaxPly = 10'000;
constexpr double MaxMillis = 1e11;
constexpr double MaxClock = 9e15;  // a clock reading in ms (exact in a double)

// Indexed by the enums' values.
constexpr std::array<std::string_view, 4> OutcomeNames = {"*", "1-0", "0-1", "1/2"};
constexpr std::array<std::string_view, 9> EndingNames = {
    "none", "checkmate", "stalemate", "fifty", "threefold", "material", "resign", "agreed", "timeout"};

std::string_view role_name(Role r) { return r == Role::Host ? "host" : "guest"; }
char color_char(Color c) { return c == Color::White ? 'w' : 'b'; }

std::string hex(std::string_view bytes) {
    static constexpr char Digits[] = "0123456789abcdef";
    std::string out;
    for (const char ch : bytes) {
        const auto b = static_cast<unsigned char>(ch);
        out += Digits[b >> 4];
        out += Digits[b & 15];
    }
    return out;
}

// Compares in time independent of where the first difference is, so a
// forger can't learn the tag a byte at a time.
bool same(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    unsigned diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    return diff == 0;
}

std::string payload_json(const Hello& h) { return std::format(R"("type":"hello","have":{})", h.moves); }
std::string payload_json(const MoveProposal& m) {
    return std::format(R"("type":"move","ply":{},"uci":"{}")", m.ply, m.uci);
}
std::string payload_json(const ResignRequest&) { return R"("type":"resign")"; }
std::string payload_json(const TimeProbe& p) { return std::format(R"("type":"ping","t1":{})", p.t1); }
std::string payload_json(const TimeReply& r) {
    return std::format(R"("type":"pong","t1":{},"t2":{},"t3":{})", r.t1, r.t2, r.t3);
}
std::string payload_json(const HostState& s) {
    std::string moves;
    for (const auto& m : s.moves) moves += std::format(R"({}"{}")", moves.empty() ? "" : ",", m);
    std::string out = std::format(
        R"("type":"state","setup":{{"host":"{}","base":{},"inc":{}}},"from":{},"moves":[{}],)"
        R"("clock":{{"w":{},"b":{},"run":{},"turn":"{}"}},"result":{{"outcome":"{}","ending":"{}"}})",
        color_char(s.setup.host_color), s.setup.time_control.base.count(), s.setup.time_control.increment.count(),
        s.from, moves, s.clocks.white.count(), s.clocks.black.count(), s.clocks.running,
        color_char(s.clocks.active), OutcomeNames[static_cast<std::size_t>(s.result.outcome)],
        EndingNames[static_cast<std::size_t>(s.result.ending)]);
    if (s.rejected) out += std::format(R"(,"rejected":{})", *s.rejected);
    if (s.at) out += std::format(R"(,"at":{})", *s.at);
    return out;
}

// A whole number in [lo, hi], or nullopt.
std::optional<double> whole(const Json& j, double lo, double hi) {
    if (!j.is_number()) return std::nullopt;
    const double v = j.number();
    if (v < lo || v > hi || v != std::floor(v)) return std::nullopt;
    return v;
}

std::optional<Color> color_of(const Json& j) {
    const std::string s = j.string();
    if (s == "w") return Color::White;
    if (s == "b") return Color::Black;
    return std::nullopt;
}

// Index of `name` in `names`, or nullopt.
template <std::size_t N>
std::optional<std::size_t> index_of(const std::array<std::string_view, N>& names, const Json& j) {
    const std::string s = j.string();
    for (std::size_t i = 0; i < N; ++i)
        if (names[i] == s) return i;
    return std::nullopt;
}

std::optional<Payload> parse_state(const Json& j) {
    HostState s;
    const Json& setup = j["setup"];
    const auto host = color_of(setup["host"]);
    const auto base = whole(setup["base"], 0, MaxMillis), inc = whole(setup["inc"], 0, MaxMillis);
    const auto from = whole(j["from"], 0, MaxPly);
    const Json& clock = j["clock"];
    const auto w = whole(clock["w"], 0, MaxMillis), b = whole(clock["b"], 0, MaxMillis);
    const auto turn = color_of(clock["turn"]);
    const auto outcome = index_of(OutcomeNames, j["result"]["outcome"]);
    const auto ending = index_of(EndingNames, j["result"]["ending"]);
    if (!host || !base || !inc || !from || !j["moves"].is_array() || !w || !b || !clock["run"].is_bool() || !turn
        || !outcome || !ending)
        return std::nullopt;
    s.setup = {*host, {Millis(static_cast<std::int64_t>(*base)), Millis(static_cast<std::int64_t>(*inc))}};
    s.from = static_cast<int>(*from);
    for (const Json& m : j["moves"].items()) {
        if (!m.is_string()) return std::nullopt;
        s.moves.push_back(m.string());
    }
    if (s.moves.size() > static_cast<std::size_t>(MaxPly - s.from)) return std::nullopt;
    s.clocks = {Millis(static_cast<std::int64_t>(*w)), Millis(static_cast<std::int64_t>(*b)), clock["run"].boolean(),
                *turn};
    s.result = {static_cast<Outcome>(*outcome), static_cast<Ending>(*ending)};
    if (j.contains("rejected")) {
        const auto r = whole(j["rejected"], 0, MaxPly);
        if (!r) return std::nullopt;
        s.rejected = static_cast<int>(*r);
    }
    if (j.contains("at")) {
        const auto at = whole(j["at"], -MaxClock, MaxClock);
        if (!at) return std::nullopt;
        s.at = static_cast<std::int64_t>(*at);
    }
    return s;
}

std::optional<Payload> parse_payload(const Json& j, Role from) {
    const std::string type = j["type"].string();
    if (type == "hello") {
        const auto have = whole(j["have"], 0, MaxPly);
        if (!have) return std::nullopt;
        return Hello{static_cast<int>(*have)};
    }
    const auto clock = [&](std::string_view key) {
        const auto v = whole(j[key], -MaxClock, MaxClock);
        return v ? std::optional(static_cast<std::int64_t>(*v)) : std::nullopt;
    };
    if (from == Role::Host) {
        if (type == "state") return parse_state(j);
        if (type == "pong") {
            const auto t1 = clock("t1"), t2 = clock("t2"), t3 = clock("t3");
            if (!t1 || !t2 || !t3) return std::nullopt;
            return TimeReply{*t1, *t2, *t3};
        }
        return std::nullopt;
    }
    if (type == "ping") {
        const auto t1 = clock("t1");
        if (!t1) return std::nullopt;
        return TimeProbe{*t1};
    }
    if (type == "move") {
        const auto ply = whole(j["ply"], 0, MaxPly);
        if (!ply || !j["uci"].is_string()) return std::nullopt;
        return MoveProposal{static_cast<int>(*ply), j["uci"].string()};
    }
    if (type == "resign") return ResignRequest{};
    return std::nullopt;
}

}  // namespace

std::string encode_save(const HostSave& s) {
    std::string moves;
    for (const auto& m : s.moves) moves += std::format(R"({}"{}")", moves.empty() ? "" : ",", m);
    return std::format(
        R"({{"v":1,"room":"{}","secret":"{}","host":"{}","base":{},"inc":{},"moves":[{}],)"
        R"("outcome":"{}","ending":"{}","started":{},"w":{},"b":{},"turn":"{}","run":{},"deadline":{},"seq":{}}})",
        s.invite.room, s.invite.secret, color_char(s.setup.host_color), s.setup.time_control.base.count(),
        s.setup.time_control.increment.count(), moves, OutcomeNames[static_cast<std::size_t>(s.result.outcome)],
        EndingNames[static_cast<std::size_t>(s.result.ending)], s.clock_started, s.white.count(), s.black.count(),
        color_char(s.active), s.running, s.deadline_ms, s.seq);
}

std::optional<HostSave> decode_save(std::string_view text) {
    const auto doc = parse_json(text);
    if (!doc || !doc->is_object() || (*doc)["v"].integer() != 1) return std::nullopt;
    const Json& j = *doc;
    const auto host = color_of(j["host"]), turn = color_of(j["turn"]);
    const auto base = whole(j["base"], 0, MaxMillis), inc = whole(j["inc"], 0, MaxMillis);
    const auto w = whole(j["w"], 0, MaxMillis), b = whole(j["b"], 0, MaxMillis);
    const auto deadline = whole(j["deadline"], 0, 9e15), seq = whole(j["seq"], 0, 9e15);
    const auto outcome = index_of(OutcomeNames, j["outcome"]), ending = index_of(EndingNames, j["ending"]);
    if (!j["room"].is_string() || !j["secret"].is_string() || !host || !turn || !base || !inc || !w || !b || !deadline
        || !seq || !outcome || !ending || !j["moves"].is_array() || !j["started"].is_bool() || !j["run"].is_bool())
        return std::nullopt;
    HostSave s;
    s.invite = {j["room"].string(), j["secret"].string()};
    s.setup = {*host, {Millis(static_cast<std::int64_t>(*base)), Millis(static_cast<std::int64_t>(*inc))}};
    for (const Json& m : j["moves"].items()) {
        if (!m.is_string()) return std::nullopt;
        s.moves.push_back(m.string());
    }
    s.result = {static_cast<Outcome>(*outcome), static_cast<Ending>(*ending)};
    s.clock_started = j["started"].boolean();
    s.white = Millis(static_cast<std::int64_t>(*w));
    s.black = Millis(static_cast<std::int64_t>(*b));
    s.active = *turn;
    s.running = j["run"].boolean();
    s.deadline_ms = static_cast<std::int64_t>(*deadline);
    s.seq = static_cast<std::uint64_t>(*seq);
    return s;
}

std::string encode(const Message& msg, const Invite& invite, const MacFn& mac) {
    const std::string body = std::format(R"({{"v":1,"room":"{}","role":"{}","seq":{},{}}})", invite.room,
                                         role_name(msg.from), msg.seq,
                                         std::visit([](const auto& p) { return payload_json(p); }, msg.payload));
    return body + "\n" + hex(mac(invite.secret, body));
}

std::optional<Message> decode(std::string_view wire, const Invite& invite, const MacFn& mac) {
    const auto nl = wire.rfind('\n');
    if (wire.size() > MaxWire || nl == std::string_view::npos) return std::nullopt;
    const std::string_view body = wire.substr(0, nl);
    if (!same(wire.substr(nl + 1), hex(mac(invite.secret, body)))) return std::nullopt;

    // Authentic from here on; still check everything, a bug on the other
    // side mustn't crash this one.
    const auto doc = parse_json(body);
    if (!doc || !doc->is_object()) return std::nullopt;
    const Json& j = *doc;
    const std::string role = j["role"].string();
    const auto seq = whole(j["seq"], 1, 9e15);
    if (j["v"].integer() != 1 || j["room"].string() != invite.room || (role != "host" && role != "guest") || !seq)
        return std::nullopt;
    Message msg{role == "host" ? Role::Host : Role::Guest, static_cast<std::uint64_t>(*seq), Hello{}};
    auto payload = parse_payload(j, msg.from);
    if (!payload) return std::nullopt;
    msg.payload = std::move(*payload);
    return msg;
}

}  // namespace chess::online
