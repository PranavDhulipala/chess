/**
 * @file little_endian.hpp
 * @brief Reading and writing little-endian integers in byte buffers, whatever
 *        the host's byte order. Used by the weights file and the training-data file.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

namespace chess::nnue {

/**
 * @brief Reads little-endian integers from a byte buffer. The value is
 *        assembled with shifts, never by copying memory, so the host's byte
 *        order does not matter. The caller checks the size first: reads are
 *        not bounds-checked.
 */
class LittleEndianReader {
public:
    /**
     * @brief Starts reading at the first byte.
     * @param bytes The buffer; it must outlive the reader.
     */
    explicit LittleEndianReader(std::span<const std::byte> bytes) : bytes_(bytes) {}

    /**
     * @brief Reads the next integer.
     * @return The value, sizeof(T) bytes, least significant first.
     */
    template <class T>
    T read() {
        static_assert(std::is_integral_v<T>);
        using U = std::make_unsigned_t<T>;
        std::uint64_t v = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i)
            v |= static_cast<std::uint64_t>(bytes_[pos_ + i]) << (8 * i);
        pos_ += sizeof(T);
        // unsigned -> signed is a modulo-2^N conversion since C++20: -1 stays -1.
        return static_cast<T>(static_cast<U>(v));
    }

    /**
     * @brief Reads one integer per element of an array.
     * @param out The array to fill.
     */
    template <class T, std::size_t N>
    void read_into(std::array<T, N>& out) {
        for (T& x : out) x = read<T>();
    }

    /**
     * @brief Skips bytes (reserved fields).
     * @param n How many.
     */
    void skip(std::size_t n) { pos_ += n; }

private:
    std::span<const std::byte> bytes_;
    std::size_t pos_ = 0;
};

/**
 * @brief Appends little-endian integers to a growing byte buffer.
 */
class LittleEndianWriter {
public:
    /**
     * @brief Appends one integer, least significant byte first.
     * @param value The integer.
     */
    template <class T>
    void write(T value) {
        static_assert(std::is_integral_v<T>);
        using U = std::make_unsigned_t<T>;
        const auto v = static_cast<U>(value);
        for (std::size_t i = 0; i < sizeof(T); ++i) bytes_.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
    }

    /**
     * @brief Appends every element of an array.
     * @param values The array.
     */
    template <class T, std::size_t N>
    void write_all(const std::array<T, N>& values) {
        for (T x : values) write(x);
    }

    /**
     * @brief The bytes written so far.
     * @return The buffer (move it out when done).
     */
    std::vector<std::byte>& bytes() { return bytes_; }

private:
    std::vector<std::byte> bytes_;
};

}  // namespace chess::nnue
