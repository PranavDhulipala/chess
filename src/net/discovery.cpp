#include "net/asio_util.hpp"  // first: Windows headers need their macros set before anything else
#include "net/discovery.hpp"

#include <algorithm>
#include <charconv>
#include <condition_variable>
#include <format>
#include <thread>

#include <asio/ip/multicast.hpp>
#include <asio/ip/udp.hpp>

namespace chess::net {

namespace {
constexpr std::string_view Magic = "CHESSCPP/1";

template <typename T>
bool parse_number(std::string_view s, T& out) {
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && p == s.data() + s.size();
}
}  // namespace

std::string encode_announcement(const Announcement& a) {
    return std::format("{} {} {} {} {} {}", Magic, a.instance, a.seq, a.port, a.tls ? 1 : 0, a.name);
}

std::optional<Announcement> parse_announcement(std::string_view d) {
    if (d.size() > 512) return std::nullopt;
    std::vector<std::string_view> words;
    while (words.size() < 5) {
        const auto sp = d.find(' ');
        if (sp == std::string_view::npos) return std::nullopt;
        words.push_back(d.substr(0, sp));
        d.remove_prefix(sp + 1);
    }
    Announcement a;
    int tls = 0;
    if (words[0] != Magic || words[1].empty() || words[1].size() > 64) return std::nullopt;
    a.instance = std::string(words[1]);
    if (!parse_number(words[2], a.seq) || !parse_number(words[3], a.port) || !parse_number(words[4], tls)) return std::nullopt;
    if (a.port == 0 || (tls != 0 && tls != 1)) return std::nullopt;
    a.tls = tls == 1;
    a.name = std::string(d);
    return a;
}

bool DiscoveryTable::on_announcement(const Announcement& a, const std::string& address, Clock::time_point now) {
    // BEGIN SOLUTION(track8): New instance: add it. Same instance: higher seq updates (and refreshes last_seen); equal seq is a duplicate (count it, refresh last_seen); lower seq is stale (count it, ignore).
    const auto it = by_instance_.find(a.instance);
    if (it == by_instance_.end()) {
        by_instance_.emplace(a.instance, DiscoveredServer{a, address, now});
        return true;
    }
    DiscoveredServer& known = it->second;
    if (a.seq < known.announcement.seq) {
        ++stale_;
        return false;
    }
    known.last_seen = now;
    if (a.seq == known.announcement.seq) {
        ++duplicates_;
        return false;
    }
    known.announcement = a;
    known.address = address;
    return true;
    // STUB (void)a; (void)address; (void)now;
    // STUB return false;
    // END SOLUTION
}

std::vector<DiscoveredServer> DiscoveryTable::servers(Clock::time_point now) const {
    std::vector<DiscoveredServer> out;
    for (const auto& [id, s] : by_instance_) {
        if (now - s.last_seen <= ttl_) out.push_back(s);
    }
    std::ranges::sort(out, {}, [](const DiscoveredServer& s) { return s.announcement.name; });
    return out;
}

// --- Announcer ---------------------------------------------------------------

struct DiscoveryAnnouncer::Impl {
    AnnouncerOptions options;
    asio::io_context io;
    asio::ip::udp::socket socket{io};
    asio::ip::udp::endpoint target;
    std::atomic<std::uint64_t> sent{0};
    std::jthread thread;

