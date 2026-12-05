// Track 8: UDP discovery on loopback, DNS resolution and its failures, and
// the client's connect retries.

#include "net_test_support.hpp"

#include <asio/ip/udp.hpp>

#include "net/discovery.hpp"
#include "net/resolve.hpp"

namespace chess::net::test {
namespace {

// Unicast to 127.0.0.1 instead of the multicast group: same code path, and it
// works on machines (CI, WSL) without a multicast route.
std::unique_ptr<DiscoveryListener> loopback_listener() {
    ListenerOptions l;
    l.listen_address = "127.0.0.1";
    l.port = 0;
    l.multicast_group.clear();
    return DiscoveryListener::start(l);
}

std::unique_ptr<DiscoveryAnnouncer> announcer_to(std::uint16_t port, Announcement a, int copies = 1) {
    AnnouncerOptions o;
    o.target = "127.0.0.1";
    o.port = port;
    o.interval = 50ms;
    o.copies = copies;
    o.announcement = std::move(a);
    return DiscoveryAnnouncer::start(o);
}

TEST(NetDiscoveryUdp, ListenerFindsAnnouncedServers) {
    auto listener = loopback_listener();
    ASSERT_TRUE(listener);
    auto one = announcer_to(listener->port(), {"inst-1", 0, 7878, false, "alpha"});
    auto two = announcer_to(listener->port(), {"inst-2", 0, 7879, true, "beta"});
    ASSERT_TRUE(one && two);
    auto servers = listener->wait_for(2, 5s);
    ASSERT_EQ(servers.size(), 2u);
    EXPECT_EQ(servers[0].announcement.name, "alpha");
    EXPECT_EQ(servers[0].announcement.port, 7878);
    EXPECT_EQ(servers[0].address, "127.0.0.1");
    EXPECT_TRUE(servers[1].announcement.tls);
}

TEST(NetDiscoveryUdp, DuplicatesStaleAndGarbageAreTolerated) {
    auto listener = loopback_listener();
    ASSERT_TRUE(listener);
    {
        auto a = announcer_to(listener->port(), {"inst-1", 0, 7878, false, "alpha"}, /*copies=*/2);
        ASSERT_EQ(listener->wait_for(1, 5s).size(), 1u);
        const auto until = std::chrono::steady_clock::now() + 5s;
        while (listener->duplicates() == 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(10ms);
    }
    EXPECT_GT(listener->duplicates(), 0);

    // Hand-made datagrams: a stale one (seq 0 is older than anything sent)
    // and garbage. Neither changes the table.
    asio::io_context io;
    asio::ip::udp::socket socket(io, asio::ip::udp::v4());
    const asio::ip::udp::endpoint to(asio::ip::make_address("127.0.0.1"), listener->port());
    const int before = listener->received();
    socket.send_to(asio::buffer(encode_announcement({"inst-1", 0, 9999, false, "alpha"})), to);
    socket.send_to(asio::buffer(std::string("\xFF\xFE not an announcement")), to);
    const auto until = std::chrono::steady_clock::now() + 5s;
    while (listener->received() < before + 2 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(10ms);
    EXPECT_EQ(listener->stale(), 1);
    auto servers = listener->servers();
    ASSERT_EQ(servers.size(), 1u);
    EXPECT_EQ(servers[0].announcement.port, 7878);
}

TEST(NetDiscoveryUdp, ServerIsForgottenWhenItGoesQuiet) {
    ListenerOptions l;
    l.listen_address = "127.0.0.1";
    l.port = 0;
    l.multicast_group.clear();
    l.ttl = 300ms;
    auto listener = DiscoveryListener::start(l);
    ASSERT_TRUE(listener);
    {
        auto a = announcer_to(listener->port(), {"inst-1", 0, 7878, false, "alpha"});
        ASSERT_EQ(listener->wait_for(1, 5s).size(), 1u);
    }
    std::this_thread::sleep_for(600ms);
    EXPECT_TRUE(listener->servers().empty());
}

// --- DNS ----------------------------------------------------------------------

TEST(NetDns, LocalhostResolves) {
    auto r = resolve("localhost", "7878");
    ASSERT_TRUE(r) << r.error().message;
    ASSERT_FALSE(r->empty());
    bool loopback = false;
    for (const auto& a : *r) loopback |= a == "127.0.0.1:7878" || a == "[::1]:7878";
    EXPECT_TRUE(loopback) << (*r)[0];
}

TEST(NetDns, NumericAddressesNeedNoDns) {
    auto r = resolve("127.0.0.1", "80");
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, std::vector<std::string>{"127.0.0.1:80"});
    auto v6 = resolve("::1", "80");
    ASSERT_TRUE(v6);
    EXPECT_EQ(*v6, std::vector<std::string>{"[::1]:80"});
}

TEST(NetDns, ReservedInvalidNameDoesNotResolve) {
    // ".invalid" is reserved (RFC 6761): guaranteed never to exist. Offline,
    // the resolver may say "try again" instead of "not found".
    auto r = resolve("no-such-host.invalid", "80", 10s);
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().kind == ResolveErrorKind::HostNotFound || r.error().kind == ResolveErrorKind::TryAgain ||
                r.error().kind == ResolveErrorKind::NoData)
        << to_string(r.error().kind) << ": " << r.error().message;
}

TEST(NetDns, UnknownServiceName) {
    auto r = resolve("127.0.0.1", "no-such-service-xyz");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ResolveErrorKind::ServiceNotFound) << r.error().message;
}

TEST(NetDns, WellKnownServiceName) {
    auto r = resolve("127.0.0.1", "http");  // /etc/services (Linux), the services file (Windows)
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r->front(), "127.0.0.1:80");
}

