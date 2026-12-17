/**
 * @file data_file.hpp
 * @brief The .cctd training-data file: labelled positions, 32 bytes each.
 *
 * All integers little-endian, whatever the CPU:
 *
 *   header (32 bytes)
 *     0   4  magic "CCTD"
 *     4   4  u32 version (1)
 *     8   4  u32 record size in bytes (32)
 *     12  8  u64 record count
 *     20  12 zero (reserved)
 *
 *   record (32 bytes)
 *     0   8  u64 occupancy     bit s set = square s occupied (a1 = 0, h8 = 63)
 *     8   16 u8  pieces[16]    one 4-bit code per set bit, in square order,
 *                              low nibble first; code = color * 6 + (type - 1)
 *     24  2  i16 score         centipawns, side to move's view
 *     26  1  u8  result        0 loss, 1 draw, 2 win (side to move), 255 unknown
 *     27  1  u8  side to move  0 White, 1 Black
 *     28  1  u8  castling      the CastlingRights bits (KQkq = 1 2 4 8)
 *     29  1  u8  en passant    0..63, 64 = none
 *     30  2  u16 fullmove number
 *
 * A record holds a whole position (minus the halfmove clock), so old data
 * can be relabelled later; the training loop reads the features straight
 * from the occupancy and nibbles, without building a Position.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/position.hpp"
#include "nnue/train/sample.hpp"

namespace chess::nnue::train {

/** @brief The file's magic bytes. */
inline constexpr std::array<char, 4> DataMagic{'C', 'C', 'T', 'D'};
/** @brief The format version this code reads and writes. */
inline constexpr std::uint32_t DataVersion = 1;
/** @brief Header size in bytes. */
inline constexpr std::size_t DataHeaderBytes = 32;
/** @brief Record size in bytes. */
inline constexpr std::size_t RecordBytes = 32;
/** @brief The `result` of random-game data: the game's outcome is not known. */
inline constexpr std::uint8_t UnknownResult = 255;

/**
 * @brief One labelled position (the fields of the record layout above).
 */
struct Record {
    std::uint64_t occupancy = 0;          // bit s = square s occupied
    std::array<std::uint8_t, 16> pieces{};  // 4-bit piece codes, square order, low nibble first
    std::int16_t score = 0;               // centipawns, side to move's view
    std::uint8_t result = UnknownResult;  // 0 loss, 1 draw, 2 win, 255 unknown
    std::uint8_t side_to_move = 0;        // 0 White, 1 Black
    std::uint8_t castling = 0;            // CastlingRights bits
    std::uint8_t ep_square = 64;          // 0..63, 64 = none
    std::uint16_t fullmove = 1;           // fullmove number

    /**
     * @brief Field-wise equality.
     * @return True if all fields are equal.
     */
    bool operator==(const Record&) const = default;
};

/**
 * @brief Packs a position and its label.
 * @param pos The position.
 * @param score_cp Its score, centipawns from the side to move's view (clamped to int16).
 * @param result The game result for the side to move, or UnknownResult.
 * @return The record.
 */
Record make_record(const Position& pos, int score_cp, std::uint8_t result = UnknownResult);

/**
 * @brief Rebuilds the position (halfmove clock 0).
 * @param r The record.
 * @return The position, or an error message if the record is not a legal position.
 */
std::expected<Position, std::string> record_position(const Record& r);

/**
 * @brief The training sample of a record, read straight from the occupancy
 *        and piece codes (no Position): the same features as
 *        nnue::active_features on the rebuilt position.
 * @param r The record.
 * @return The sample, target from the record's score.
 */
Sample record_sample(const Record& r);

/**
 * @brief Why a training-data file was rejected.
 */
enum class DataError {
    CannotOpen,
    BadMagic,            // not a .cctd file
    UnsupportedVersion,  // another format version
    BadRecordSize,       // records of another size
    Truncated,           // fewer bytes than the header promises
    TrailingBytes,       // more bytes than the header promises
    BadRecord,           // a record that cannot be a position (piece code, counts, flags)
};

/**
 * @brief A message for an error.
 * @param e The error.
 * @return Text for the user.
 */
std::string_view to_string(DataError e);

/**
 * @brief The whole file in memory.
 * @param records The records.
 * @return Header plus records.
 */
std::vector<std::byte> serialize_data(std::span<const Record> records);

/**
 * @brief Parses a whole file held in memory.
 * @param bytes The file's bytes.
 * @return The records, or why the file was rejected.
 */
std::expected<std::vector<Record>, DataError> parse_data(std::span<const std::byte> bytes);

/**
 * @brief Writes a file.
 * @param records The records.
 * @param path Where.
 * @return False if the file cannot be written.
 */
bool write_data(std::span<const Record> records, const std::filesystem::path& path);

/**
 * @brief Reads a file.
 * @param path The file.
 * @return The records, or why the file was rejected.
 */
std::expected<std::vector<Record>, DataError> read_data(const std::filesystem::path& path);

}  // namespace chess::nnue::train
