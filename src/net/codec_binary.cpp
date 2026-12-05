// The hand-rolled binary codec (format: see codec.hpp).

#include <array>
#include <format>
#include <limits>
#include <tuple>
#include <utility>

#include "net/codec.hpp"

namespace chess::net {

void put_varint(std::string& out, std::uint64_t value) {
    // 7 bits per byte, low bits first; the high bit says "more bytes follow".
    while (value >= 0x80) {
        out.push_back(static_cast<char>((value & 0x7F) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

bool BinaryReader::read_varint(std::uint64_t& value) {
    // BEGIN SOLUTION(track8): Decode an LEB128 varint: at most 10 bytes, fail (don't read past the end) on truncation or overflow.
    if (!error_.empty()) return false;
    std::uint64_t result = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (pos_ >= in_.size()) return fail("truncated varint");
        const auto byte = static_cast<unsigned char>(in_[pos_++]);
        if (shift == 63 && byte > 1) return fail("varint overflows 64 bits");
        result |= std::uint64_t{byte & 0x7Fu} << shift;
        if ((byte & 0x80) == 0) {
            value = result;
            return true;
        }
    }
    return fail("varint longer than 10 bytes");
    // STUB (void)value;
    // STUB return fail("read_varint not implemented");
    // END SOLUTION
}

bool BinaryReader::read_byte(std::uint8_t& value) {
    if (!error_.empty()) return false;
    if (pos_ >= in_.size()) return fail("truncated message");
    value = static_cast<std::uint8_t>(in_[pos_++]);
    return true;
}

bool BinaryReader::read_bytes(std::size_t count, std::string& out) {
    if (!error_.empty()) return false;
    // Compare with what is left *before* allocating: a hostile length must
    // not turn into a huge allocation.
    if (count > remaining()) return fail(std::format("length {} exceeds the {} bytes left", count, remaining()));
    out.assign(in_.substr(pos_, count));
    pos_ += count;
    return true;
}

namespace {

std::uint64_t zigzag(std::int64_t v) {
    return (static_cast<std::uint64_t>(v) << 1) ^ static_cast<std::uint64_t>(v >> 63);
}
std::int64_t unzigzag(std::uint64_t v) {
    return static_cast<std::int64_t>(v >> 1) ^ -static_cast<std::int64_t>(v & 1);
}

// --- one put/get pair per field type ----------------------------------------
void put(std::string& out, std::uint32_t v) { put_varint(out, v); }
void put(std::string& out, std::uint64_t v) { put_varint(out, v); }
void put(std::string& out, std::int64_t v) { put_varint(out, zigzag(v)); }
void put(std::string& out, bool v) { out.push_back(v ? '\1' : '\0'); }
void put(std::string& out, const std::string& s) {
    put_varint(out, s.size());
    out.append(s);
}
void put(std::string& out, const std::vector<std::string>& list) {
    put_varint(out, list.size());
    for (const auto& s : list) put(out, s);
}

bool get(BinaryReader& r, std::uint64_t& v) { return r.read_varint(v); }
bool get(BinaryReader& r, std::uint32_t& v) {
    std::uint64_t x = 0;
    if (!r.read_varint(x)) return false;
    if (x > std::numeric_limits<std::uint32_t>::max()) return r.fail("u32 field out of range");
    v = static_cast<std::uint32_t>(x);
    return true;
}
bool get(BinaryReader& r, std::int64_t& v) {
    std::uint64_t x = 0;
    if (!r.read_varint(x)) return false;
    v = unzigzag(x);
    return true;
}
bool get(BinaryReader& r, bool& v) {
    std::uint8_t b = 0;
    if (!r.read_byte(b)) return false;
    if (b > 1) return r.fail("bool field is not 0 or 1");
    v = b == 1;
    return true;
}
bool get(BinaryReader& r, std::string& s) {
    std::uint64_t n = 0;
    if (!r.read_varint(n)) return false;
    if (n > r.remaining()) return r.fail(std::format("string length {} exceeds the {} bytes left", n, r.remaining()));
    return r.read_bytes(static_cast<std::size_t>(n), s);
}
bool get(BinaryReader& r, std::vector<std::string>& list) {
    std::uint64_t n = 0;
    if (!r.read_varint(n)) return false;
    // Each item takes at least one byte: a count above that is a lie.
    if (n > r.remaining()) return r.fail(std::format("list of {} items can't fit in {} bytes", n, r.remaining()));
    list.resize(static_cast<std::size_t>(n));
    for (auto& s : list) {
        if (!get(r, s)) return false;
    }
    return true;
}

// --- generic over the message structs ----------------------------------------
using AltDecoder = bool (*)(BinaryReader&, Message&, std::uint32_t version);

// Reads the fields a payload of `version` has, in order; newer fields keep
// their defaults.
template <std::size_t I>
bool decode_alternative(BinaryReader& r, Message& out, std::uint32_t version) {
    using T = std::variant_alternative_t<I, Message>;
    auto& msg = out.emplace<I>();
    auto fields = msg.fields();
    return [&]<std::size_t... F>(std::index_sequence<F...>) {
        // BEGIN SOLUTION(track12): Schema evolution, reading: read field F only if since_version<T>(F) <= version (a v1 payload has no v2 fields; they keep their defaults).
        return ((since_version<T>(F) > version || get(r, std::get<F>(fields))) && ...);
        // STUB (void)version; (void)sizeof(T);  // T is for since_version<T>
        // STUB return (get(r, std::get<F>(fields)) && ...);
        // END SOLUTION
    }(std::make_index_sequence<std::tuple_size_v<decltype(fields)>>{});
}

// Writes the fields that exist in `version`, in order.
template <typename T>
void encode_fields(std::string& out, const T& msg, std::uint32_t version) {
    const auto fields = msg.fields();
    [&]<std::size_t... F>(std::index_sequence<F...>) {
        // BEGIN SOLUTION(track12): Schema evolution, writing: put field F only if since_version<T>(F) <= version, so a v1 peer receives exactly the v1 bytes.
        ((since_version<T>(F) <= version ? put(out, std::get<F>(fields)) : void()), ...);
        // STUB (void)version;
        // STUB (put(out, std::get<F>(fields)), ...);
        // END SOLUTION
    }(std::make_index_sequence<std::tuple_size_v<decltype(fields)>>{});
}

template <std::size_t... I>
constexpr std::array<AltDecoder, sizeof...(I)> make_decoders(std::index_sequence<I...>) {
    return {&decode_alternative<I>...};
}
constexpr auto decoders = make_decoders(std::make_index_sequence<std::variant_size_v<Message>>{});

}  // namespace

std::optional<std::uint32_t> payload_version(std::string_view binary) {
    if (binary.empty()) return std::nullopt;
    return static_cast<unsigned char>(binary[0]);
}

std::string encode_binary(const Envelope& envelope, std::uint32_t version) {
    std::string out;
    out.reserve(32);
    out.push_back(static_cast<char>(version));
    std::visit(
        [&](const auto& msg) {
            out.push_back(static_cast<char>(std::decay_t<decltype(msg)>::id));
            put_varint(out, envelope.request_id);
            encode_fields(out, msg, version);
        },
        envelope.body);
    return out;
}

std::expected<Envelope, std::string> decode_binary(std::string_view bytes, std::uint32_t max_version) {
    // BEGIN SOLUTION(track8): Read version (MinProtocolVersion..max_version), type (1..N, dispatch through `decoders`), request_id, the fields; reject trailing bytes.
    BinaryReader r(bytes);
    std::uint8_t version = 0;
    std::uint8_t type = 0;
    if (!r.read_byte(version) || !r.read_byte(type)) return std::unexpected("message too short");
    if (version < MinProtocolVersion || version > max_version) {
        return std::unexpected(std::format("unsupported protocol version {}", version));
    }
    if (type == 0 || type > decoders.size()) return std::unexpected(std::format("unknown message type {}", type));
    Envelope env;
    if (!get(r, env.request_id)) return std::unexpected(r.error());
    if (!decoders[type - 1](r, env.body, version)) return std::unexpected(r.error());
    if (!r.at_end()) return std::unexpected(std::format("{} unexpected bytes after the message", r.remaining()));
    return env;
    // STUB (void)bytes;
    // STUB (void)max_version;
    // STUB (void)decoders;
    // STUB return std::unexpected("decode_binary not implemented");
    // END SOLUTION
}

}  // namespace chess::net
