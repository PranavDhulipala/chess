// Track 8: framing, the binary and JSON codecs, HTTP and WebSocket parsing.
// Everything here is pure logic: no sockets.

#include <gtest/gtest.h>

#include <random>
#include <string>
#include <vector>

#include "net/codec.hpp"
#include "net/frame.hpp"
#include "net/http.hpp"
#ifdef CHESSCPP_HAS_PROTOBUF
#include "net/proto_codec.hpp"
#endif

namespace chess::net {
namespace {

// One of every message, with non-default values.
std::vector<Envelope> sample_messages() {
    return {
        {1, Hello{1, "chess_client 0.2"}},
        {2, Welcome{1, "chess_server"}},
        {3, Register{"alice", "s3cret!"}},
        {4, Login{"alice", "s3cret!"}},
        {5, LoginOk{"alice", std::string(64, 'a'), 3600}},
        {6, Resume{std::string(64, 'f')}},
        {7, Ok{}},
        {8, make_error(ErrorCode::NotYourTurn, "it is not your turn")},
        {9, Challenge{"bob"}},
        {0, GameState{42, "alice", "bob", "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1", {"e2e4"}, "*"}},
        {10, Move{42, "e7e8q", "k-123"}},
        {10, MoveOk{42, 17, "8/8/8/8/8/8/8/8 w - - 0 1", true}},
        {0, MovePlayed{42, 3, "g1f3", "fen", "*"}},
        {11, Resign{42}},
        {0, GameOver{42, "0-1", "checkmate", -7}},
        {12, Ping{0xFFFFFFFFFFFFFFFFull}},
        {12, Pong{1}},
    };
}

// --- framing -----------------------------------------------------------------

TEST(NetFrame, RoundTrip) {
    FrameDecoder d;
    d.feed(encode_frame("hello"));
    auto f = d.next();
    ASSERT_TRUE(f);
    EXPECT_EQ(*f, "hello");
    EXPECT_FALSE(d.next());
    EXPECT_EQ(d.buffered(), 0u);
}

TEST(NetFrame, HeaderIsBigEndianLength) {
    const std::string f = encode_frame(std::string(258, 'x'));
    ASSERT_EQ(f.size(), 262u);
    EXPECT_EQ(f.substr(0, 4), std::string("\0\0\x01\x02", 4));
}

TEST(NetFrame, PartialReadsByteByByte) {
    // TCP may deliver any split: one byte at a time is the worst case.
    std::string stream = encode_frame("first") + encode_frame("") + encode_frame(std::string(1000, 'z'));
    FrameDecoder d;
    std::vector<std::string> frames;
    for (const char c : stream) {
        d.feed(std::string_view(&c, 1));
        while (auto f = d.next()) frames.push_back(*f);
    }
    ASSERT_EQ(frames.size(), 3u);
    EXPECT_EQ(frames[0], "first");
    EXPECT_EQ(frames[1], "");
    EXPECT_EQ(frames[2], std::string(1000, 'z'));
}

TEST(NetFrame, ManyFramesInOneRead) {
    std::string stream;
    for (int i = 0; i < 100; ++i) stream += encode_frame(std::to_string(i));
    FrameDecoder d;
    d.feed(stream);
    for (int i = 0; i < 100; ++i) {
        auto f = d.next();
        ASSERT_TRUE(f);
        EXPECT_EQ(*f, std::to_string(i));
    }
    EXPECT_FALSE(d.next());
}

TEST(NetFrame, RandomSplitsReassemble) {
    std::mt19937 rng(7);
    std::string stream;
    std::vector<std::string> sent;
    for (int i = 0; i < 200; ++i) {
        sent.push_back(std::string(rng() % 300, static_cast<char>('a' + i % 26)));
        stream += encode_frame(sent.back());
    }
    FrameDecoder d;
    std::vector<std::string> got;
    for (std::size_t pos = 0; pos < stream.size();) {
        const std::size_t n = std::min<std::size_t>(1 + rng() % 700, stream.size() - pos);
        d.feed(std::string_view(stream).substr(pos, n));
        pos += n;
        while (auto f = d.next()) got.push_back(*f);
    }
    EXPECT_EQ(got, sent);
}

TEST(NetFrame, OversizedFrameFailsBeforeBuffering) {
    FrameDecoder d(1024);
    d.feed(std::string("\x7F\xFF\xFF\xFF", 4));  // "2 GB are coming"
    EXPECT_FALSE(d.next());
    EXPECT_TRUE(d.failed());
    EXPECT_NE(d.error().find("exceeds"), std::string::npos);
    d.feed("more");  // ignored once failed
    EXPECT_FALSE(d.next());
}

TEST(NetFrame, ExactlyMaxSizeIsAccepted) {
    FrameDecoder d(16);
    d.feed(encode_frame(std::string(16, 'x')));
    EXPECT_TRUE(d.next());
    d.feed(encode_frame(std::string(17, 'x')));
    EXPECT_FALSE(d.next());
    EXPECT_TRUE(d.failed());
}

// --- varints -----------------------------------------------------------------

TEST(NetVarint, EdgeValuesRoundTrip) {
    for (const std::uint64_t v : {0ull, 1ull, 127ull, 128ull, 300ull, 16383ull, 16384ull, 0xFFFFFFFFull, 0xFFFFFFFFFFFFFFFFull}) {
        std::string s;
        put_varint(s, v);
        BinaryReader r(s);
        std::uint64_t out = 0;
        ASSERT_TRUE(r.read_varint(out)) << v;
        EXPECT_EQ(out, v);
        EXPECT_TRUE(r.at_end());
    }
    std::string s;
    put_varint(s, 300);
    EXPECT_EQ(s, "\xAC\x02");
}

TEST(NetVarint, TruncatedAndOverlongFail) {
    std::uint64_t v = 0;
    BinaryReader truncated(std::string_view("\x80\x80", 2));
    EXPECT_FALSE(truncated.read_varint(v));
    EXPECT_FALSE(truncated.error().empty());

    // The reader only views its input: keep the bytes alive.
    const std::string overlong_bytes = std::string(11, '\x80') + '\x01';
    BinaryReader overlong(overlong_bytes);
    EXPECT_FALSE(overlong.read_varint(v));

    const std::string overflow_bytes = std::string(9, '\xFF') + '\x02';  // bit 64 set
    BinaryReader overflow(overflow_bytes);
    EXPECT_FALSE(overflow.read_varint(v));
}

// --- codecs ------------------------------------------------------------------

TEST(NetCodec, BinaryRoundTripsEveryMessage) {
    for (const auto& e : sample_messages()) {
        const auto bytes = encode_binary(e);
        auto back = decode_binary(bytes);
        ASSERT_TRUE(back) << type_name(e.body) << ": " << back.error();
        EXPECT_EQ(*back, e) << type_name(e.body);
    }
}

TEST(NetCodec, JsonRoundTripsEveryMessage) {
    for (const auto& e : sample_messages()) {
        const auto text = encode_json(e);
        auto back = decode_json(text);
        ASSERT_TRUE(back) << text << ": " << back.error();
        EXPECT_EQ(*back, e) << text;
    }
}

TEST(NetCodec, JsonIsReadable) {
    const auto text = encode_json(Envelope{7, Move{3, "e2e4", "k1"}});
    EXPECT_NE(text.find(R"("type":"move")"), std::string::npos) << text;
    EXPECT_NE(text.find(R"("uci":"e2e4")"), std::string::npos) << text;
    EXPECT_NE(text.find(R"("id":7)"), std::string::npos) << text;
}

TEST(NetCodec, JsonToleratesMissingAndExtraFields) {
    // A newer peer may add fields; an older one may omit them.
    auto e = decode_json(R"({"v":1,"type":"move","id":5,"game_id":9,"uci":"e2e4","future_field":true})");
    ASSERT_TRUE(e) << e.error();
    const auto& m = std::get<Move>(e->body);
    EXPECT_EQ(m.game_id, 9u);
    EXPECT_EQ(m.key, "");
}

TEST(NetCodec, BinaryIsSmallerThanJson) {
    std::size_t binary = 0, json = 0;
    for (const auto& e : sample_messages()) {
        binary += encode_binary(e).size();
        json += encode_json(e).size();
    }
    std::cout << "[ sizes    ] all sample messages: binary " << binary << " B, JSON " << json << " B\n";
    EXPECT_LT(binary * 2, json);
    // A move: what a game sends most.
    EXPECT_LE(encode_binary(Envelope{10, Move{42, "e2e4", "k1"}}).size(), 14u);
}

TEST(NetCodec, BinaryRejectsBadHeaders) {
    std::string good = encode_binary(Envelope{1, Ping{5}});
    std::string wrong_version = good;
    wrong_version[0] = 99;  // track 12: 2 is a valid version now
    EXPECT_FALSE(decode_binary(wrong_version));
    std::string unknown_type = good;
    unknown_type[1] = 99;
    EXPECT_FALSE(decode_binary(unknown_type));
    unknown_type[1] = 0;
    EXPECT_FALSE(decode_binary(unknown_type));
    EXPECT_FALSE(decode_binary(""));
    EXPECT_FALSE(decode_binary(good + "x"));  // trailing bytes
}

TEST(NetCodec, BinaryRejectsLyingLengths) {
    std::string bytes = {static_cast<char>(ProtocolVersion), static_cast<char>(Login::id), 1};
    put_varint(bytes, 1'000'000'000);  // "a 1 GB user name follows"
    bytes += "abc";
    auto r = decode_binary(bytes);
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().find("exceeds"), std::string::npos) << r.error();

    std::string list = {static_cast<char>(ProtocolVersion), static_cast<char>(GameState::id), 0, 1, 0, 0, 0};
    put_varint(list, 0xFFFFFFFFFFull);  // a huge move count
    EXPECT_FALSE(decode_binary(list));
}

TEST(NetCodec, BinaryRejectsBadBool) {
    std::string bytes = encode_binary(Envelope{1, MoveOk{1, 1, "f", false}});
    bytes.back() = 2;
    EXPECT_FALSE(decode_binary(bytes));
}

TEST(NetCodec, EveryTruncationFailsCleanly) {
    for (const auto& e : sample_messages()) {
        const auto bytes = encode_binary(e);
        for (std::size_t n = 0; n < bytes.size(); ++n) {
            EXPECT_FALSE(decode_binary(std::string_view(bytes).substr(0, n))) << type_name(e.body) << " cut at " << n;
        }
    }
}

TEST(NetCodec, FuzzRandomBytesNeverCrash) {
    // Not a real fuzzer (track 3 brings libFuzzer), but the same idea: hostile
    // input must give an error value, never a crash, hang or huge allocation.
    std::mt19937 rng(12345);
    int decoded = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string bytes(rng() % 64, '\0');
        for (auto& c : bytes) c = static_cast<char>(rng());
        if (rng() % 2 && bytes.size() >= 2) {  // half the time, a plausible header
            bytes[0] = static_cast<char>(ProtocolVersion);
            bytes[1] = static_cast<char>(1 + rng() % 17);
        }
        if (decode_binary(bytes)) ++decoded;
        (void)decode_json(bytes);
    }
    std::cout << "[ fuzz     ] " << decoded << " of 20000 random inputs happened to be valid messages\n";
}

TEST(NetCodec, FuzzMutatedMessagesNeverCrash) {
    std::mt19937 rng(99);
    const auto samples = sample_messages();
    for (int i = 0; i < 20000; ++i) {
        std::string bytes = encode_binary(samples[rng() % samples.size()]);
        const int flips = 1 + static_cast<int>(rng() % 3);
        for (int f = 0; f < flips; ++f) bytes[rng() % bytes.size()] = static_cast<char>(rng());
        if (auto e = decode_binary(bytes)) {
            // Whatever decodes must survive a round trip.
            auto again = decode_binary(encode_binary(*e));
            ASSERT_TRUE(again);
            EXPECT_EQ(*again, *e);
        }
        std::string json = encode_json(samples[rng() % samples.size()]);
        json[rng() % json.size()] = static_cast<char>(rng());
        (void)decode_json(json);
    }
}

TEST(NetCodec, JsonRejectsMalformedInput) {
    EXPECT_FALSE(decode_json("not json"));
    EXPECT_FALSE(decode_json("[1,2,3]"));
    EXPECT_FALSE(decode_json(R"({"type":"ping","nonce":1})"));                  // no version
    EXPECT_FALSE(decode_json(R"({"v":99,"type":"ping","nonce":1})"));           // wrong version
    EXPECT_FALSE(decode_json(R"({"v":1,"type":"teleport"})"));                  // unknown type
    EXPECT_FALSE(decode_json(R"({"v":1,"type":"ping","nonce":"one"})"));        // wrong type
    EXPECT_FALSE(decode_json(R"({"v":1,"type":"ping","nonce":-1})"));           // negative unsigned
    EXPECT_FALSE(decode_json(R"({"v":1,"type":"hello","version":4294967296})"));  // > u32
    EXPECT_FALSE(decode_json(R"({"v":1,"type":"game_state","moves":[1]})"));
}

#ifdef CHESSCPP_HAS_PROTOBUF
TEST(NetCodec, ProtobufRoundTripsEveryMessage) {
    for (const auto& e : sample_messages()) {
        const auto bytes = encode_protobuf(e);
        auto back = decode_protobuf(bytes);
        ASSERT_TRUE(back) << type_name(e.body) << ": " << back.error();
        EXPECT_EQ(*back, e) << type_name(e.body);
    }
    EXPECT_FALSE(decode_protobuf("\xFF\xFF\xFF garbage"));
}

TEST(NetCodec, ThreeCodecsCompared) {
    std::size_t binary = 0, json = 0, proto = 0;
    for (const auto& e : sample_messages()) {
        binary += encode_binary(e).size();
        json += encode_json(e).size();
        proto += encode_protobuf(e).size();
    }
    std::cout << "[ sizes    ] binary " << binary << " B, protobuf " << proto << " B, JSON " << json << " B\n";
    EXPECT_LT(proto, json);
}
#endif

// --- HTTP and WebSocket ------------------------------------------------------

TEST(NetHttp, ParsesARequest) {
    auto r = parse_http_request("GET /api/games?limit=5&offset=10 HTTP/1.1\r\nHost: x\r\nConnection: Keep-Alive\r\n"
                                "X-Thing:  spaced value  \r\n\r\n");
    ASSERT_TRUE(r) << r.error();
    EXPECT_EQ(r->method, "GET");
    EXPECT_EQ(r->path(), "/api/games");
    EXPECT_EQ(r->query("limit"), "5");
    EXPECT_EQ(r->query("offset"), "10");
    EXPECT_FALSE(r->query("nope"));
    EXPECT_EQ(r->header("x-thing"), "spaced value");
    EXPECT_TRUE(r->keep_alive());
    EXPECT_FALSE(r->is_websocket_upgrade());
}

TEST(NetHttp, RejectsMalformedRequests) {
    EXPECT_FALSE(parse_http_request("GET / HTTP/1.1\r\n"));              // incomplete
    EXPECT_FALSE(parse_http_request("GET\r\n\r\n"));                    // no target
    EXPECT_FALSE(parse_http_request("GET / SPDY/3\r\n\r\n"));           // version
    EXPECT_FALSE(parse_http_request("GET / HTTP/1.1\r\nNoColon\r\n\r\n"));
    EXPECT_FALSE(parse_http_request("GET / HTTP/1.1\r\nBad Name: x\r\n\r\n"));
    EXPECT_FALSE(parse_http_request("GET example.com HTTP/1.1\r\n\r\n"));
}

TEST(NetHttp, ConnectionCloseAndHttp10) {
    auto close = parse_http_request("GET / HTTP/1.1\r\nConnection: close\r\n\r\n");
    ASSERT_TRUE(close);
    EXPECT_FALSE(close->keep_alive());
    auto old = parse_http_request("GET / HTTP/1.0\r\n\r\n");
    ASSERT_TRUE(old);
    EXPECT_FALSE(old->keep_alive());
}

TEST(NetHttp, ResponseRoundTrip) {
    const auto text = http_response(404, "application/json", R"({"error":"x"})", false);
    auto r = parse_http_response(text);
    ASSERT_TRUE(r) << r.error();
    EXPECT_EQ(r->status, 404);
    EXPECT_EQ(r->body, R"({"error":"x"})");
    EXPECT_NE(text.find("Content-Length: 13\r\n"), std::string::npos);
}

TEST(NetWebSocket, AcceptKeyMatchesRfc6455Example) {
    // The example from RFC 6455, section 1.3.
    EXPECT_EQ(websocket_accept("dGhlIHNhbXBsZSBub25jZQ=="), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
}

TEST(NetWebSocket, Base64) {
    EXPECT_EQ(base64_encode(""), "");
    EXPECT_EQ(base64_encode("f"), "Zg==");
    EXPECT_EQ(base64_encode("fo"), "Zm8=");
    EXPECT_EQ(base64_encode("foo"), "Zm9v");
    EXPECT_EQ(base64_encode("foobar"), "Zm9vYmFy");
}

TEST(NetWebSocket, UpgradeRequestIsRecognised) {
    auto r = parse_http_request("GET /ws/games/1 HTTP/1.1\r\nHost: x\r\nUpgrade: WebSocket\r\nConnection: keep-alive, Upgrade\r\n"
                                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
    ASSERT_TRUE(r);
    EXPECT_TRUE(r->is_websocket_upgrade());
}

TEST(NetWebSocket, FramesRoundTripMaskedAndUnmasked) {
    for (const std::size_t size : {0u, 5u, 125u, 126u, 1000u, 65535u, 70000u}) {
        const std::string payload(size, 'p');
        WsDecoder server(/*expect_masked=*/true, 1 << 20);
        server.feed(ws_encode(WsOpcode::Text, payload, std::array<std::uint8_t, 4>{1, 2, 3, 4}));
        auto f = server.next();
        ASSERT_TRUE(f && *f) << size;
        EXPECT_EQ((*f)->payload, payload);
        EXPECT_EQ((*f)->opcode, WsOpcode::Text);

        WsDecoder client(/*expect_masked=*/false, 1 << 20);
        client.feed(ws_encode(WsOpcode::Binary, payload));
        auto g = client.next();
        ASSERT_TRUE(g && *g) << size;
        EXPECT_EQ((*g)->payload, payload);
    }
}

TEST(NetWebSocket, PartialFramesWait) {
    const std::string frame = ws_encode(WsOpcode::Ping, "hi", std::array<std::uint8_t, 4>{9, 9, 9, 9});
    WsDecoder d(true);
    for (std::size_t i = 0; i + 1 < frame.size(); ++i) {
        d.feed(frame.substr(i, 1));
        auto f = d.next();
        ASSERT_TRUE(f);
        EXPECT_FALSE(*f) << i;
    }
    d.feed(frame.substr(frame.size() - 1));
    auto f = d.next();
    ASSERT_TRUE(f && *f);
    EXPECT_EQ((*f)->opcode, WsOpcode::Ping);
    EXPECT_EQ((*f)->payload, "hi");
}

TEST(NetWebSocket, ProtocolViolationsAreErrors) {
    WsDecoder server(true);
    server.feed(ws_encode(WsOpcode::Text, "unmasked from a client"));
    EXPECT_FALSE(server.next());

    WsDecoder client(false);
    client.feed(ws_encode(WsOpcode::Text, "masked from a server", std::array<std::uint8_t, 4>{1, 1, 1, 1}));
    EXPECT_FALSE(client.next());

    WsDecoder big_ping(false);
    big_ping.feed(ws_encode(WsOpcode::Ping, std::string(126, 'x')));  // control frames are <= 125 bytes
    EXPECT_FALSE(big_ping.next());

    WsDecoder too_big(false, 100);
    too_big.feed(ws_encode(WsOpcode::Text, std::string(101, 'x')));
    EXPECT_FALSE(too_big.next());

    WsDecoder reserved(false);
    reserved.feed(std::string("\xC1\x00", 2));  // RSV1 set
    EXPECT_FALSE(reserved.next());
}

}  // namespace
}  // namespace chess::net