// --- the client's connect path ------------------------------------------------------

TEST(NetClientConnect, UnresolvableHostFailsWithTheDnsError) {
    ClientOptions o;
    o.host = "no-such-host.invalid";
    o.port = "7878";
    o.max_connect_attempts = 1;
    auto c = ChessClient::connect(o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().kind, ClientErrorKind::Connect);
    EXPECT_NE(c.error().message.find("can't resolve"), std::string::npos) << c.error().message;
}

TEST(NetClientConnect, RefusedConnectionIsRetriedWithBackoff) {
    // A port nobody listens on: find one by binding and closing.
    std::uint16_t port = 0;
    {
        asio::io_context io;
        asio::ip::tcp::acceptor a(io, {asio::ip::make_address("127.0.0.1"), 0});
        port = a.local_endpoint().port();
    }
    ClientOptions o;
    o.port = std::to_string(port);
    o.max_connect_attempts = 4;
    o.backoff = BackoffOptions{50ms, 1000ms, 2.0, 0.0};  // no jitter: 50 + 100 + 200 ms of waiting
    const auto start = std::chrono::steady_clock::now();
    auto c = ChessClient::connect(o);
    const auto took = std::chrono::steady_clock::now() - start;
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().kind, ClientErrorKind::Connect);
    EXPECT_GE(took, 340ms) << "three backoff pauses between four attempts";
}

TEST(NetClientConnect, ServerStartingLateIsReachedByRetrying) {
    // Reserve a port, start the client (it fails and backs off), then start
    // the server on that port: a later attempt succeeds.
    std::uint16_t port = 0;
    {
        asio::io_context io;
        asio::ip::tcp::acceptor a(io, {asio::ip::make_address("127.0.0.1"), 0});
        port = a.local_endpoint().port();
    }
    auto repo = storage::SqliteRepository::open(":memory:");
    ASSERT_TRUE(repo);
    GameService service(TestServer::test_service_options(), repo->get());
    ServerOptions so;
    so.port = port;
    ChessServer server(so, service);

    std::thread starter([&] {
        std::this_thread::sleep_for(300ms);
        ASSERT_TRUE(server.start());
    });
    ClientOptions o;
    o.port = std::to_string(port);
    o.max_connect_attempts = 20;
    o.backoff = BackoffOptions{50ms, 200ms, 2.0, 0.5};
    auto c = ChessClient::connect(o);
    starter.join();
    ASSERT_TRUE(c) << c.error().message;
    EXPECT_TRUE((*c)->ping());
}

}  // namespace
}  // namespace chess::net::test
