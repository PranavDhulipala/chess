#pragma once
// Codecs: Envelope <-> bytes. Two implementations of the same protocol:
//
// Binary (hand-rolled, the default on the wire), one payload:
//   u8 version | u8 type | varint request_id | fields in declaration order
//   integers:  unsigned LEB128 varints (signed ones zigzag-encoded first)
//   bool:      one byte, 0 or 1 (anything else is malformed)
//   string:    varint length | bytes
//   list:      varint count | items
// Compact and fast, but unreadable without the code, and evolving it is on
// you (we version the whole payload and decode strictly).
//
// JSON: {"v":1,"type":"move","id":7,"game_id":3,"uci":"e2e4","key":"k1"}.
// Readable and self-describing; about 2-4x larger. Used for WebSocket
// spectators (a browser parses it for free) and for debugging. Missing fields
// take their default (so a newer sender may add fields); wrong types fail.
//
// Both decoders treat their input as hostile: every length is checked against
// the bytes actually left, and errors come back as values, never as crashes.
// (tests/net_codec_tests.cpp throws random bytes at them.)

#include <expected>
#include <string>
#include <string_view>

#include "net/protocol.hpp"

namespace chess::net {

std::string encode_binary(const Envelope& envelope);
std::expected<Envelope, std::string> decode_binary(std::string_view bytes);

std::string encode_json(const Envelope& envelope);
std::expected<Envelope, std::string> decode_json(std::string_view text);

// Low-level pieces of the binary codec, exposed for the tests.
void put_varint(std::string& out, std::uint64_t value);

class BinaryReader {
public:
    explicit BinaryReader(std::string_view bytes) : in_(bytes) {}

    bool read_varint(std::uint64_t& value);
    bool read_byte(std::uint8_t& value);
    bool read_bytes(std::size_t count, std::string& out);

    bool at_end() const { return pos_ == in_.size(); }
    std::size_t remaining() const { return in_.size() - pos_; }
    // Set by the first failing read; later reads fail too.
    const std::string& error() const { return error_; }
    bool fail(std::string message) {
        if (error_.empty()) error_ = std::move(message);
        return false;
    }

private:
    std::string_view in_;
    std::size_t pos_ = 0;
    std::string error_;
};

}  // namespace chess::net
