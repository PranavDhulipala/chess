#pragma once
// The chess_analyzerd wire protocol: one request per line, one reply line per
// request, replies in request order (requests may be pipelined).
//
//   ping                                  -> ok pong
//   analyze [movetime=MS] [multipv=N] FEN -> ok bestmove e2e4 | 1 +0.34 d18 e2e4 e7e5 | ...
//   book FEN                              -> ok book e2e4 60 d2d4 40   (or: ok book none)
//   eval FEN                              -> ok eval material +0 center +12 total +12
//   annotate MOVE FEN                     -> ok annotate material: captures a knight
//   stats                                 -> ok stats clients=1 requests=7 ...
//   quit                                  -> ok bye   (then the server closes the connection)
//
// Errors: "err <message>". Text, so you can talk to it with
// `socat - UNIX-CONNECT:/run/chess-analyzerd.sock` or `nc -U`.

#include <chrono>
#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace chess::daemon {

// Collects bytes from a stream socket and hands out whole lines. A stream has
// no message boundaries: one read() may return half a line or three lines.
class LineBuffer {
public:
    explicit LineBuffer(std::size_t max_line = 8192) : max_line_(max_line) {}

    void append(std::string_view bytes) { data_.append(bytes); }
    // The next complete line without its "\n" (and "\r"), if there is one.
    std::optional<std::string> next_line();
    // True if the bytes after the last newline are already longer than allowed.
    bool overflowed() const;
    std::size_t buffered() const { return data_.size() - start_; }

private:
    std::string data_;
    std::size_t start_ = 0;  // consumed prefix, erased lazily
    std::size_t max_line_;
};

struct PingRequest {};
struct StatsRequest {};
struct QuitRequest {};
struct AnalyzeRequest {
    std::string fen;
    std::optional<std::chrono::milliseconds> movetime;
    int multipv = 1;
};
struct BookRequest {
    std::string fen;
};
struct EvalRequest {
    std::string fen;
};
struct AnnotateRequest {
    std::string move;  // UCI
    std::string fen;   // position before the move
};

using Request = std::variant<PingRequest, StatsRequest, QuitRequest, AnalyzeRequest, BookRequest, EvalRequest, AnnotateRequest>;

// The longest FEN field accepted (a real FEN is at most ~90 characters).
inline constexpr std::size_t MaxFenLength = 128;

// Syntax only: the FEN is checked later, by the code that uses it. Track 11
// adds boundary checks first: printable ASCII only (no NUL, no escapes), FEN
// fields at most MaxFenLength characters of the FEN alphabet, UCI-shaped
// moves.
std::expected<Request, std::string> parse_request(std::string_view line);

// Where the daemon listens unless told otherwise:
//   $CHESS_ANALYZERD_SOCKET, else /run/chess-analyzerd.sock for root,
//   else $XDG_RUNTIME_DIR/chess-analyzerd.sock, else /tmp/chess-analyzerd-<uid>.sock.
std::string default_socket_path();
// The client also tries the system socket (installed by the .deb) if it exists.
std::string default_client_socket_path();

inline constexpr std::string_view SystemSocketPath = "/run/chess-analyzerd.sock";

}  // namespace chess::daemon
