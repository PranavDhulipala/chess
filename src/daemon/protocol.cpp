#include "daemon/protocol.hpp"

#include <charconv>
#include <cstdlib>
#include <filesystem>

#include <unistd.h>

#include "security/bounded.hpp"

namespace chess::daemon {

std::optional<std::string> LineBuffer::next_line() {
    const auto nl = data_.find('\n', start_);
    if (nl == std::string::npos) {
        if (start_ > 0 && start_ == data_.size()) {  // everything consumed: reuse the storage
            data_.clear();
            start_ = 0;
        }
        return std::nullopt;
    }
    std::string line = data_.substr(start_, nl - start_);
    start_ = nl + 1;
    if (start_ > 4096 && start_ * 2 > data_.size()) {  // compact now and then, not per line (O(n^2))
        data_.erase(0, start_);
        start_ = 0;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return line;
}

bool LineBuffer::overflowed() const {
    const auto nl = data_.rfind('\n');
    const std::size_t tail_start = (nl == std::string::npos || nl < start_) ? start_ : nl + 1;
    return data_.size() - tail_start > max_line_;
}

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

// Splits off the first word.
std::string_view take_word(std::string_view& s) {
    s = trim(s);
    const auto sp = s.find_first_of(" \t");
    const auto word = s.substr(0, sp);
    s = sp == std::string_view::npos ? std::string_view{} : s.substr(sp);
    s = trim(s);
    return word;
}

std::optional<int> to_int(std::string_view s) {
    int v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size()) return std::nullopt;
    return v;
}

// Track 11: syntax checks at the boundary, before anything else sees the text.
// A FEN is short and uses few characters; a UCI move is 4 or 5 of them.
std::optional<std::string> check_fen_field(std::string_view fen) {
    // BEGIN SOLUTION(track11): Reject a FEN field longer than MaxFenLength or containing anything but the FEN alphabet (pieces, digits, '/', '-', ' ', w/b, KQkq, a-h).
    if (fen.size() > MaxFenLength) return "invalid FEN: longer than " + std::to_string(MaxFenLength) + " characters";
    constexpr std::string_view alphabet = "pnbrqkPNBRQK0123456789/- wabcdefgh";
    if (fen.find_first_not_of(alphabet) != std::string_view::npos) return std::string("invalid FEN: a character outside the FEN alphabet");
    // STUB (void)fen;
    // END SOLUTION
    return std::nullopt;
}

bool looks_like_uci_move(std::string_view m) {
    if (m.size() != 4 && m.size() != 5) return false;
    const auto file = [](char c) { return c >= 'a' && c <= 'h'; };
    const auto rank = [](char c) { return c >= '1' && c <= '8'; };
    if (!file(m[0]) || !rank(m[1]) || !file(m[2]) || !rank(m[3])) return false;
    return m.size() == 4 || std::string_view("nbrq").contains(m[4]);
}

}  // namespace

std::expected<Request, std::string> parse_request(std::string_view line) {
    if (!security::is_printable_ascii(line, /*allow_tab=*/true)) return std::unexpected("request contains control or non-ASCII bytes");
    std::string_view rest = line;
    const auto verb = take_word(rest);
    if (verb.empty()) return std::unexpected("empty request");
    if (verb == "ping") return PingRequest{};
    if (verb == "stats") return StatsRequest{};
    if (verb == "quit") return QuitRequest{};
    if (verb == "book" || verb == "eval") {
        if (rest.empty()) return std::unexpected(std::string(verb) + ": missing FEN");
        if (auto bad = check_fen_field(rest)) return std::unexpected(*bad);
        if (verb == "book") return BookRequest{std::string(rest)};
        return EvalRequest{std::string(rest)};
    }
    if (verb == "annotate") {
        const auto move = take_word(rest);
        if (move.empty() || rest.empty()) return std::unexpected("usage: annotate MOVE FEN");
        if (!looks_like_uci_move(move)) return std::unexpected("annotate: MOVE must be a UCI move such as e2e4 or e7e8q");
        if (auto bad = check_fen_field(rest)) return std::unexpected(*bad);
        return AnnotateRequest{std::string(move), std::string(rest)};
    }
    if (verb == "analyze") {
        AnalyzeRequest req;
        // key=value options come first; the FEN (which contains spaces) is the rest.
        for (;;) {
            std::string_view peek = rest;
            const auto word = take_word(peek);
            const auto eq = word.find('=');
            if (eq == std::string_view::npos) break;
            const auto key = word.substr(0, eq);
            const auto value = to_int(word.substr(eq + 1));
            if (!value || *value <= 0) return std::unexpected("analyze: bad value in " + std::string(word));
            if (key == "movetime") req.movetime = std::chrono::milliseconds(*value);
            else if (key == "multipv") req.multipv = *value;
            else return std::unexpected("analyze: unknown option " + std::string(key));
            rest = peek;
        }
        if (rest.empty()) return std::unexpected("analyze: missing FEN");
        if (req.multipv > 10) return std::unexpected("analyze: multipv must be 1..10");
        if (req.movetime && *req.movetime > std::chrono::seconds(60)) return std::unexpected("analyze: movetime must be at most 60000");
        if (auto bad = check_fen_field(rest)) return std::unexpected(*bad);
        req.fen = std::string(rest);
        return req;
    }
    return std::unexpected("unknown request \"" + std::string(verb) + "\" (try: ping, analyze, book, eval, annotate, stats, quit)");
}

std::string default_socket_path() {
    if (const char* p = std::getenv("CHESS_ANALYZERD_SOCKET"); p && *p) return p;
    if (geteuid() == 0) return std::string(SystemSocketPath);
    if (const char* x = std::getenv("XDG_RUNTIME_DIR"); x && *x) return std::string(x) + "/chess-analyzerd.sock";
    return "/tmp/chess-analyzerd-" + std::to_string(geteuid()) + ".sock";
}

std::string default_client_socket_path() {
    if (const char* p = std::getenv("CHESS_ANALYZERD_SOCKET"); p && *p) return p;
    std::error_code ec;
    if (std::filesystem::exists(SystemSocketPath, ec)) return std::string(SystemSocketPath);
    return default_socket_path();
}

}  // namespace chess::daemon
