#pragma once
// The third codec: Protobuf, generated from proto/chess.proto. Built only
// where Protobuf is installed (Linux: libprotobuf-dev protobuf-compiler).
//
// The converter is generic: protocol.hpp lists every struct's field names, and
// the .proto uses the same names, so protobuf's reflection API maps one onto
// the other without a hand-written case per message.

#include <expected>
#include <string>
#include <string_view>

#include "net/protocol.hpp"

namespace chess::net {

std::string encode_protobuf(const Envelope& envelope);
std::expected<Envelope, std::string> decode_protobuf(std::string_view bytes);

}  // namespace chess::net
