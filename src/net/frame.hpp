#pragma once
// Length-prefixed framing: how to cut a TCP byte stream back into messages.
//
// TCP delivers a *stream of bytes*, not messages. One read may return half a
// message, or three and a half. So every message travels as a frame:
//
//   +----------------+---------------------+
//   | length: u32 BE |  payload (length B) |
//   +----------------+---------------------+
//
// The reader appends whatever bytes arrived to a FrameDecoder and takes out
// the complete frames; the rest waits for the next read. The length is
// checked against a maximum *before* anything is buffered for it, so a
// hostile "length = 4 GB" header can't make the server allocate 4 GB.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace chess::net {

inline constexpr std::size_t FrameHeaderSize = 4;
inline constexpr std::size_t DefaultMaxFrame = 64 * 1024;

// header + payload, ready to write to a socket.
std::string encode_frame(std::string_view payload);

class FrameDecoder {
public:
    explicit FrameDecoder(std::size_t max_frame = DefaultMaxFrame) : max_frame_(max_frame) {}

    // Appends bytes read from the stream (any amount, any split).
    void feed(std::string_view bytes);

    // The next complete frame's payload, or nullopt if more bytes are needed
    // (or the stream is corrupt: check failed()).
    std::optional<std::string> next();

    // A frame header announced more than max_frame bytes. The stream can't be
    // resynchronised after that: the connection must be closed.
    bool failed() const { return !error_.empty(); }
    const std::string& error() const { return error_; }

    // Bytes received but not yet returned as frames.
    std::size_t buffered() const { return buffer_.size() - offset_; }
    void reset() {
        buffer_.clear();
        offset_ = 0;
        error_.clear();
    }

private:
    std::size_t max_frame_;
    std::string buffer_;
    std::size_t offset_ = 0;  // start of the first unread byte in buffer_
    std::string error_;
};

// Big-endian helpers (network byte order), shared with the codecs.
inline void put_u32_be(std::string& out, std::uint32_t v) {
    out.push_back(static_cast<char>((v >> 24) & 0xFF));
    out.push_back(static_cast<char>((v >> 16) & 0xFF));
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
    out.push_back(static_cast<char>(v & 0xFF));
}
inline std::uint32_t get_u32_be(std::string_view in) {
    return (std::uint32_t{static_cast<unsigned char>(in[0])} << 24) |
           (std::uint32_t{static_cast<unsigned char>(in[1])} << 16) |
           (std::uint32_t{static_cast<unsigned char>(in[2])} << 8) | std::uint32_t{static_cast<unsigned char>(in[3])};
}

}  // namespace chess::net
