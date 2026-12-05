#pragma once
// An opening book: a file of (position, move, weight) entries sorted by a
// 64-bit position key, used through mmap().
//
// Why mmap? The file is read-only and looked up at random. Mapped, it costs
// no read() calls, no copies into our heap and no parse step at startup: the
// kernel pages in only the parts a binary search touches, and every process
// that maps the same file shares the same physical pages (page cache).
//
// File layout (little-endian, as written by write_book):
//   BookHeader   magic "CCBOOK1\0", version 1, entry_size 16, count N
//   BookEntry[N] sorted by key; for one key, the moves of that position
//
// Real engines use the Polyglot format (Zobrist keys); ours is simpler: the
// key is a hash of the first four FEN fields.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/position.hpp"

namespace chess::daemon {

struct BookHeader {
    char magic[8];             // "CCBOOK1\0"
    std::uint32_t version;     // 1
    std::uint32_t entry_size;  // sizeof(BookEntry)
    std::uint64_t count;       // number of entries
};
static_assert(sizeof(BookHeader) == 24);

struct BookEntry {
    std::uint64_t key;     // book_key() of the position
    char move[6];          // UCI move, NUL-padded ("e2e4", "e7e8q")
    std::uint16_t weight;  // how often it was played; higher = better
};
static_assert(sizeof(BookEntry) == 16, "the file format depends on this layout");

inline constexpr char BookMagic[8] = {'C', 'C', 'B', 'O', 'O', 'K', '1', '\0'};

// FNV-1a hash of placement, side to move, castling and en passant (the move
// counters do not change which moves are good).
std::uint64_t book_key(const Position& pos);

struct BookMove {
    std::string move;
    int weight = 0;
};

class OpeningBook {
public:
    // Opens and maps `path`; checks the header and that the size matches.
    static std::expected<OpeningBook, std::string> open(const std::filesystem::path& path);

    OpeningBook() = default;  // an empty book
    OpeningBook(OpeningBook&& other) noexcept;
    OpeningBook& operator=(OpeningBook&& other) noexcept;
    OpeningBook(const OpeningBook&) = delete;
    OpeningBook& operator=(const OpeningBook&) = delete;
    ~OpeningBook();  // munmap

    // The book moves for `pos`, highest weight first. Empty if out of book.
    std::vector<BookMove> lookup(const Position& pos) const;
    std::size_t size() const { return entries_.size(); }

private:
    void* base_ = nullptr;   // the mapping
    std::size_t length_ = 0;
    std::span<const BookEntry> entries_;
};

// Builds entries from text: one opening per line as UCI moves from the start
// position ("e2e4 e7e5 g1f3"); '#' starts a comment. Every (position, move)
// on the way gets +1 weight.
std::expected<std::vector<BookEntry>, std::string> book_from_openings(std::string_view text);

// Sorts, merges duplicates and writes the file atomically (temp file +
// rename), so a daemon that re-maps it on SIGHUP never sees half a file.
std::expected<void, std::string> write_book(const std::filesystem::path& path, std::vector<BookEntry> entries);

}  // namespace chess::daemon
