#include "security/bounded.hpp"

namespace chess::security {

std::string_view to_string(ReadError e) {
    switch (e) {
    case ReadError::Truncated: return "truncated input";
    case ReadError::TooLong: return "length field exceeds the limit";
    }
    return "unknown read error";
}

std::expected<std::uint8_t, ReadError> ByteReader::u8() {
    if (remaining() < 1) return std::unexpected(ReadError::Truncated);
    return static_cast<std::uint8_t>(data_[pos_++]);
}

std::expected<std::uint16_t, ReadError> ByteReader::u16be() {
    if (remaining() < 2) return std::unexpected(ReadError::Truncated);
    const auto v = static_cast<std::uint16_t>((static_cast<unsigned>(data_[pos_]) << 8) | static_cast<unsigned>(data_[pos_ + 1]));
    pos_ += 2;
    return v;
}

std::expected<std::uint32_t, ReadError> ByteReader::u32be() {
    if (remaining() < 4) return std::unexpected(ReadError::Truncated);
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v = (v << 8) | static_cast<std::uint32_t>(data_[pos_ + static_cast<std::size_t>(i)]);
    pos_ += 4;
    return v;
}

std::expected<std::span<const std::byte>, ReadError> ByteReader::bytes(std::size_t n) {
    // Compare with what is left, never compute pos_ + n: that sum could wrap.
    if (n > remaining()) return std::unexpected(ReadError::Truncated);
    const auto out = data_.subspan(pos_, n);
    pos_ += n;
    return out;
}

std::expected<std::span<const std::byte>, ReadError> ByteReader::length_prefixed(int prefix_bytes, std::size_t max_len) {
    // BEGIN SOLUTION(track11): Read a 1/2/4-byte big-endian length, check it against max_len and against what is left, then take the bytes. On any error consume nothing.
    const std::size_t start = pos_;
    std::size_t len = 0;
    switch (prefix_bytes) {
    case 1: {
        auto v = u8();
        if (!v) return std::unexpected(v.error());
        len = *v;
        break;
    }
    case 2: {
        auto v = u16be();
        if (!v) return std::unexpected(v.error());
        len = *v;
        break;
    }
    default: {
        auto v = u32be();
        if (!v) return std::unexpected(v.error());
        len = *v;
        break;
    }
    }
    if (len > max_len) {
        pos_ = start;
        return std::unexpected(ReadError::TooLong);
    }
    auto body = bytes(len);
    if (!body) pos_ = start;
    return body;
    // STUB (void)prefix_bytes; (void)max_len;
    // STUB return std::unexpected(ReadError::Truncated);
    // END SOLUTION
}

std::optional<int> nesting_depth(std::string_view text, char open, char close, int max_depth) {
    int depth = 0, deepest = 0;
    for (const char c : text) {
        if (c == open) {
            if (++depth > max_depth) return std::nullopt;
            if (depth > deepest) deepest = depth;
        } else if (c == close) {
            if (--depth < 0) return std::nullopt;
        }
    }
    return deepest;
}

std::optional<int> json_nesting_depth(std::string_view text, int max_depth) {
    int depth = 0, deepest = 0;
    bool in_string = false, escaped = false;
    for (const char c : text) {
        if (in_string) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') in_string = false;
        } else if (c == '"') {
            in_string = true;
        } else if (c == '{' || c == '[') {
            if (++depth > max_depth) return std::nullopt;
            if (depth > deepest) deepest = depth;
        } else if (c == '}' || c == ']') {
            if (--depth < 0) return std::nullopt;
        }
    }
    return deepest;
}

}  // namespace chess::security
