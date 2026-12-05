#include "engine/uci.hpp"

#include <charconv>
#include <format>

namespace chess {

std::vector<std::string_view> split_words(std::string_view line) {
    std::vector<std::string_view> words;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && line[i] == ' ') ++i;
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ') ++i;
        if (i > start) words.push_back(line.substr(start, i - start));
    }
    return words;
}

namespace {

std::optional<int> to_int(std::string_view s) {
    int v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) return std::nullopt;
    return v;
}

}  // namespace

std::string to_string(const Score& s) {
    if (s.is_mate()) return std::format("#{}", s.value);
    return std::format("{:+.2f}", s.value / 100.0);
}

std::optional<InfoLine> parse_info(std::string_view line) {
    // BEGIN SOLUTION(track4): Walk the words of an "info" line; read depth, multipv, score cp/mate and the pv moves.
    const auto w = split_words(line);
    if (w.empty() || w[0] != "info") return std::nullopt;
    InfoLine info;
    bool has_score = false;
    for (std::size_t i = 1; i < w.size(); ++i) {
        const auto next_int = [&]() -> std::optional<int> { return i + 1 < w.size() ? to_int(w[i + 1]) : std::nullopt; };
        if (w[i] == "depth") {
            if (auto v = next_int()) info.depth = *v, ++i;
        } else if (w[i] == "multipv") {
            if (auto v = next_int()) info.multipv = *v, ++i;
        } else if (w[i] == "score" && i + 2 < w.size()) {
            const auto v = to_int(w[i + 2]);
            if (!v) return std::nullopt;
            if (w[i + 1] == "cp") info.score = Score::cp(*v);
            else if (w[i + 1] == "mate") info.score = Score::mate(*v);
            else return std::nullopt;
            has_score = true;
            i += 2;
        } else if (w[i] == "pv") {
            for (++i; i < w.size(); ++i) info.pv.emplace_back(w[i]);  // pv is always last
        } else if (w[i] == "string") {
            break;  // free text until the end of the line
        }
    }
    if (!has_score) return std::nullopt;
    // Track 11: the engine is untrusted input too. multipv indexes a map in
    // UciEngine (one entry per value), so bound it; and cap the pv length.
    if (info.multipv < 1 || info.multipv > MaxMultiPv || info.depth < 0) return std::nullopt;
    if (info.pv.size() > MaxPvLength) info.pv.resize(MaxPvLength);
    return info;
    // STUB (void)line;
    // STUB return std::nullopt;
    // END SOLUTION
}

std::optional<BestMove> parse_bestmove(std::string_view line) {
    const auto w = split_words(line);
    if (w.size() < 2 || w[0] != "bestmove") return std::nullopt;
    BestMove b;
    if (w[1] != "(none)") b.move = std::string(w[1]);
    if (w.size() >= 4 && w[2] == "ponder") b.ponder = std::string(w[3]);
    return b;
}

}  // namespace chess
