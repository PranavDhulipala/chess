#pragma once
// Just enough HTTP/1.1 and WebSocket (RFC 6455) for chess_server:
// REST endpoints for game history, and live spectating over WebSocket.
//
// HTTP/1.1 is text: a request line, headers, an empty line, an optional
// body. Header names are case-insensitive. Connections are persistent by
// default (keep-alive) unless one side says "Connection: close".
//
// A WebSocket starts as an HTTP request with "Upgrade: websocket" and a
// random Sec-WebSocket-Key. The server proves it speaks WebSocket by
// answering 101 with Sec-WebSocket-Accept = base64(SHA-1(key + GUID)).
// After that the connection carries frames:
//
//   byte 0: FIN | RSV1-3 | opcode (1 text, 2 binary, 8 close, 9 ping, 10 pong)
//   byte 1: MASK | payload length (0-125, or 126: u16 follows, 127: u64 follows)
//   [4-byte masking key if MASK]  payload (XORed with the key if masked)
//
// Clients MUST mask their frames and servers MUST NOT (the mask stops a
// malicious page from making a browser send bytes that a confused proxy
// would read as a different request).

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chess::net {

struct HttpRequest {
    std::string method;
    std::string target;   // "/api/games?limit=5"
    std::string version;  // "HTTP/1.1"
    std::vector<std::pair<std::string, std::string>> headers;  // names lowercased

    std::optional<std::string_view> header(std::string_view lowercase_name) const;
    std::string_view path() const;                                   // "/api/games"
    std::optional<std::string> query(std::string_view name) const;  // "limit" -> "5"
    bool keep_alive() const;
    bool is_websocket_upgrade() const;
};

// Parses a request head: everything up to and including "\r\n\r\n".
std::expected<HttpRequest, std::string> parse_http_request(std::string_view head);

struct HttpResponse {
    int status = 0;
    std::vector<std::pair<std::string, std::string>> headers;  // names lowercased
    std::string body;
};
// Parses a whole response (head + body, Content-Length bodies only).
std::expected<HttpResponse, std::string> parse_http_response(std::string_view text);

std::string http_response(int status, std::string_view content_type, std::string_view body, bool keep_alive);

// --- WebSocket ---------------------------------------------------------------

std::string base64_encode(std::string_view bytes);
// Sec-WebSocket-Accept for a client's Sec-WebSocket-Key.
std::string websocket_accept(std::string_view client_key);

enum class WsOpcode : std::uint8_t { Continuation = 0, Text = 1, Binary = 2, Close = 8, Ping = 9, Pong = 10 };

struct WsFrame {
    bool fin = true;
    WsOpcode opcode = WsOpcode::Text;
    std::string payload;
};

// One frame. With a mask (clients), the payload is XORed with it.
std::string ws_encode(WsOpcode opcode, std::string_view payload,
                      std::optional<std::array<std::uint8_t, 4>> mask = std::nullopt);

// Incremental, like FrameDecoder: feed bytes, take complete frames.
class WsDecoder {
public:
    // A server requires masked frames from its clients; a client requires unmasked ones.
    WsDecoder(bool expect_masked, std::size_t max_payload = 64 * 1024)
        : expect_masked_(expect_masked), max_payload_(max_payload) {}

    void feed(std::string_view bytes) { buffer_.append(bytes); }
    // A complete frame, nullopt if more bytes are needed, or an error (the
    // connection must then be closed).
    std::expected<std::optional<WsFrame>, std::string> next();

private:
    bool expect_masked_;
    std::size_t max_payload_;
    std::string buffer_;
};

}  // namespace chess::net