    asio::awaitable<void> run() {
        asio::steady_timer timer(io);
        Announcement a = options.announcement;
        for (;;) {
            ++a.seq;
            const std::string datagram = encode_announcement(a);
            for (int i = 0; i < std::max(1, options.copies); ++i) {
                auto [ec, n] = co_await socket.async_send_to(asio::buffer(datagram), target, use_tuple);
                if (ec == asio::error::operation_aborted) co_return;
                if (!ec) ++sent;  // other errors (no route yet): try again next round
            }
            timer.expires_after(options.interval);
            auto [ec] = co_await timer.async_wait(use_tuple);
            if (ec) co_return;
        }
    }
};

DiscoveryAnnouncer::DiscoveryAnnouncer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

std::unique_ptr<DiscoveryAnnouncer> DiscoveryAnnouncer::start(AnnouncerOptions options) {
    auto impl = std::make_unique<Impl>();
    impl->options = std::move(options);
    std::error_code ec;
    const auto address = asio::ip::make_address(impl->options.target, ec);
    if (ec || !address.is_v4()) return nullptr;
    impl->target = {address, impl->options.port};
    impl->socket.open(asio::ip::udp::v4(), ec);
    if (ec) return nullptr;
    if (address.is_multicast()) {
        impl->socket.set_option(asio::ip::multicast::hops(1), ec);           // TTL 1: stay on this LAN
        impl->socket.set_option(asio::ip::multicast::enable_loopback(true), ec);  // let listeners on this host hear it
    } else if (address.to_v4() == asio::ip::address_v4::broadcast()) {
        impl->socket.set_option(asio::socket_base::broadcast(true), ec);     // the OS refuses broadcast without it
    }
    asio::co_spawn(impl->io, impl->run(), asio::detached);
    impl->thread = std::jthread([io = &impl->io] { io->run(); });
    return std::unique_ptr<DiscoveryAnnouncer>(new DiscoveryAnnouncer(std::move(impl)));
}

DiscoveryAnnouncer::~DiscoveryAnnouncer() {
    impl_->io.stop();
    if (impl_->thread.joinable()) impl_->thread.join();
}

std::uint64_t DiscoveryAnnouncer::sent() const { return impl_->sent.load(); }

// --- Listener ----------------------------------------------------------------

struct DiscoveryListener::Impl {
    ListenerOptions options;
    asio::io_context io;
    asio::ip::udp::socket socket{io};
    std::jthread thread;

    mutable std::mutex mutex;
    mutable std::condition_variable changed;
    DiscoveryTable table{std::chrono::milliseconds(5000)};
    int received = 0;

    asio::awaitable<void> run() {
        std::array<char, 1024> buffer;
        asio::ip::udp::endpoint from;
        for (;;) {
            auto [ec, n] = co_await socket.async_receive_from(asio::buffer(buffer), from, use_tuple);
            if (ec == asio::error::operation_aborted) co_return;
            if (ec) continue;  // e.g. Windows reports ICMP "port unreachable" on UDP sockets
            const auto a = parse_announcement(std::string_view(buffer.data(), n));
            std::lock_guard lock(mutex);
            ++received;
            if (a && table.on_announcement(*a, from.address().to_string(), DiscoveryTable::Clock::now())) {
                changed.notify_all();
            }
        }
    }
};

DiscoveryListener::DiscoveryListener(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

std::unique_ptr<DiscoveryListener> DiscoveryListener::start(ListenerOptions options) {
    auto impl = std::make_unique<Impl>();
    impl->options = std::move(options);
    impl->table = DiscoveryTable(impl->options.ttl);
    std::error_code ec;
    const auto address = asio::ip::make_address(impl->options.listen_address, ec);
    if (ec) return nullptr;
    const asio::ip::udp::endpoint local(address, impl->options.port);
    impl->socket.open(local.protocol(), ec);
    if (ec) return nullptr;
    // Several listeners on one host (two clients) may share the port.
    impl->socket.set_option(asio::socket_base::reuse_address(true), ec);
    impl->socket.bind(local, ec);
    if (ec) return nullptr;
    if (!impl->options.multicast_group.empty()) {
        const auto group = asio::ip::make_address(impl->options.multicast_group, ec);
        if (!ec) impl->socket.set_option(asio::ip::multicast::join_group(group), ec);
        // A host without a multicast route can't join: unicast/broadcast still work.
    }
    asio::co_spawn(impl->io, impl->run(), asio::detached);
    impl->thread = std::jthread([io = &impl->io] { io->run(); });
    return std::unique_ptr<DiscoveryListener>(new DiscoveryListener(std::move(impl)));
}

DiscoveryListener::~DiscoveryListener() {
    impl_->io.stop();
    if (impl_->thread.joinable()) impl_->thread.join();
}

std::uint16_t DiscoveryListener::port() const {
    std::error_code ec;
    return impl_->socket.local_endpoint(ec).port();
}

std::vector<DiscoveredServer> DiscoveryListener::servers() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->table.servers(DiscoveryTable::Clock::now());
}

std::vector<DiscoveredServer> DiscoveryListener::wait_for(std::size_t count, std::chrono::milliseconds timeout) const {
    std::unique_lock lock(impl_->mutex);
    impl_->changed.wait_for(lock, timeout,
                            [&] { return impl_->table.servers(DiscoveryTable::Clock::now()).size() >= count; });
    return impl_->table.servers(DiscoveryTable::Clock::now());
}

int DiscoveryListener::received() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->received;
}
int DiscoveryListener::duplicates() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->table.duplicates();
}
int DiscoveryListener::stale() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->table.stale();
}

}  // namespace chess::net
