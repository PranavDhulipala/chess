/**
 * @file data_file.cpp
 * @brief Packing positions into .cctd records, and the file itself.
 */
#include "nnue/train/data_file.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

#include "nnue/features.hpp"
#include "nnue/little_endian.hpp"

namespace chess::nnue::train {

namespace {

constexpr std::uint8_t piece_code(Piece p) {
    return static_cast<std::uint8_t>((p.color == Color::White ? 0 : 6) + static_cast<int>(p.type) - 1);
}
constexpr Piece piece_of(int code) {
    return Piece{static_cast<PieceType>(code % 6 + 1), code < 6 ? Color::White : Color::Black};
}
// The code of the k-th occupied square: nibble k, low nibble first.
constexpr int nibble(const Record& r, int k) {
    const std::uint8_t byte = r.pieces[static_cast<std::size_t>(k / 2)];
    return k % 2 == 0 ? (byte & 0x0F) : (byte >> 4);
}

bool valid(const Record& r) {
    const int n = std::popcount(r.occupancy);
    if (n > MaxActive) return false;
    for (int k = 0; k < 2 * 16; ++k) {
        // Used nibbles hold a piece code (0..11); unused ones must be zero, so
        // one position has exactly one encoding.
        if (k < n ? nibble(r, k) >= 12 : nibble(r, k) != 0) return false;
    }
    const bool result_ok = r.result <= 2 || r.result == UnknownResult;
    return result_ok && r.side_to_move <= 1 && r.castling <= 15 && r.ep_square <= 64;
}

}  // namespace

Record make_record(const Position& pos, int score_cp, std::uint8_t result) {
    Record r;
    int k = 0;
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (p.empty() || k >= MaxActive) continue;
        r.occupancy |= std::uint64_t{1} << s;
        const std::uint8_t code = piece_code(p);
        r.pieces[static_cast<std::size_t>(k / 2)] |= static_cast<std::uint8_t>(k % 2 == 0 ? code : code << 4);
        ++k;
    }
    r.score = static_cast<std::int16_t>(std::clamp(score_cp, int{std::numeric_limits<std::int16_t>::min()},
                                                   int{std::numeric_limits<std::int16_t>::max()}));
    r.result = result;
    r.side_to_move = pos.side_to_move() == Color::White ? 0 : 1;
    r.castling = pos.castling_rights();
    r.ep_square = static_cast<std::uint8_t>(pos.en_passant_square() == NoSquare ? 64 : pos.en_passant_square());
    r.fullmove = static_cast<std::uint16_t>(std::clamp(pos.fullmove_number(), 1, 65535));
    return r;
}

std::expected<Position, std::string> record_position(const Record& r) {
    if (!valid(r)) return std::unexpected("not a valid record");
    // Through FEN: slow, but this is not the training loop, and from_fen
    // checks that the result is a legal position.
    std::array<Piece, 64> board{};
    int k = 0;
    for (Square s = 0; s < 64; ++s)
        if ((r.occupancy >> s) & 1) board[static_cast<std::size_t>(s)] = piece_of(nibble(r, k++));
    std::string fen;
    for (int rank = 7; rank >= 0; --rank) {
        int empty = 0;
        for (int file = 0; file < 8; ++file) {
            const Piece p = board[static_cast<std::size_t>(make_square(file, rank))];
            if (p.empty()) {
                ++empty;
                continue;
            }
            if (empty > 0) fen += static_cast<char>('0' + empty);
            empty = 0;
            fen += to_char(p);
        }
        if (empty > 0) fen += static_cast<char>('0' + empty);
        if (rank > 0) fen += '/';
    }
    fen += r.side_to_move == 0 ? " w " : " b ";
    std::string castling;
    if (r.castling & WhiteKingSide) castling += 'K';
    if (r.castling & WhiteQueenSide) castling += 'Q';
    if (r.castling & BlackKingSide) castling += 'k';
    if (r.castling & BlackQueenSide) castling += 'q';
    fen += castling.empty() ? "-" : castling;
    fen += ' ';
    fen += r.ep_square == 64 ? std::string("-") : square_name(r.ep_square);
    fen += " 0 " + std::to_string(r.fullmove);
    return Position::from_fen(fen);
}

