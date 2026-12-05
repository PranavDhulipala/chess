// Track 12: protocol schema evolution (docs/api/ADR-0005-protocol-evolution.md).
//
// Version 2 added Move.trace_id and MovePlayed.san. Every combination must
// keep working, in both codecs:
//
//              old server (v1)       new server (v2)
//   old client     v1 (track 8)          v1: the server speaks down
//   new client     v1: the client falls  v2
//                  back after an error
//
// "Old" is played two ways: by the codec with max_version 1 (it rejects a v2
// payload exactly like the track 8 decoder, which only knew version 1), and
// by a server/client configured to speak only version 1.

#include "net_test_support.hpp"

#include <nlohmann/json.hpp>

namespace chess::net::test {
namespace {

constexpr std::uint32_t V1 = 1;
constexpr std::uint32_t V2 = 2;

Move v2_move() { return Move{7, "e2e4", "key-1", "4bf92f3577b34da6a3ce929d0e0e4736"}; }
MovePlayed v2_move_played() { return MovePlayed{7, 1, "g1f3", "fen", "*", "Nf3"}; }

// --- The binary codec ----------------------------------------------------------

TEST(ProtocolEvolution, BinaryV1PayloadIsExactlyTheTrack8Bytes) {
    // A v1 peer must receive the bytes it always did: no new field, version byte 1.
    const std::string v1 = encode_binary(Envelope{3, v2_move()}, V1);
    EXPECT_EQ(payload_version(v1), V1);
    // The same message without the new field, as track 8 wrote it.
    Move old = v2_move();
    old.trace_id.clear();
    const std::string v2_without_field = encode_binary(Envelope{3, old}, V2);
    EXPECT_GT(v2_without_field.size(), v1.size());  // v2 adds the (empty) string, length prefix and all
    EXPECT_EQ(v1.substr(1), v2_without_field.substr(1, v1.size() - 1));  // same fields, same order
}

TEST(ProtocolEvolution, BinaryNewReaderReadsOldPayloads) {
    // old sender -> new receiver: missing fields take their defaults.
    auto decoded = decode_binary(encode_binary(Envelope{3, v2_move()}, V1));
    ASSERT_TRUE(decoded) << decoded.error();
    const auto& m = std::get<Move>(decoded->body);
    EXPECT_EQ(m.uci, "e2e4");
    EXPECT_EQ(m.key, "key-1");
    EXPECT_EQ(m.trace_id, "");

    auto played = decode_binary(encode_binary(Envelope{0, v2_move_played()}, V1));
    ASSERT_TRUE(played) << played.error();
    EXPECT_EQ(std::get<MovePlayed>(played->body).san, "");
    EXPECT_EQ(std::get<MovePlayed>(played->body).fen, "fen");
}

TEST(ProtocolEvolution, BinaryOldReaderReadsV1AndRefusesV2) {
    // new sender -> old receiver: that is why the version is negotiated. A
    // v2 payload is refused cleanly (an error, not garbage)...
    EXPECT_FALSE(decode_binary(encode_binary(Envelope{3, v2_move()}, V2), V1));
    // ...and what a new sender sends after agreeing on v1 decodes fine.
    auto decoded = decode_binary(encode_binary(Envelope{3, v2_move()}, V1), V1);
    ASSERT_TRUE(decoded) << decoded.error();
    EXPECT_EQ(std::get<Move>(decoded->body).uci, "e2e4");
}

TEST(ProtocolEvolution, BinaryV2RoundTripKeepsTheNewFields) {
    auto m = decode_binary(encode_binary(Envelope{3, v2_move()}, V2));
    ASSERT_TRUE(m) << m.error();
    EXPECT_EQ(std::get<Move>(m->body), v2_move());
    auto p = decode_binary(encode_binary(Envelope{0, v2_move_played()}, V2));
    ASSERT_TRUE(p) << p.error();
    EXPECT_EQ(std::get<MovePlayed>(p->body), v2_move_played());
}

TEST(ProtocolEvolution, BinaryRejectsVersionsOutsideTheRange) {
    std::string bytes = encode_binary(Envelope{1, Ping{1}}, V1);
    bytes[0] = 0;
    EXPECT_FALSE(decode_binary(bytes));
    bytes[0] = static_cast<char>(ProtocolVersion + 1);
    EXPECT_FALSE(decode_binary(bytes));
}

// --- The JSON codec ------------------------------------------------------------

TEST(ProtocolEvolution, JsonV1HasNoNewFields) {
    const auto j = nlohmann::json::parse(encode_json(Envelope{0, v2_move_played()}, V1));
    EXPECT_EQ(j["v"], 1);
    EXPECT_FALSE(j.contains("san"));
    const auto j2 = nlohmann::json::parse(encode_json(Envelope{0, v2_move_played()}, V2));
    EXPECT_EQ(j2["v"], 2);
    EXPECT_EQ(j2["san"], "Nf3");
}

TEST(ProtocolEvolution, JsonNewReaderReadsOldMessages) {
    auto decoded = decode_json(R"({"v":1,"type":"move_played","game_id":7,"ply":1,"uci":"g1f3","fen":"fen","result":"*"})");
    ASSERT_TRUE(decoded) << decoded.error();
    EXPECT_EQ(std::get<MovePlayed>(decoded->body).san, "");
    EXPECT_EQ(std::get<MovePlayed>(decoded->body).uci, "g1f3");
}

TEST(ProtocolEvolution, JsonOldReaderRefusesV2AndReadsV1) {
    EXPECT_FALSE(decode_json(encode_json(Envelope{0, v2_move_played()}, V2), V1));
    auto decoded = decode_json(encode_json(Envelope{0, v2_move_played()}, V1), V1);
    ASSERT_TRUE(decoded) << decoded.error();
    EXPECT_EQ(std::get<MovePlayed>(decoded->body).uci, "g1f3");
}

TEST(ProtocolEvolution, JsonIgnoresFieldsItDoesNotKnow) {
    // A tolerant reader: a v2 field in a v1 message (or a field from the
    // future) is skipped, not an error, and not read into v1 data.
    auto decoded = decode_json(R"({"v":1,"type":"move","game_id":7,"uci":"e2e4","key":"k","trace_id":"abc","future":[1,2]})");
    ASSERT_TRUE(decoded) << decoded.error();
    const auto& m = std::get<Move>(decoded->body);
    EXPECT_EQ(m.uci, "e2e4");
    EXPECT_EQ(m.trace_id, "");  // not a v1 field
}

TEST(ProtocolEvolution, JsonV2RoundTrip) {
    auto decoded = decode_json(encode_json(Envelope{3, v2_move()}, V2));
    ASSERT_TRUE(decoded) << decoded.error();
    EXPECT_EQ(std::get<Move>(decoded->body), v2_move());
}

// --- End to end ----------------------------------------------------------------

ServerOptions old_server() {
    ServerOptions o;
    o.max_protocol_version = 1;  // speaks only v1...
    o.negotiate_down = false;    // ...and refuses anything else, like the track 8 server
    return o;
}

// Plays 1. f3 and returns what the opponent saw.
std::optional<MovePlayed> play_one_move(TestServer& ts, ClientOptions white_options, ClientOptions black_options) {
    auto white = ts.login("white", std::move(white_options));
    auto black = ts.login("black", std::move(black_options));
    const GameNo game = start_game(*white, *black, "white", "black");
    if (game == 0) return std::nullopt;
    auto ok = white->move(game, "f2f3");
    EXPECT_TRUE(ok) << (ok ? "" : ok.error().message);
    return black->wait_for<MovePlayed>(5s);
}

TEST(ProtocolEvolution, NewClientNewServerSpeakV2) {
    TestServer ts;
    auto c = ts.login("someone");
    EXPECT_EQ(c->protocol_version(), 2u);
    auto played = play_one_move(ts, ts.client_options(), ts.client_options());
    ASSERT_TRUE(played);
    EXPECT_EQ(played->uci, "f2f3");
    EXPECT_EQ(played->san, "f3");  // the v2 field arrives
}

TEST(ProtocolEvolution, OldClientNewServerSpeakV1) {
    TestServer ts;
    auto old = ts.client_options();
    old.protocol_version = 1;
    auto c = ts.login("someone", old);
    EXPECT_EQ(c->protocol_version(), 1u);
    auto played = play_one_move(ts, old, old);
    ASSERT_TRUE(played);
    EXPECT_EQ(played->uci, "f2f3");
    EXPECT_EQ(played->san, "");  // not sent to a v1 client
}

TEST(ProtocolEvolution, MixedClientsEachGetTheirVersion) {
    TestServer ts;
    auto old = ts.client_options();
    old.protocol_version = 1;
    auto white = ts.login("white", old);
    auto black = ts.login("black");
    const GameNo game = start_game(*white, *black, "white", "black");
    ASSERT_TRUE(white->move(game, "g1f3"));
    auto to_new = black->wait_for<MovePlayed>(5s);
    auto to_old = white->wait_for<MovePlayed>(5s);
    ASSERT_TRUE(to_new && to_old);
    EXPECT_EQ(to_new->san, "Nf3");
    EXPECT_EQ(to_old->san, "");
}

TEST(ProtocolEvolution, NewClientFallsBackToAnOldServer) {
    TestServer ts(old_server());
    auto c = ts.login("someone");
    EXPECT_EQ(c->protocol_version(), 1u);  // offered 2, refused, retried with 1
    auto played = play_one_move(ts, ts.client_options(), ts.client_options());
    ASSERT_TRUE(played);
    EXPECT_EQ(played->uci, "f2f3");
    EXPECT_EQ(played->san, "");
}

TEST(ProtocolEvolution, OldServerRefusesV2Hello) {
    // What the fallback reacts to: the v1 server's answer to a v2 Hello.
    TestServer ts(old_server());
    RawConnection raw(ts.server->port());
    ASSERT_FALSE(raw.send_bytes(encode_frame(encode_binary(Envelope{1, Hello{2, "new"}}, V1))));
    auto reply = raw.receive();
    ASSERT_TRUE(reply);
    EXPECT_EQ(std::get<Error>(reply->body).error_code(), ErrorCode::UnsupportedVersion);
}

TEST(ProtocolEvolution, AV1ClientOnlyEverReceivesV1Frames) {
    // A strict v1 decoder (max_version 1) must understand every frame the new
    // server sends to a client that said Hello{1}.
    TestServer ts;
    RawConnection raw(ts.server->port());
    ASSERT_FALSE(raw.send_bytes(encode_frame(encode_binary(Envelope{1, Hello{1, "old"}}, V1))));
    ASSERT_FALSE(raw.send_bytes(encode_frame(encode_binary(Envelope{2, Ping{42}}, V1))));
    for (int i = 0; i < 2; ++i) {
        std::optional<std::string> frame;
        while (!(frame = raw.decoder().next())) {
            auto bytes = raw.read_some(5s);
            ASSERT_TRUE(bytes && !bytes->empty());
            raw.decoder().feed(*bytes);
        }
        EXPECT_EQ(payload_version(*frame), V1);
        auto env = decode_binary(*frame, V1);
        ASSERT_TRUE(env) << env.error();
        if (i == 0) {
            EXPECT_EQ(std::get<Welcome>(env->body).version, 1u);
        }
        if (i == 1) {
            EXPECT_EQ(std::get<Pong>(env->body).nonce, 42u);
        }
    }
}

TEST(ProtocolEvolution, FlagTurnsV2OffAtRuntime) {
    ops::FeatureFlags flags;
    ServerOptions o;
    o.flags = &flags;
    TestServer ts(o);
    EXPECT_EQ(ts.login("a")->protocol_version(), 2u);
    flags.set("protocol.v2", "false");  // the kill switch: new connections get v1
    EXPECT_EQ(ts.login("b")->protocol_version(), 1u);
}

}  // namespace
}  // namespace chess::net::test
