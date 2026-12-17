/**
 * @file network.cpp
 * @brief Reading, writing and checksumming weights files, and random test networks.
 */
#include "nnue/network.hpp"

#include "nnue/little_endian.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

namespace chess::nnue {

std::string_view to_string(LoadError e) {
    switch (e) {
        case LoadError::CannotOpen: return "cannot open the weights file";
        case LoadError::BadMagic: return "not a Chess NNUE network (bad magic)";
        case LoadError::UnsupportedVersion: return "unsupported network file version";
        case LoadError::ShapeMismatch: return "network shape does not match this build";
        case LoadError::Truncated: return "network file is truncated";
        case LoadError::TrailingBytes: return "network file has trailing bytes";
        case LoadError::BadChecksum: return "network checksum mismatch (corrupted file)";
    }
    return "unknown error";
}

std::uint32_t fnv1a(std::span<const std::byte> bytes) {
    std::uint32_t h = 2166136261u;
    for (std::byte b : bytes) {
        h ^= static_cast<std::uint32_t>(b);
        h *= 16777619u;
    }
    return h;
}

namespace {

void write_payload(const Network& net, LittleEndianWriter& w) {
    w.write_all(net.ft_bias);
    w.write_all(net.ft_weights);
    w.write_all(net.l1_bias);
    w.write_all(net.l1_weights);
    w.write(net.out_bias);
    w.write_all(net.out_weights);
}

}  // namespace

std::expected<std::shared_ptr<const Network>, LoadError> parse_network(std::span<const std::byte> bytes) {
    if (bytes.size() < HeaderBytes) return std::unexpected(LoadError::Truncated);
    if (std::memcmp(bytes.data(), FileMagic.data(), FileMagic.size()) != 0) return std::unexpected(LoadError::BadMagic);
    LittleEndianReader header(bytes.subspan(FileMagic.size(), HeaderBytes - FileMagic.size()));
    const auto version = header.read<std::uint32_t>();
    const auto inputs = header.read<std::uint32_t>();
    const auto hidden = header.read<std::uint32_t>();
    const auto l1 = header.read<std::uint32_t>();
    const auto payload_size = header.read<std::uint32_t>();
    const auto checksum = header.read<std::uint32_t>();
    if (version != FileVersion) return std::unexpected(LoadError::UnsupportedVersion);
    if (inputs != Inputs || hidden != Hidden || l1 != L1 || payload_size != PayloadBytes)
        return std::unexpected(LoadError::ShapeMismatch);
    const std::span<const std::byte> payload = bytes.subspan(HeaderBytes);
    if (payload.size() < PayloadBytes) return std::unexpected(LoadError::Truncated);
    if (payload.size() > PayloadBytes) return std::unexpected(LoadError::TrailingBytes);
    if (fnv1a(payload) != checksum) return std::unexpected(LoadError::BadChecksum);

    auto net = std::make_shared<Network>();
    LittleEndianReader r(payload);
    r.read_into(net->ft_bias);
    r.read_into(net->ft_weights);
    r.read_into(net->l1_bias);
    r.read_into(net->l1_weights);
    net->out_bias = r.read<std::int32_t>();
    r.read_into(net->out_weights);
    return net;
}

std::expected<std::shared_ptr<const Network>, LoadError> load_network(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected(LoadError::CannotOpen);
    std::vector<char> chars{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return parse_network(std::as_bytes(std::span(chars)));
}

std::vector<std::byte> serialize(const Network& net) {
    LittleEndianWriter payload;
    write_payload(net, payload);

    LittleEndianWriter out;
    for (char c : FileMagic) out.write(static_cast<std::uint8_t>(c));
    out.write(FileVersion);
    out.write(static_cast<std::uint32_t>(Inputs));
    out.write(static_cast<std::uint32_t>(Hidden));
    out.write(static_cast<std::uint32_t>(L1));
    out.write(static_cast<std::uint32_t>(payload.bytes().size()));
    out.write(fnv1a(payload.bytes()));
    out.bytes().insert(out.bytes().end(), payload.bytes().begin(), payload.bytes().end());
    return std::move(out.bytes());
}

bool save_network(const Network& net, const std::filesystem::path& path) {
    const std::vector<std::byte> bytes = serialize(net);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

std::shared_ptr<Network> random_network(std::uint64_t seed) {
    // splitmix64: the same numbers on every compiler (std::uniform_int_distribution is not).
    auto next = [state = seed]() mutable {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    };
    auto uniform = [&](int lo, int hi) { return lo + static_cast<int>(next() % static_cast<std::uint64_t>(hi - lo + 1)); };

    auto net = std::make_shared<Network>();
    for (auto& b : net->ft_bias) b = static_cast<std::int16_t>(uniform(-40, 80));
    for (auto& w : net->ft_weights) w = static_cast<std::int16_t>(uniform(-24, 24));
    for (auto& b : net->l1_bias) b = uniform(-2000, 2000);
    for (auto& w : net->l1_weights) w = static_cast<std::int8_t>(uniform(-12, 12));
    for (auto& w : net->out_weights) w = static_cast<std::int8_t>(uniform(-128, 127));
    net->out_bias = uniform(-1000, 1000);
    return net;
}

}  // namespace chess::nnue
