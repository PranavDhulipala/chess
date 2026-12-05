#include "net/http.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>

#include <openssl/evp.h>

namespace chess::net {

namespace {
constexpr std::size_t MaxHeaders = 64;  // track 11: the head is size-limited too, but each header costs two allocations

std::string lowercase(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

// Does a comma-separated header value contain `token` (case-insensitive)?
bool has_token(std::string_view value, std::string_view token) {
    while (!value.empty()) {
        const auto comma = value.find(',');
        if (lowercase(trim(value.substr(0, comma))) == token) return true;
        if (comma == std::string_view::npos) break;
        value.remove_prefix(comma + 1);
    }
    return false;
}

// Splits the head into lines and the header list. Shared by requests and responses.
std::expected<std::pair<std::string_view, std::vector<std::pair<std::string, std::string>>>, std::string> split_head(
    std::string_view head) {
    const auto end = head.find("\r\n\r\n");
    if (end == std::string_view::npos) return std::unexpected("incomplete head");
    head = head.substr(0, end + 2);
    const auto first_end = head.find("\r\n");
    const std::string_view first = head.substr(0, first_end);
    std::vector<std::pair<std::string, std::string>> headers;
    std::size_t pos = first_end + 2;
    while (pos < head.size()) {
        const auto line_end = head.find("\r\n", pos);
        const std::string_view line = head.substr(pos, line_end - pos);
        pos = line_end + 2;
        if (headers.size() == MaxHeaders) return std::unexpected("too many header lines");  // track 11
        const auto colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) return std::unexpected("malformed header line");
        const std::string_view name = line.substr(0, colon);
        if (name.find_first_of(" \t") != std::string_view::npos) return std::unexpected("space in a header name");
        headers.emplace_back(lowercase(name), std::string(trim(line.substr(colon + 1))));
    }
    return std::pair{first, std::move(headers)};
}
}  // namespace

std::optional<std::string_view> HttpRequest::header(std::string_view lowercase_name) const {
    for (const auto& [name, value] : headers) {
        if (name == lowercase_name) return value;
    }
    return std::nullopt;
}

std::string_view HttpRequest::path() const {
    const std::string_view t = target;
    return t.substr(0, t.find('?'));
}

std::optional<std::string> HttpRequest::query(std::string_view name) const {
    const auto q = target.find('?');
    if (q == std::string::npos) return std::nullopt;
    std::string_view rest = std::string_view(target).substr(q + 1);
    while (!rest.empty()) {
        const auto amp = rest.find('&');
        const std::string_view pair = rest.substr(0, amp);
        const auto eq = pair.find('=');
        if (pair.substr(0, eq) == name) return std::string(eq == std::string_view::npos ? "" : pair.substr(eq + 1));
        if (amp == std::string_view::npos) break;
        rest.remove_prefix(amp + 1);
    }
    return std::nullopt;
}

bool HttpRequest::keep_alive() const {
    const auto c = header("connection");
    if (version == "HTTP/1.0") return c && has_token(*c, "keep-alive");
    return !(c && has_token(*c, "close"));
}

bool HttpRequest::is_websocket_upgrade() const {
    const auto upgrade = header("upgrade");
    const auto connection = header("connection");
    return method == "GET" && upgrade && lowercase(*upgrade) == "websocket" && connection &&
           has_token(*connection, "upgrade") && header("sec-websocket-key").has_value();
}

std::expected<HttpRequest, std::string> parse_http_request(std::string_view head) {
    auto split = split_head(head);
    if (!split) return std::unexpected(split.error());
    const std::string_view line = split->first;
    const auto sp1 = line.find(' ');
    const auto sp2 = line.find(' ', sp1 == std::string_view::npos ? sp1 : sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) return std::unexpected("malformed request line");
    HttpRequest req;
    req.method = std::string(line.substr(0, sp1));
    req.target = std::string(line.substr(sp1 + 1, sp2 - sp1 - 1));
    req.version = std::string(line.substr(sp2 + 1));
    if (req.version != "HTTP/1.1" && req.version != "HTTP/1.0") return std::unexpected("unsupported HTTP version");
    if (req.target.empty() || req.target.front() != '/') return std::unexpected("target must start with /");
    req.headers = std::move(split->second);
    return req;
}

std::expected<HttpResponse, std::string> parse_http_response(std::string_view text) {
    auto split = split_head(text);
    if (!split) return std::unexpected(split.error());
    const std::string_view line = split->first;  // "HTTP/1.1 200 OK"
    if (line.size() < 12 || !line.starts_with("HTTP/1.")) return std::unexpected("malformed status line");
    HttpResponse r;
    const auto [p, ec] = std::from_chars(line.data() + 9, line.data() + 12, r.status);
    if (ec != std::errc{} || p != line.data() + 12) return std::unexpected("malformed status code");
    r.headers = std::move(split->second);
    r.body = std::string(text.substr(text.find("\r\n\r\n") + 4));
    return r;
}

std::string http_response(int status, std::string_view content_type, std::string_view body, bool keep_alive) {
    std::string_view reason = "OK";
    switch (status) {
    case 101: reason = "Switching Protocols"; break;
    case 400: reason = "Bad Request"; break;
    case 404: reason = "Not Found"; break;
    case 405: reason = "Method Not Allowed"; break;
    case 413: reason = "Payload Too Large"; break;
    case 500: reason = "Internal Server Error"; break;
    default: break;
    }
    return std::format("HTTP/1.1 {} {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nConnection: {}\r\n"
                       "Server: chess_server\r\n\r\n{}",
                       status, reason, content_type, body.size(), keep_alive ? "keep-alive" : "close", body);
}

// --- WebSocket ---------------------------------------------------------------

std::string base64_encode(std::string_view bytes) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        const std::uint32_t n = (std::uint32_t{static_cast<unsigned char>(bytes[i])} << 16) |
                                (std::uint32_t{static_cast<unsigned char>(bytes[i + 1])} << 8) |
                                std::uint32_t{static_cast<unsigned char>(bytes[i + 2])};
        out += {table[(n >> 18) & 63], table[(n >> 12) & 63], table[(n >> 6) & 63], table[n & 63]};
    }
    if (const std::size_t rest = bytes.size() - i; rest > 0) {
        std::uint32_t n = std::uint32_t{static_cast<unsigned char>(bytes[i])} << 16;
        if (rest == 2) n |= std::uint32_t{static_cast<unsigned char>(bytes[i + 1])} << 8;
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += rest == 2 ? table[(n >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

std::string websocket_accept(std::string_view client_key) {
    // BEGIN SOLUTION(track8): RFC 6455 section 4.2.2: base64(SHA-1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")), SHA-1 via OpenSSL's EVP_Digest.
    const std::string input = std::string(client_key) + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    EVP_Digest(input.data(), input.size(), digest, &length, EVP_sha1(), nullptr);
    return base64_encode(std::string_view(reinterpret_cast<const char*>(digest), length));
    // STUB (void)client_key;
    // STUB return {};
    // END SOLUTION
}

std::string ws_encode(WsOpcode opcode, std::string_view payload, std::optional<std::array<std::uint8_t, 4>> mask) {
    std::string out;
    out.reserve(payload.size() + 14);
    out.push_back(static_cast<char>(0x80 | static_cast<std::uint8_t>(opcode)));  // FIN: we never fragment
    const std::uint8_t mask_bit = mask ? 0x80 : 0;
    if (payload.size() < 126) {
        out.push_back(static_cast<char>(mask_bit | payload.size()));
    } else if (payload.size() <= 0xFFFF) {
        out.push_back(static_cast<char>(mask_bit | 126));
        out.push_back(static_cast<char>((payload.size() >> 8) & 0xFF));
        out.push_back(static_cast<char>(payload.size() & 0xFF));
    } else {
        out.push_back(static_cast<char>(mask_bit | 127));
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<char>((static_cast<std::uint64_t>(payload.size()) >> shift) & 0xFF));
        }
    }
    if (!mask) {
        out.append(payload);
        return out;
    }
    for (const auto b : *mask) out.push_back(static_cast<char>(b));
    for (std::size_t i = 0; i < payload.size(); ++i) {
        out.push_back(static_cast<char>(static_cast<std::uint8_t>(payload[i]) ^ (*mask)[i % 4]));
    }
    return out;
}

std::expected<std::optional<WsFrame>, std::string> WsDecoder::next() {
    // BEGIN SOLUTION(track8): Parse one frame header (FIN/opcode, MASK + 7/16/64-bit length, masking key); check mask rules, control frames (<=125 bytes, unfragmented) and max_payload_; unmask; consume.
    const std::string_view in = buffer_;
    if (in.size() < 2) return std::nullopt;
    const auto b0 = static_cast<std::uint8_t>(in[0]);
    const auto b1 = static_cast<std::uint8_t>(in[1]);
    WsFrame frame;
    frame.fin = (b0 & 0x80) != 0;
    if ((b0 & 0x70) != 0) return std::unexpected("reserved bits set (no extension was negotiated)");
    frame.opcode = static_cast<WsOpcode>(b0 & 0x0F);
    const bool masked = (b1 & 0x80) != 0;
    if (masked != expect_masked_) return std::unexpected(expect_masked_ ? "client frames must be masked" : "server frames must not be masked");
    std::uint64_t length = b1 & 0x7F;
    std::size_t pos = 2;
    if (length == 126 || length == 127) {
        const std::size_t extra = length == 126 ? 2 : 8;
        if (in.size() < pos + extra) return std::nullopt;
        length = 0;
        for (std::size_t i = 0; i < extra; ++i) length = (length << 8) | static_cast<std::uint8_t>(in[pos + i]);
        pos += extra;
    }
    const bool control = (b0 & 0x08) != 0;
    if (control && (length > 125 || !frame.fin)) return std::unexpected("control frames must be short and unfragmented");
    if (length > max_payload_) return std::unexpected(std::format("frame of {} bytes is too large", length));
    std::array<std::uint8_t, 4> key{};
    if (masked) {
        if (in.size() < pos + 4) return std::nullopt;
        for (std::size_t i = 0; i < 4; ++i) key[i] = static_cast<std::uint8_t>(in[pos + i]);
        pos += 4;
    }
    if (in.size() < pos + length) return std::nullopt;
    frame.payload.assign(in.substr(pos, static_cast<std::size_t>(length)));
    if (masked) {
        for (std::size_t i = 0; i < frame.payload.size(); ++i) {
            frame.payload[i] = static_cast<char>(static_cast<std::uint8_t>(frame.payload[i]) ^ key[i % 4]);
        }
    }
    buffer_.erase(0, pos + static_cast<std::size_t>(length));
    return frame;
    // STUB (void)expect_masked_; (void)max_payload_;
    // STUB return std::unexpected("WsDecoder::next not implemented");
    // END SOLUTION
}

}  // namespace chess::net
