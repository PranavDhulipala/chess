#include "net/frame.hpp"

#include <format>

namespace chess::net {

std::string encode_frame(std::string_view payload) {
    std::string out;
    out.reserve(FrameHeaderSize + payload.size());
    put_u32_be(out, static_cast<std::uint32_t>(payload.size()));
    out.append(payload);
    return out;
}

void FrameDecoder::feed(std::string_view bytes) {
    if (failed()) return;
    // Drop what was already consumed before growing the buffer, so a
    // long-lived connection doesn't keep every byte it ever received.
    if (offset_ > 0 && offset_ * 2 >= buffer_.size()) {
        buffer_.erase(0, offset_);
        offset_ = 0;
    }
    buffer_.append(bytes);
}

std::optional<std::string> FrameDecoder::next() {
    // BEGIN SOLUTION(track8): Return the next complete frame: wait for the 4-byte header, reject lengths over max_frame_ (set error_), wait for the whole payload, then consume it.
    if (failed()) return std::nullopt;
    const std::string_view available = std::string_view(buffer_).substr(offset_);
    if (available.size() < FrameHeaderSize) return std::nullopt;  // header incomplete
    const std::uint32_t length = get_u32_be(available);
    if (length > max_frame_) {
        error_ = std::format("frame of {} bytes exceeds the maximum of {}", length, max_frame_);
        return std::nullopt;
    }
    if (available.size() < FrameHeaderSize + length) return std::nullopt;  // payload incomplete
    std::string payload(available.substr(FrameHeaderSize, length));
    offset_ += FrameHeaderSize + length;
    if (offset_ == buffer_.size()) {  // everything consumed: cheap reset
        buffer_.clear();
        offset_ = 0;
    }
    return payload;
    // STUB return std::nullopt;
    // END SOLUTION
}

}  // namespace chess::net
