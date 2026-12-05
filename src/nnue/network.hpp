#pragma once
// The quantized network and its weights file (track 10).
//
// Weights file, version 1 (all integers little-endian, whatever the CPU):
//
//   offset  size  field
//   0       4     magic "CCNN"
//   4       4     u32 version (1)
//   8       4     u32 inputs  (768)
//   12      4     u32 hidden  (256)
//   16      4     u32 l1      (32)
//   20      4     u32 payload size in bytes
//   24      4     u32 FNV-1a checksum of the payload
//   28      ...   payload, in this order:
//                   i16 ft_bias[hidden]
//                   i16 ft_weights[inputs][hidden]
//                   i32 l1_bias[l1]
//                   i8  l1_weights[l1][2*hidden]
//                   i32 out_bias
//                   i8  out_weights[l1]
//
// python/nnue_train.py writes the same format (numpy '<i2', '<i4', 'i1').

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "nnue/layout.hpp"

namespace chess::nnue {

inline constexpr std::array<char, 4> FileMagic{'C', 'C', 'N', 'N'};
inline constexpr std::uint32_t FileVersion = 1;
inline constexpr std::size_t HeaderBytes = 28;
inline constexpr std::size_t PayloadBytes = 2 * Hidden + 2 * Inputs * Hidden + 4 * L1 + 2 * Hidden * L1 + 4 + L1;

// ~400 KB: always allocate on the heap (std::make_shared / make_unique).
// The arrays are 64-byte aligned (one cache line; also what AVX-512 wants).
struct Network {
    alignas(64) std::array<std::int16_t, Hidden> ft_bias{};
    alignas(64) std::array<std::int16_t, Inputs * Hidden> ft_weights{};
    alignas(64) std::array<std::int32_t, L1> l1_bias{};
    alignas(64) std::array<std::int8_t, L1 * 2 * Hidden> l1_weights{};
    alignas(64) std::array<std::int8_t, L1> out_weights{};
    std::int32_t out_bias = 0;

    NetworkView view() const {
        return {ft_bias.data(), ft_weights.data(), l1_bias.data(), l1_weights.data(), out_weights.data(), out_bias};
    }
    bool operator==(const Network&) const = default;
};

enum class LoadError {
    CannotOpen,
    BadMagic,            // not a ChessCpp network file
    UnsupportedVersion,  // a newer (or older) format
    ShapeMismatch,       // a network of another size
    Truncated,           // fewer bytes than the header promises
    TrailingBytes,       // more bytes than the header promises
    BadChecksum,         // the payload was corrupted
};
std::string_view to_string(LoadError e);

// Parses a whole weights file held in memory.
std::expected<std::shared_ptr<const Network>, LoadError> parse_network(std::span<const std::byte> bytes);
std::expected<std::shared_ptr<const Network>, LoadError> load_network(const std::filesystem::path& path);

std::vector<std::byte> serialize(const Network& net);
// False if the file can't be written.
bool save_network(const Network& net, const std::filesystem::path& path);

// FNV-1a, 32 bit: tiny, and good enough to catch a corrupted download.
std::uint32_t fnv1a(std::span<const std::byte> bytes);

// A deterministic pseudo-random network (for tests and benchmarks): weights
// spread so that some activations clip at 0, some at QA, some in between.
std::shared_ptr<Network> random_network(std::uint64_t seed);

}  // namespace chess::nnue