Sample record_sample(const Record& r) {
    Sample s;
    const Color stm = r.side_to_move == 0 ? Color::White : Color::Black;
    std::uint64_t bits = r.occupancy;
    int k = 0;
    // Set bits in square order: the same order as active_features.
    while (bits != 0 && k < MaxActive) {
        const Square sq = std::countr_zero(bits);
        bits &= bits - 1;
        const Piece p = piece_of(nibble(r, k));
        s.stm[static_cast<std::size_t>(k)] = feature_index(stm, p, sq);
        s.nstm[static_cast<std::size_t>(k)] = feature_index(~stm, p, sq);
        ++k;
    }
    s.count = static_cast<std::uint8_t>(k);
    s.target = target_from_cp(r.score);
    return s;
}

std::string_view to_string(DataError e) {
    switch (e) {
        case DataError::CannotOpen: return "cannot open the training-data file";
        case DataError::BadMagic: return "not a training-data file (bad magic)";
        case DataError::UnsupportedVersion: return "unsupported training-data version";
        case DataError::BadRecordSize: return "training-data records have an unexpected size";
        case DataError::Truncated: return "training-data file is truncated";
        case DataError::TrailingBytes: return "training-data file has trailing bytes";
        case DataError::BadRecord: return "training-data file holds an invalid record";
    }
    return "unknown error";
}

std::vector<std::byte> serialize_data(std::span<const Record> records) {
    LittleEndianWriter w;
    for (char c : DataMagic) w.write(static_cast<std::uint8_t>(c));
    w.write(DataVersion);
    w.write(static_cast<std::uint32_t>(RecordBytes));
    w.write(static_cast<std::uint64_t>(records.size()));
    for (int i = 0; i < 12; ++i) w.write(std::uint8_t{0});
    for (const Record& r : records) {
        w.write(r.occupancy);
        w.write_all(r.pieces);
        w.write(r.score);
        w.write(r.result);
        w.write(r.side_to_move);
        w.write(r.castling);
        w.write(r.ep_square);
        w.write(r.fullmove);
    }
    return std::move(w.bytes());
}

std::expected<std::vector<Record>, DataError> parse_data(std::span<const std::byte> bytes) {
    if (bytes.size() < DataHeaderBytes) return std::unexpected(DataError::Truncated);
    if (std::memcmp(bytes.data(), DataMagic.data(), DataMagic.size()) != 0) return std::unexpected(DataError::BadMagic);
    LittleEndianReader header(bytes.subspan(DataMagic.size(), DataHeaderBytes - DataMagic.size()));
    const auto version = header.read<std::uint32_t>();
    const auto record_bytes = header.read<std::uint32_t>();
    const auto count = header.read<std::uint64_t>();
    if (version != DataVersion) return std::unexpected(DataError::UnsupportedVersion);
    if (record_bytes != RecordBytes) return std::unexpected(DataError::BadRecordSize);
    const std::span<const std::byte> body = bytes.subspan(DataHeaderBytes);
    // Compare by division: count * 32 could overflow for a hostile count.
    if (count > body.size() / RecordBytes) return std::unexpected(DataError::Truncated);
    if (body.size() != count * RecordBytes) return std::unexpected(DataError::TrailingBytes);

    std::vector<Record> out(static_cast<std::size_t>(count));
    LittleEndianReader in(body);
    for (Record& r : out) {
        r.occupancy = in.read<std::uint64_t>();
        in.read_into(r.pieces);
        r.score = in.read<std::int16_t>();
        r.result = in.read<std::uint8_t>();
        r.side_to_move = in.read<std::uint8_t>();
        r.castling = in.read<std::uint8_t>();
        r.ep_square = in.read<std::uint8_t>();
        r.fullmove = in.read<std::uint16_t>();
        if (!valid(r)) return std::unexpected(DataError::BadRecord);
    }
    return out;
}

bool write_data(std::span<const Record> records, const std::filesystem::path& path) {
    const std::vector<std::byte> bytes = serialize_data(records);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

std::expected<std::vector<Record>, DataError> read_data(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected(DataError::CannotOpen);
    std::vector<char> chars{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return parse_data(std::as_bytes(std::span(chars)));
}

}  // namespace chess::nnue::train
