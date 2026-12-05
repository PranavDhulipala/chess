#pragma once
// LAN discovery over UDP: "is there a chess_server on this network?"
//
// A server *announces* itself every second with one small datagram to a
// multicast group (default 239.255.43.21:47321, TTL 1 so it never leaves the
// LAN) or to the broadcast address. Clients *listen* and keep a table.
//
//   "CHESSCPP/1 <instance> <seq> <port> <tls 0|1> <name>"
//
// UDP gives no guarantees, so the design assumes the worst:
// - **loss**: announcements repeat; a server is forgotten only after several
//   missed rounds (ttl), not after one;
// - **duplicates**: the same (instance, seq) twice changes nothing;
// - **reordering**: an announcement with a lower seq than one already seen
//   from that instance is stale and ignored (otherwise an old port could
//   overwrite a new one after a restart... which is also why a restart gets a
//   new random instance id rather than reusing the old one);
// - **garbage**: anything that doesn't parse is dropped.
// The table is plain logic (DiscoveryTable), tested without sockets.

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chess::net {

struct Announcement {
    std::string instance;  // random per server process
    std::uint64_t seq = 0; // increases with every announcement
    std::uint16_t port = 0;
    bool tls = false;
    std::string name;
    bool operator==(const Announcement&) const = default;
};

std::string encode_announcement(const Announcement& a);
std::optional<Announcement> parse_announcement(std::string_view datagram);

struct DiscoveredServer {
    Announcement announcement;
    std::string address;  // where the datagram came from
    std::chrono::steady_clock::time_point last_seen;
};

class DiscoveryTable {
public:
    using Clock = std::chrono::steady_clock;
    explicit DiscoveryTable(std::chrono::milliseconds ttl = std::chrono::seconds(5)) : ttl_(ttl) {}

    // Returns true if this announcement told us something new (a new server
    // or a newer seq); false for duplicates and stale (reordered) ones.
    bool on_announcement(const Announcement& a, const std::string& address, Clock::time_point now);

    // Servers heard from within ttl, sorted by name.
    std::vector<DiscoveredServer> servers(Clock::time_point now) const;

    int duplicates() const { return duplicates_; }
    int stale() const { return stale_; }

private:
    std::chrono::milliseconds ttl_;
    std::map<std::string, DiscoveredServer> by_instance_;
    int duplicates_ = 0;
    int stale_ = 0;
};

inline constexpr std::string_view DefaultDiscoveryGroup = "239.255.43.21";
inline constexpr std::uint16_t DefaultDiscoveryPort = 47321;

struct AnnouncerOptions {
    std::string target = std::string(DefaultDiscoveryGroup);  // multicast group, broadcast or unicast address
    std::uint16_t port = DefaultDiscoveryPort;
    std::chrono::milliseconds interval{1000};
    int copies = 1;  // send each announcement this many times (cheap insurance against loss)
    Announcement announcement;  // seq is filled in
};

// Sends announcements on its own thread until destroyed.
class DiscoveryAnnouncer {
public:
    static std::unique_ptr<DiscoveryAnnouncer> start(AnnouncerOptions options);
    ~DiscoveryAnnouncer();
    std::uint64_t sent() const;

private:
    struct Impl;
    explicit DiscoveryAnnouncer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

struct ListenerOptions {
    std::string listen_address = "0.0.0.0";
    std::uint16_t port = DefaultDiscoveryPort;  // 0: pick one (tests); see port()
    std::string multicast_group = std::string(DefaultDiscoveryGroup);  // empty: don't join a group
    std::chrono::milliseconds ttl{5000};
};

// Listens on its own thread and keeps a DiscoveryTable.
class DiscoveryListener {
public:
    static std::unique_ptr<DiscoveryListener> start(ListenerOptions options);
    ~DiscoveryListener();

    std::uint16_t port() const;
    std::vector<DiscoveredServer> servers() const;
    // Waits until at least `count` servers are known, or the timeout.
    std::vector<DiscoveredServer> wait_for(std::size_t count, std::chrono::milliseconds timeout) const;
    int received() const;
    int duplicates() const;
    int stale() const;

private:
    struct Impl;
    explicit DiscoveryListener(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace chess::net
