#include "nnue/network.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <type_traits>

namespace chess::nnue {

std::string_view to_string(LoadError e) {
    switch (e) {
        case LoadError::CannotOpen: return "cannot open the weights file";
        case LoadError::BadMagic: return "not a ChessCpp network (bad magic)";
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

// Reads little-endian integers from a byte buffer, whatever the host's byte
// order: the value is assembled with shifts, never by copying memory.
class LittleEndianReader {
public:
    explicit LittleEndianReader(std::span<const std::byte> bytes) : bytes_(bytes) {}

    template <class T>
    T read() {
        static_assert(std::is_integral_v<T>);
        // BEGIN SOLUTION(track10): Assemble an integer of sizeof(T) bytes, least significant byte first.
        using U = std::make_unsigned_t<T>;
        std::uint64_t v = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i)
            v |= static_cast<std::uint64_t>(bytes_[pos_ + i]) << (8 * i);
        pos_ += sizeof(T);
        // unsigned -> signed is a modulo-2^N conversion since C++20: -1 stays -1.
        return static_cast<T>(static_cast<U>(v));
        // STUB pos_ += sizeof(T);
        // STUB return T{};
        // END SOLUTION
    }
    template <class T, std::size_t N>
    void read_into(std::array<T, N>& out) {
        for (T& x : out) x = read<T>();
    }

private:
    std::span<const std::byte> bytes_;
    std::size_t pos_ = 0;
};

class LittleEndianWriter {
public:
    template <class T>
    void write(T value) {
        using U = std::make_unsigned_t<T>;
        const auto v = static_cast<U>(value);
        for (std::size_t i = 0; i < sizeof(T); ++i) bytes_.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
    }
    template <class T, std::size_t N>
    void write_all(const std::array<T, N>& values) {
        for (T x : values) write(x);
    }
    std::vector<std::byte>& bytes() { return bytes_; }

private:
    std::vector<std::byte> bytes_;
};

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
    // BEGIN SOLUTION(track10): Validate the header (size, magic, version, shape, payload size, checksum) before trusting any byte of the payload.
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
    // STUB const std::span<const std::byte> payload = bytes.subspan(std::min(bytes.size(), HeaderBytes));
    // STUB if (payload.size() != PayloadBytes) return std::unexpected(LoadError::Truncated);
    // END SOLUTION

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
