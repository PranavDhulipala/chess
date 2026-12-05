#include "daemon/opening_book.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <utility>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/notation.hpp"
#include "daemon/fd.hpp"

namespace chess::daemon {

std::uint64_t book_key(const Position& pos) {
    const std::string fen = pos.fen();
    // The first four fields: placement, side, castling, en passant.
    std::size_t end = 0;
    for (int spaces = 0; end < fen.size(); ++end) {
        if (fen[end] == ' ' && ++spaces == 4) break;
    }
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a offset basis
    for (std::size_t i = 0; i < end; ++i) {
        h ^= static_cast<unsigned char>(fen[i]);
        h *= 1099511628211ull;  // FNV prime
    }
    return h;
}

std::expected<OpeningBook, std::string> OpeningBook::open(const std::filesystem::path& path) {
    // BEGIN SOLUTION(track6): open (O_CLOEXEC), fstat, mmap read-only, close the fd, then check the header (magic, version, entry size, count vs file size).
    UniqueFd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (!fd) return std::unexpected(errno_message(path.string()));
    struct stat st {};
    if (fstat(fd.get(), &st) != 0) return std::unexpected(errno_message("fstat " + path.string()));
    const auto length = static_cast<std::size_t>(st.st_size);
    if (length < sizeof(BookHeader)) return std::unexpected(path.string() + ": too small to be a book");

    void* base = mmap(nullptr, length, PROT_READ, MAP_PRIVATE, fd.get(), 0);
    if (base == MAP_FAILED) return std::unexpected(errno_message("mmap " + path.string()));
    // The mapping keeps its own reference to the file: the fd can go now
    // (UniqueFd closes it on return), and even deleting the file is safe.

    OpeningBook book;
    book.base_ = base;
    book.length_ = length;
    // Lookups are binary searches: random access, so don't read ahead.
    madvise(base, length, MADV_RANDOM);

    BookHeader header{};
    std::memcpy(&header, base, sizeof(header));  // memcpy: no alignment or aliasing assumptions
    if (std::memcmp(header.magic, BookMagic, sizeof(BookMagic)) != 0) return std::unexpected(path.string() + ": not a ChessCpp book (bad magic)");
    if (header.version != 1) return std::unexpected(path.string() + ": unsupported book version " + std::to_string(header.version));
    if (header.entry_size != sizeof(BookEntry)) return std::unexpected(path.string() + ": unexpected entry size");
    // Check the count against the real size: never trust a length field in a file.
    if (header.count > (length - sizeof(BookHeader)) / sizeof(BookEntry) ||
        sizeof(BookHeader) + header.count * sizeof(BookEntry) != length) {
        return std::unexpected(path.string() + ": truncated or corrupt (count does not match file size)");
    }
    // mmap returns page-aligned memory and the header is 24 bytes, so the
    // entries are 8-byte aligned: viewing them as BookEntry is fine.
    book.entries_ = {reinterpret_cast<const BookEntry*>(static_cast<const char*>(base) + sizeof(BookHeader)),
                     static_cast<std::size_t>(header.count)};
    return book;
    // STUB (void)path;
    // STUB return std::unexpected("TODO(track6): OpeningBook::open");
    // END SOLUTION
}

OpeningBook::OpeningBook(OpeningBook&& other) noexcept
    : base_(std::exchange(other.base_, nullptr)),
      length_(std::exchange(other.length_, 0)),
      entries_(std::exchange(other.entries_, {})) {}

OpeningBook& OpeningBook::operator=(OpeningBook&& other) noexcept {
    if (this != &other) {
        if (base_) munmap(base_, length_);
        base_ = std::exchange(other.base_, nullptr);
        length_ = std::exchange(other.length_, 0);
        entries_ = std::exchange(other.entries_, {});
    }
    return *this;
}

OpeningBook::~OpeningBook() {
    if (base_) munmap(base_, length_);
}

std::vector<BookMove> OpeningBook::lookup(const Position& pos) const {
    std::vector<BookMove> moves;
    // BEGIN SOLUTION(track6): Binary-search the sorted entries for this position's key; return its moves, highest weight first.
    const std::uint64_t key = book_key(pos);
    // Heterogeneous comparison: one side is an entry, the other a bare key.
    struct ByKey {
        bool operator()(const BookEntry& e, std::uint64_t k) const { return e.key < k; }
        bool operator()(std::uint64_t k, const BookEntry& e) const { return k < e.key; }
    };
    const auto [first, last] = std::equal_range(entries_.begin(), entries_.end(), key, ByKey{});
    for (auto it = first; it != last; ++it) {
        moves.push_back({std::string(it->move, strnlen(it->move, sizeof(it->move))), it->weight});
    }
    std::ranges::stable_sort(moves, std::greater{}, &BookMove::weight);
    // STUB (void)pos;
    // END SOLUTION
    return moves;
}

std::expected<std::vector<BookEntry>, std::string> book_from_openings(std::string_view text) {
    std::vector<BookEntry> entries;
    std::istringstream in{std::string(text)};
    std::string line;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        if (const auto hash = line.find('#'); hash != std::string::npos) line.erase(hash);
        std::istringstream words(line);
        Position pos = Position::start();
        std::string word;
        while (words >> word) {
            const auto move = parse_uci(pos, word);
            if (!move) return std::unexpected("line " + std::to_string(lineno) + ": illegal move " + word);
            BookEntry e{};
            e.key = book_key(pos);
            const std::string uci = to_uci(*move);
            std::memcpy(e.move, uci.data(), std::min(uci.size(), sizeof(e.move)));
            e.weight = 1;
            entries.push_back(e);
            pos.make_move(*move);
        }
    }
    return entries;
}

std::expected<void, std::string> write_book(const std::filesystem::path& path, std::vector<BookEntry> entries) {
    auto less = [](const BookEntry& a, const BookEntry& b) {
        if (a.key != b.key) return a.key < b.key;
        return std::memcmp(a.move, b.move, sizeof(a.move)) < 0;
    };
    std::ranges::sort(entries, less);
    std::vector<BookEntry> merged;
    for (const auto& e : entries) {
        if (!merged.empty() && merged.back().key == e.key && std::memcmp(merged.back().move, e.move, sizeof(e.move)) == 0) {
            const int w = merged.back().weight + e.weight;
            merged.back().weight = static_cast<std::uint16_t>(std::min(w, int{std::numeric_limits<std::uint16_t>::max()}));
        } else {
            merged.push_back(e);
        }
    }

    BookHeader header{};
    std::memcpy(header.magic, BookMagic, sizeof(BookMagic));
    header.version = 1;
    header.entry_size = sizeof(BookEntry);
    header.count = merged.size();

    auto tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return std::unexpected("cannot write " + tmp.string());
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        out.write(reinterpret_cast<const char*>(merged.data()), static_cast<std::streamsize>(merged.size() * sizeof(BookEntry)));
        if (!out.flush()) return std::unexpected("write failed: " + tmp.string());
    }
    // rename() replaces the old file atomically: readers that mapped the old
    // one keep their (unlinked) copy until they munmap it.
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) return std::unexpected("rename " + tmp.string() + ": " + ec.message());
    return {};
}

}  // namespace chess::daemon
