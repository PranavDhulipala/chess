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
// you: the payload carries its version, a field introduced in version N is
// written only in payloads of version >= N (protocol.hpp: field_since), and
// the decoder reads exactly the fields of the payload's version, strictly.
// Peers agree on the version in the Hello/Welcome handshake.
//
// JSON: {"v":1,"type":"move","id":7,"game_id":3,"uci":"e2e4","key":"k1"}.
// Readable and self-describing; about 2-4x larger. Used for WebSocket
// spectators (a browser parses it for free) and for debugging. Missing fields
// take their default and unknown fields are ignored (a "tolerant reader"), so
// a newer sender may add fields; wrong types fail. The encoder writes the
// fields of the requested version only, so an old strict reader sees nothing new.
//
// Both decoders treat their input as hostile: every length is checked against
// the bytes actually left, and errors come back as values, never as crashes.
// (tests/net_codec_tests.cpp throws random bytes at them.)

#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "net/protocol.hpp"

namespace chess::net {

// `version`: the protocol version to write (the one negotiated with the peer).
// `max_version`: the newest version the reader accepts; a reader pinned to 1
// behaves exactly like the track 8 (v1) decoder.
std::string encode_binary(const Envelope& envelope, std::uint32_t version = ProtocolVersion);
std::expected<Envelope, std::string> decode_binary(std::string_view bytes, std::uint32_t max_version = ProtocolVersion);

std::string encode_json(const Envelope& envelope, std::uint32_t version = ProtocolVersion);
std::expected<Envelope, std::string> decode_json(std::string_view text, std::uint32_t max_version = ProtocolVersion);

// The version of an encoded payload (its first byte / its "v"), without decoding it.
std::optional<std::uint32_t> payload_version(std::string_view binary);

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
