// Track 8: the server and the client library, end to end over loopback.
// Every test starts its own in-process server on 127.0.0.1 with a port the
// OS picks, so tests can run in parallel.

#include "net_test_support.hpp"

#include <atomic>
#include <thread>

#include <nlohmann/json.hpp>

namespace chess::net::test {
namespace {

std::vector<std::pair<char, std::string>> fools_mate() {
    return {{'w', "f2f3"}, {'b', "e7e5"}, {'w', "g2g4"}, {'b', "d8h4"}};
}

TEST(NetServer, TwoClientsPlayAFullGame) {
    TestServer ts;
    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    EXPECT_EQ(alice->server_name(), "chess_server");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    ASSERT_NE(game, 0u);

    std::uint32_t ply = 0;
    for (const auto& [side, uci] : fools_mate()) {
        ChessClient& mover = side == 'w' ? *alice : *bob;
        ChessClient& other = side == 'w' ? *bob : *alice;
        auto ok = mover.move(game, uci);
        ASSERT_TRUE(ok) << uci << ": " << ok.error().message;
        EXPECT_EQ(ok->ply, ++ply);
        // Both players get MovePlayed (the mover may have other sessions open).
        auto echo = mover.wait_for<MovePlayed>(5s);
        ASSERT_TRUE(echo) << uci;
        EXPECT_EQ(echo->ply, ply);
        auto seen = other.wait_for<MovePlayed>(5s);  // the opponent hears about it
        ASSERT_TRUE(seen) << uci;
        EXPECT_EQ(seen->uci, uci);
        EXPECT_EQ(seen->fen, ok->fen);
    }
    auto a = alice->wait_for<GameOver>(5s);
    auto b = bob->wait_for<GameOver>(5s);
    ASSERT_TRUE(a && b);
    EXPECT_EQ(a->result, "0-1");
    EXPECT_EQ(a->reason, "checkmate");
    EXPECT_EQ(a->archive_id, b->archive_id);
    ASSERT_GT(a->archive_id, 0);

    // The game is in the database, and the REST API serves it.
    auto stored = http_get("127.0.0.1", ts.port(), "/api/games/" + std::to_string(a->archive_id));
    ASSERT_TRUE(stored) << stored.error().message;
    EXPECT_EQ(stored->status, 200);
    const auto json = nlohmann::json::parse(stored->body);
    EXPECT_EQ(json["white"], "alice");
    EXPECT_EQ(json["moves"], nlohmann::json({"f2f3", "e7e5", "g2g4", "d8h4"}));
}

TEST(NetServer, AuthFailures) {
    TestServer ts;
    auto c = ChessClient::connect(ts.client_options());
    ASSERT_TRUE(c);
    ChessClient& client = **c;
    ASSERT_TRUE(client.register_user("alice", "right-pw"));
    auto dup = client.register_user("alice", "x-other");
    ASSERT_FALSE(dup);
    EXPECT_EQ(dup.error().code, ErrorCode::UserExists);
    auto wrong = client.login("alice", "wrong-pw");
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().kind, ClientErrorKind::Server);
    EXPECT_EQ(wrong.error().code, ErrorCode::AuthFailed);
    // Not logged in: no playing.
    auto challenge = client.challenge("bob");
    ASSERT_FALSE(challenge);
    EXPECT_EQ(challenge.error().code, ErrorCode::NotAuthenticated);
    auto move = client.move(1, "e2e4");
    ASSERT_FALSE(move);
    EXPECT_EQ(move.error().code, ErrorCode::NotAuthenticated);
    EXPECT_TRUE(client.login("alice", "right-pw"));
}

TEST(NetServer, IllegalAndOutOfTurnMovesAreRejected) {
    TestServer ts;
    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    auto carol = ts.login("carol");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    EXPECT_EQ(bob->move(game, "e7e5").error().code, ErrorCode::NotYourTurn);
    EXPECT_EQ(carol->move(game, "e2e4").error().code, ErrorCode::NotYourGame);
    EXPECT_EQ(alice->move(game, "e2e5").error().code, ErrorCode::IllegalMove);
    EXPECT_EQ(alice->move(game + 100, "e2e4").error().code, ErrorCode::NoSuchGame);
    EXPECT_TRUE(alice->move(game, "e2e4"));
    EXPECT_EQ(alice->move(game, "d2d4").error().code, ErrorCode::NotYourTurn);
}

TEST(NetServer, DuplicateMoveWithSameKeyIsPlayedOnce) {
    TestServer ts;
    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    auto first = alice->move(game, "e2e4", "move-1");
    auto again = alice->move(game, "e2e4", "move-1");
    ASSERT_TRUE(first && again);
    EXPECT_FALSE(first->duplicate);
    EXPECT_TRUE(again->duplicate);
    EXPECT_EQ(first->ply, again->ply);
    ASSERT_TRUE(bob->wait_for<MovePlayed>(5s));
    EXPECT_FALSE(bob->wait_for<MovePlayed>(300ms)) << "bob must hear about the move once";
    EXPECT_EQ(ts.service->game(game)->moves.size(), 1u);
}

TEST(NetServer, ReconnectResumesTheSessionWithoutDuplicateMoves) {
    TestServer ts;
    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");

    // Alice's move reaches the server, but (as far as she knows) the answer
    // is lost with the connection. She retries with the same key.
    ASSERT_TRUE(alice->move(game, "e2e4", "k-e4"));
    alice->drop_connection();
    ASSERT_TRUE(alice->wait_for<GameState>(10s)) << "a resumed session gets its games back";
    EXPECT_TRUE(alice->connected());
    EXPECT_EQ(alice->reconnects(), 1);
    auto retry = alice->move(game, "e2e4", "k-e4");
    ASSERT_TRUE(retry) << retry.error().message;
    EXPECT_TRUE(retry->duplicate);
    EXPECT_EQ(ts.service->game(game)->moves, std::vector<std::string>{"e2e4"});

    // The resumed session is fully alive: pushes reach it, and it can move.
    ASSERT_TRUE(bob->move(game, "e7e5"));
    auto seen = alice->wait_for<MovePlayed>(5s);
    while (seen && seen->uci != "e7e5") seen = alice->wait_for<MovePlayed>(5s);
    ASSERT_TRUE(seen);
    EXPECT_TRUE(alice->move(game, "g1f3"));
}

TEST(NetServer, MoveRetriesAcrossADroppedConnection) {
    TestServer ts;
    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    alice->drop_connection();
    // Sent while the link is down (or about to be): move() waits for the
    // reconnect and retries with the same key.
    auto ok = alice->move(game, "d2d4");
    ASSERT_TRUE(ok) << ok.error().message;
    EXPECT_EQ(ts.service->game(game)->moves, std::vector<std::string>{"d2d4"});
}

TEST(NetServer, RateLimitingPerConnection) {
    ServerOptions o;
    o.rate_per_second = 5;
    o.rate_burst = 5;
    TestServer ts(o);
    auto c = ChessClient::connect(ts.client_options());
    ASSERT_TRUE(c);
    int limited = 0, ok = 0;
    for (int i = 0; i < 30; ++i) {
        auto p = (*c)->ping(static_cast<std::uint64_t>(i));
        if (p) ++ok;
        else if (p.error().code == ErrorCode::RateLimited) ++limited;
    }
    EXPECT_GE(ok, 4);  // a burst of 5, and the Hello took one token
    EXPECT_GT(limited, 10);
    EXPECT_GT(ts.server->stats().rate_limited, 0u);
    // Another client has its own bucket.
    auto other = ChessClient::connect(ts.client_options());
    ASSERT_TRUE(other);
    EXPECT_TRUE((*other)->ping());
}

TEST(NetServer, HelloIsRequiredAndVersionIsChecked) {
    TestServer ts;
    {
        RawConnection raw(ts.server->port());
        ASSERT_FALSE(raw.send(Envelope{1, Ping{1}}));
        auto reply = raw.receive();
        ASSERT_TRUE(reply);
        EXPECT_EQ(std::get<Error>(reply->body).error_code(), ErrorCode::BadRequest);
        EXPECT_TRUE(raw.wait_closed());
    }
    {
        RawConnection raw(ts.server->port());
        // Track 12: a newer client (99) is answered with our version; only
        // versions below MinProtocolVersion are refused.
        ASSERT_FALSE(raw.send(Envelope{1, Hello{0, "prehistoric"}}));
        auto reply = raw.receive();
        ASSERT_TRUE(reply);
        EXPECT_EQ(std::get<Error>(reply->body).error_code(), ErrorCode::UnsupportedVersion);
        EXPECT_TRUE(raw.wait_closed());
    }
    {
        RawConnection raw(ts.server->port());
        ASSERT_FALSE(raw.hello());
        auto reply = raw.receive();
        ASSERT_TRUE(reply);
        EXPECT_EQ(std::get<Welcome>(reply->body).version, ProtocolVersion);
    }
}

TEST(NetServer, MalformedFramesCloseTheConnection) {
    TestServer ts;
    {
        RawConnection raw(ts.server->port());
        ASSERT_FALSE(raw.send_bytes(std::string("\x7F\x00\x00\x00", 4)));  // a 2 GB frame header
        auto reply = raw.receive();
        ASSERT_TRUE(reply);
        EXPECT_EQ(std::get<Error>(reply->body).error_code(), ErrorCode::BadRequest);
        EXPECT_TRUE(raw.wait_closed());
    }
    {
        RawConnection raw(ts.server->port());
        ASSERT_FALSE(raw.hello());
        ASSERT_TRUE(raw.receive());
        ASSERT_FALSE(raw.send_bytes(encode_frame("\x01\x63 garbage")));  // unknown type 0x63
        auto reply = raw.receive();
        ASSERT_TRUE(reply);
        EXPECT_EQ(std::get<Error>(reply->body).error_code(), ErrorCode::BadRequest);
        EXPECT_TRUE(raw.wait_closed());
    }
    {
        // A frame split over several writes is fine: framing reassembles it.
        RawConnection raw(ts.server->port());
        const std::string frame = encode_frame(encode_binary(Envelope{1, Hello{ProtocolVersion, "slow"}}));
        for (const char c : frame) {
            ASSERT_FALSE(raw.send_bytes(std::string_view(&c, 1)));
            std::this_thread::sleep_for(2ms);
        }
        auto reply = raw.receive();
        ASSERT_TRUE(reply);
        EXPECT_TRUE(std::holds_alternative<Welcome>(reply->body));
    }
    EXPECT_GE(ts.server->stats().bad_frames, 2u);
}

TEST(NetServer, IdleConnectionsTimeOut) {
    ServerOptions o;
    o.idle_timeout = 200ms;
    TestServer ts(o);
    RawConnection raw(ts.server->port());
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(raw.wait_closed(5s));
    EXPECT_GE(std::chrono::steady_clock::now() - start, 150ms);
    EXPECT_EQ(ts.server->stats().idle_timeouts, 1u);
}

TEST(NetServer, ClientHeartbeatKeepsAnIdleSessionOpen) {
    ServerOptions o;
    o.idle_timeout = 300ms;
    TestServer ts(o);
    auto options = ts.client_options();
    options.heartbeat = 80ms;
    auto c = ChessClient::connect(options);
    ASSERT_TRUE(c);
    std::this_thread::sleep_for(800ms);
    EXPECT_TRUE((*c)->connected());
    EXPECT_EQ((*c)->reconnects(), 0);
    EXPECT_EQ(ts.server->stats().idle_timeouts, 0u);
}

TEST(NetServer, SlowConsumerIsDisconnected) {
    // A client that sends requests but never reads the answers: the server's
    // socket buffer fills, then its bounded queue; then it hangs up instead
    // of buffering forever.
    ServerOptions o;
    o.rate_per_second = 1e9;
    o.rate_burst = 1e9;
    o.max_send_queue = 16;
    o.send_buffer_bytes = 4096;
    o.write_timeout = 2s;
    TestServer ts(o);
    RawConnection raw(ts.server->port(), /*receive_buffer=*/4096);
    ASSERT_FALSE(raw.hello());
    std::string burst;
    for (int i = 0; i < 2000; ++i) burst += encode_frame(encode_binary(Envelope{2, Ping{static_cast<std::uint64_t>(i)}}));
    const auto deadline = std::chrono::steady_clock::now() + 20s;
    while (ts.server->stats().slow_consumers == 0 && std::chrono::steady_clock::now() < deadline) {
        if (raw.send_bytes(burst)) break;  // the server hung up on us
    }
    const auto until = std::chrono::steady_clock::now() + 5s;
    while (ts.server->stats().slow_consumers == 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(10ms);
    EXPECT_GE(ts.server->stats().slow_consumers, 1u);
    EXPECT_TRUE(raw.wait_closed(5s));
}

TEST(NetServer, ManyConcurrentClients) {
    ServerOptions o;
    o.threads = 4;
    TestServer ts(o);
    constexpr int N = 40;
    std::atomic<int> ok{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < N; ++i) {
        threads.emplace_back([&, i] {
            auto c = ChessClient::connect(ts.client_options());
            if (!c) return;
            const std::string user = "user" + std::to_string(i);
            if (!(*c)->register_user(user, "password") || !(*c)->login(user, "password")) return;
            for (int k = 0; k < 10; ++k) {
                if (!(*c)->ping(static_cast<std::uint64_t>(k))) return;
            }
            ++ok;
        });
    }
    for (auto& t : threads) t.join();
    EXPECT_EQ(ok.load(), N);
    EXPECT_GE(ts.server->stats().accepted, static_cast<std::uint64_t>(N));
}

TEST(NetServer, MatchmakingThroughTheServer) {
    TestServer ts;
    auto a = ts.login("anna");
    auto b = ts.login("ben");
    ASSERT_TRUE(a->challenge());
    ASSERT_TRUE(b->challenge());
    auto ga = a->wait_for<GameState>(5s);
    auto gb = b->wait_for<GameState>(5s);
    ASSERT_TRUE(ga && gb);
    EXPECT_EQ(ga->game_id, gb->game_id);
    EXPECT_EQ(ga->white, "anna");
}

// --- TLS ----------------------------------------------------------------------

ServerOptions tls_server_options(const KeyAndCert& identity) {
    ServerOptions o;
    o.tls = TlsServerConfig{identity.cert_pem, identity.key_pem};
    return o;
}

ClientOptions tls_client_options(const TestServer& ts, std::string server_name = "localhost") {
    ClientOptions o = ts.client_options();
    o.port = std::to_string(ts.server->tls_port());
    o.tls = TlsClientConfig{test_pki().ca.cert_pem, std::move(server_name), true};
    o.max_connect_attempts = 1;
    return o;
}

TEST(NetTls, TrustedCertificateConnectsAndPlays) {
    TestServer ts(tls_server_options(test_pki().server));
    auto alice = ts.login("alice", tls_client_options(ts));
    auto bob = ts.login("bob", tls_client_options(ts));
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    EXPECT_TRUE(alice->move(game, "e2e4"));
    auto seen = bob->wait_for<MovePlayed>(5s);
    ASSERT_TRUE(seen);
    EXPECT_EQ(seen->uci, "e2e4");
}

TEST(NetTls, SelfSignedCertificateIsRejected) {
    // What a man in the middle would present: a certificate for the right
    // name that no CA we trust has signed.
    TestServer ts(tls_server_options(test_pki().impostor));
    auto c = ChessClient::connect(tls_client_options(ts));
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().kind, ClientErrorKind::Connect);
    EXPECT_NE(c.error().message.find("certificate verify failed"), std::string::npos) << c.error().message;
    EXPECT_TRUE(c.error().permanent) << "retrying a rejected certificate can't help";
    // The server sees the client abort the handshake.
    const auto until = std::chrono::steady_clock::now() + 5s;
    while (ts.server->stats().tls_failures == 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(10ms);
    EXPECT_GE(ts.server->stats().tls_failures, 1u);
    EXPECT_EQ(ts.server->stats().accepted, 1u) << "one attempt, no retries";
}

TEST(NetTls, WrongHostNameIsRejected) {
    // A valid certificate, but for another name: as if a different (honest)
    // site's certificate were replayed.
    TestServer ts(tls_server_options(test_pki().server));
    auto c = ChessClient::connect(tls_client_options(ts, "chess.example.com"));
    ASSERT_FALSE(c);
    EXPECT_NE(c.error().message.find("certificate verify failed"), std::string::npos) << c.error().message;
}

TEST(NetTls, PlainClientOnTheTlsPortFails) {
    TestServer ts(tls_server_options(test_pki().server));
    ClientOptions o = ts.client_options();
    o.port = std::to_string(ts.server->tls_port());
    o.max_connect_attempts = 1;
    o.connect_timeout = 2s;
    auto c = ChessClient::connect(o);
    ASSERT_FALSE(c);
}

// --- HTTP and WebSocket ---------------------------------------------------------

TEST(NetHttpServer, RestHistory) {
    TestServer ts;
    auto empty = http_get("127.0.0.1", ts.port(), "/api/games");
    ASSERT_TRUE(empty) << empty.error().message;
    EXPECT_EQ(empty->status, 200);
    EXPECT_EQ(empty->body, "[]");

    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    auto live = http_get("127.0.0.1", ts.port(), "/api/live");
    ASSERT_TRUE(live);
    EXPECT_EQ(nlohmann::json::parse(live->body).size(), 1u);
    ASSERT_TRUE(bob->resign(game));

    auto games = http_get("127.0.0.1", ts.port(), "/api/games?limit=10");
    ASSERT_TRUE(games);
    const auto json = nlohmann::json::parse(games->body);
    ASSERT_EQ(json.size(), 1u);
    EXPECT_EQ(json[0]["result"], "1-0");
    EXPECT_EQ(json[0]["black"], "bob");

    EXPECT_EQ(http_get("127.0.0.1", ts.port(), "/api/games/999")->status, 404);
    EXPECT_EQ(http_get("127.0.0.1", ts.port(), "/api/games/abc")->status, 400);
    EXPECT_EQ(http_get("127.0.0.1", ts.port(), "/nope")->status, 404);
    auto page = http_get("127.0.0.1", ts.port(), "/");
    ASSERT_TRUE(page);
    EXPECT_NE(page->body.find("WebSocket"), std::string::npos);
    EXPECT_GE(ts.server->stats().http_requests, 6u);
}

TEST(NetHttpServer, KeepAliveServesSeveralRequestsOnOneConnection) {
    TestServer ts;
    RawConnection raw(ts.server->port());
    ASSERT_FALSE(raw.send_bytes("GET /api/live HTTP/1.1\r\nHost: x\r\n\r\nGET /api/games HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
    std::string all;
    while (auto bytes = raw.read_some(5s)) {
        if (bytes->empty()) break;
        all += *bytes;
    }
    EXPECT_EQ(std::count(all.begin(), all.end(), 'H') >= 2, true);
    EXPECT_NE(all.find("Connection: keep-alive"), std::string::npos);
    EXPECT_NE(all.find("Connection: close"), std::string::npos);
}

TEST(NetWebSocketServer, HandshakeFollowsRfc6455) {
    TestServer ts;
    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    RawConnection raw(ts.server->port());
    ASSERT_FALSE(raw.send_bytes(std::format("GET /ws/games/{} HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n"
                                            "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                                            "Sec-WebSocket-Version: 13\r\n\r\n",
                                            game)));
    std::string data;
    while (data.find("\r\n\r\n") == std::string::npos) {
        auto bytes = raw.read_some(5s);
        ASSERT_TRUE(bytes && !bytes->empty());
        data += *bytes;
    }
    EXPECT_TRUE(data.starts_with("HTTP/1.1 101 Switching Protocols\r\n")) << data;
    EXPECT_NE(data.find("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n"), std::string::npos) << data;

    RawConnection missing(ts.server->port());
    ASSERT_FALSE(missing.send_bytes("GET /ws/games/999 HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n"));
    auto reply = missing.read_some(5s);
    ASSERT_TRUE(reply);
    EXPECT_TRUE(reply->starts_with("HTTP/1.1 404")) << *reply;
}

TEST(NetWebSocketServer, SpectatorReceivesTheGameLive) {
    TestServer ts;
    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    ASSERT_TRUE(alice->move(game, "f2f3"));  // played before the spectator arrives

    auto spectator = Spectator::connect("127.0.0.1", ts.port(), game);
    ASSERT_TRUE(spectator) << spectator.error().message;
    auto first = (*spectator)->next_event(5s);
    ASSERT_TRUE(first);
    const auto& state = std::get<GameState>(*first);  // the snapshot comes first
    EXPECT_EQ(state.moves, std::vector<std::string>{"f2f3"});

    auto pong = (*spectator)->ping("are you there", 5s);
    ASSERT_TRUE(pong);
    EXPECT_EQ(*pong, "are you there");

    for (const auto& [side, uci] : fools_mate()) {
        if (uci == "f2f3") continue;
        ASSERT_TRUE((side == 'w' ? *alice : *bob).move(game, uci));
    }
    std::vector<std::string> seen;
    std::optional<GameOver> over;
    while (auto e = (*spectator)->next_event(5s)) {
        if (const auto* m = std::get_if<MovePlayed>(&*e)) seen.push_back(m->uci);
        if (const auto* o = std::get_if<GameOver>(&*e)) {
            over = *o;
            break;
        }
    }
    EXPECT_EQ(seen, (std::vector<std::string>{"e7e5", "g2g4", "d8h4"}));
    ASSERT_TRUE(over);
    EXPECT_EQ(over->result, "0-1");
    EXPECT_EQ(ts.server->stats().websocket_sessions, 1u);
}

TEST(NetWebSocketServer, ServerPingsSpectators) {
    ServerOptions o;
    o.websocket_ping_interval = 50ms;
    TestServer ts(o);
    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    RawConnection raw(ts.server->port());
    ASSERT_FALSE(raw.send_bytes(std::format("GET /ws/games/{} HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n",
                                            game)));
    std::string data;
    while (data.find("\r\n\r\n") == std::string::npos) data += raw.read_some(5s).value_or("");
    WsDecoder decoder(/*expect_masked=*/false);
    decoder.feed(data.substr(data.find("\r\n\r\n") + 4));
    bool pinged = false;
    for (int i = 0; i < 20 && !pinged; ++i) {
        for (auto f = decoder.next(); f && *f; f = decoder.next()) {
            if ((*f)->opcode == WsOpcode::Ping) pinged = true;
        }
        if (!pinged) decoder.feed(raw.read_some(1s).value_or(""));
    }
    EXPECT_TRUE(pinged);
}

TEST(NetServer, OutboxEventsArePublished) {
    ServerOptions o;
    o.outbox_interval = 50ms;
    std::atomic<int> published{0};
    o.on_game_saved = [&](const storage::OutboxEvent& e) {
        if (e.topic == "game.saved") ++published;
        return true;
    };
    TestServer ts(o);
    auto alice = ts.login("alice");
    auto bob = ts.login("bob");
    const GameNo game = start_game(*alice, *bob, "alice", "bob");
    ASSERT_TRUE(alice->resign(game));
    const auto until = std::chrono::steady_clock::now() + 5s;
    while (published == 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(10ms);
    EXPECT_EQ(published.load(), 1);
    EXPECT_EQ(ts.server->stats().events_published, 1u);
}

}  // namespace
}  // namespace chess::net::test
