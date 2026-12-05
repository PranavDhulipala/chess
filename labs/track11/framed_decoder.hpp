#pragma once
// LAB (track 11): a decoder with a planted bug. Do not copy this code.
//
// A binary framing a future ChessCpp protocol might use: each frame is
//
//   +--------+--------+------+---------------------+
//   | len hi | len lo | type | payload (len bytes)  |
//   +--------+--------+------+---------------------+
//
// The decoder trusts the length field more than it should. Fuzz it (see
// course/track11.md, lab 1), find the crash, explain it, and fix it with
// chess::security::ByteReader::length_prefixed.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lab {

struct Frame {
    std::uint8_t type = 0;
    std::size_t length = 0;
    std::array<char, 256> payload{};  // frames are small... aren't they?
};

// Decodes every frame in [data, data + size). Returns false on malformed input.
bool decode_frames(const std::uint8_t* data, std::size_t size, std::vector<Frame>& out);

}  // namespace lab
