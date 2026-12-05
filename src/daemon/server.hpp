#pragma once
// The chess_analyzerd server: a single-threaded epoll loop that serves the
// line protocol (protocol.hpp) to many clients over a Unix domain socket.
//
//   listening socket ──accept4──► clients (non-blocking, edge- or level-triggered)
//   client lines ──► replies (book/eval/stats: at once)
//                └─► IEngine::search_async ──► engine thread ──► CompletionQueue
//                                                                   │ eventfd
//   signalfd (SIGTERM/SIGINT: graceful stop, SIGHUP: reload book) ◄──┤
//   timerfd (idle clients, drain deadline) ◄─────────────────────────┘ one epoll_wait
//
// Only the loop thread touches clients. Engine threads hand results back
// through a mutex-protected queue and wake the loop with an eventfd.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "daemon/event_loop.hpp"
#include "daemon/fd.hpp"
#include "daemon/opening_book.hpp"
#include "daemon/plugin_host.hpp"
#include "daemon/protocol.hpp"
#include "engine/engine.hpp"

namespace chess::daemon {

struct ServerConfig {
    std::string socket_path{};         // where to bind (unless listen_fd is given)
    int listen_fd = -1;                // an already-listening socket (socket activation); the server takes it over
    int signal_fd = -1;                // a signalfd for SIGTERM/SIGINT/SIGHUP, owned by the caller; -1: none
    std::filesystem::path book_path{}; // empty: no opening book
    bool edge_triggered = true;
    std::size_t max_clients = 512;
    std::size_t max_line = 8192;                 // longer request lines: error, then close
    std::size_t max_output = std::size_t{1} << 20;  // a client that doesn't read its replies is dropped
    std::size_t max_pipelined = 64;              // unanswered requests per client before we stop reading it
    std::size_t max_in_flight = 64;              // analyses queued in the engine, all clients together
    std::chrono::milliseconds idle_timeout{60'000};
    std::chrono::milliseconds drain_timeout{5'000};
    std::chrono::milliseconds default_movetime{300};
};

class Server {
public:
    // Binds/listens (or adopts config.listen_fd) and loads the book.
    // Throws std::system_error or std::runtime_error if it can't.
    Server(ServerConfig config, IEngine& engine, const PluginHost& plugins);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // Serves until a graceful shutdown completes.
    void run();
    // Starts a graceful shutdown; safe from any thread.
    void request_shutdown();

    const std::string& socket_path() const { return config_.socket_path; }

private:
    struct Client {
        std::uint64_t id = 0;
        UniqueFd fd;
        LineBuffer in;
        std::string out;                                // bytes waiting to be sent
        std::uint64_t first_seq = 0;                    // sequence number of replies.front()
        std::deque<std::optional<std::string>> replies; // in request order; nullopt = not ready yet
        std::uint32_t events = 0;                       // current epoll interest
        bool reading = true;                            // false after EOF, quit, error or shutdown
        std::chrono::steady_clock::time_point last_active;
    };
    struct Completion {
        std::uint64_t client;
        std::uint64_t seq;
        std::string reply;
    };
    // Shared with engine threads, and outlives the server (a callback may
    // arrive after we're gone): hence shared_ptr.
    struct CompletionQueue {
        std::mutex mutex;
        std::vector<Completion> items;
        UniqueFd event;
        std::atomic<bool> shutdown_requested{false};
        void push(Completion c);
    };

    void on_accept();
    void add_client(UniqueFd fd);
    void on_client_event(std::uint64_t id, std::uint32_t events);
    bool read_client(Client& c);      // false if the client was closed
    void process_lines(Client& c);
    bool flush(Client& c);            // false if the client was closed
    bool update_interest(Client& c);  // false if the client was closed (finished)
    void close_client(std::uint64_t id, std::string_view reason);

    void handle_request(Client& c, const std::string& line);
    std::uint64_t reserve_reply(Client& c);
    void reply(Client& c, std::string text);
    void pump_replies(Client& c);
    std::string stats_line() const;

    void on_completions();
    void on_signal();
    void on_timer();
    void begin_shutdown(std::string_view why);
    void maybe_finish();
    void load_book();

    ServerConfig config_;
    IEngine& engine_;
    const PluginHost& plugins_;
    std::shared_ptr<CompletionQueue> completions_;
    EventLoop loop_;
    UniqueFd listener_;
    bool owns_socket_file_ = false;
    UniqueFd timer_;
    UniqueFd spare_fd_;  // released when we run out of fds, to accept-and-close
    OpeningBook book_;
    std::unordered_map<std::uint64_t, std::unique_ptr<Client>> clients_;
    std::uint64_t next_client_id_ = 1;
    std::uint64_t requests_ = 0;
    std::size_t in_flight_ = 0;
    bool draining_ = false;
    std::chrono::steady_clock::time_point drain_deadline_;
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
};

}  // namespace chess::daemon
