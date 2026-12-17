/**
 * @file network.hpp
 * @brief The quantized network and its weights file.
 *
 * Weights file, version 1 (all integers little-endian, whatever the CPU):
 *
 *   offset  size  field
 *   0       4     magic "CCNN"
 *   4       4     u32 version (1)
 *   8       4     u32 inputs  (768)
 *   12      4     u32 hidden  (256)
 *   16      4     u32 l1      (32)
 *   20      4     u32 payload size in bytes
 *   24      4     u32 FNV-1a checksum of the payload
 *   28      ...   payload, in this order:
 *                   i16 ft_bias[hidden]
 *                   i16 ft_weights[inputs][hidden]
 *                   i32 l1_bias[l1]
 *                   i8  l1_weights[l1][2*hidden]
 *                   i32 out_bias
 *                   i8  out_weights[l1]
 */
#pragma once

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

/**
 * @brief The quantized weights of the network (see layout.hpp for the shape).
 * @note About 400 KB: always allocate it on the heap (std::make_shared or
 *       std::make_unique). The arrays are 64-byte aligned (one cache line;
 *       also what AVX-512 wants).
 */
struct Network {
    alignas(64) std::array<std::int16_t, Hidden> ft_bias{};
    alignas(64) std::array<std::int16_t, std::size_t{Inputs} * Hidden> ft_weights{};  // feature-major
    alignas(64) std::array<std::int32_t, L1> l1_bias{};
    alignas(64) std::array<std::int8_t, std::size_t{L1} * 2 * Hidden> l1_weights{};  // row-major, one row per output
    alignas(64) std::array<std::int8_t, L1> out_weights{};
    std::int32_t out_bias = 0;

    /** @brief A raw-pointer view for the kernels; valid while this network lives. */
    NetworkView view() const {
        return {ft_bias.data(), ft_weights.data(), l1_bias.data(), l1_weights.data(), out_weights.data(), out_bias};
    }
    bool operator==(const Network&) const = default;
};

/** @brief Why a weights file was rejected. */
enum class LoadError {
    CannotOpen,
    BadMagic,            // not a network file of this program
    UnsupportedVersion,  // a newer (or older) format
    ShapeMismatch,       // a network of another size
    Truncated,           // fewer bytes than the header promises
    TrailingBytes,       // more bytes than the header promises
    BadChecksum,         // the payload was corrupted
};

/** @brief A short English description of a load error, for messages. */
std::string_view to_string(LoadError e);

/**
 * @brief Parses a whole weights file held in memory.
 * @param bytes The file's contents.
 * @return The network, or why the bytes aren't a valid file for this build.
 */
std::expected<std::shared_ptr<const Network>, LoadError> parse_network(std::span<const std::byte> bytes);

/**
 * @brief Reads and parses a weights file.
 * @param path The file.
 * @return The network, or why it couldn't be loaded.
 */
std::expected<std::shared_ptr<const Network>, LoadError> load_network(const std::filesystem::path& path);

/**
 * @brief Writes a network in the weights-file format.
 * @param net The network.
 * @return The whole file, header included (HeaderBytes + PayloadBytes bytes).
 */
std::vector<std::byte> serialize(const Network& net);

/**
 * @brief Saves a network to a weights file, replacing any existing file.
 * @param net The network.
 * @param path The file to write.
 * @return False if the file can't be written.
 */
bool save_network(const Network& net, const std::filesystem::path& path);

/**
 * @brief FNV-1a, 32 bit: tiny, and good enough to catch a corrupted download.
 * @param bytes The data to hash.
 * @return The hash.
 */
std::uint32_t fnv1a(std::span<const std::byte> bytes);

/**
 * @brief A deterministic pseudo-random network, for tests and benchmarks.
 *
 * The weights are spread so that some activations clip at 0, some at QA, and
 * some fall in between. The same seed gives the same network on every compiler.
 * @param seed The seed.
 * @return A new network.
 */
std::shared_ptr<Network> random_network(std::uint64_t seed);

}  // namespace chess::nnue
