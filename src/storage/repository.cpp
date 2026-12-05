#include "storage/repository.hpp"

#include <format>

#include "core/notation.hpp"

namespace chess::storage {

std::vector<std::string> split_words(std::string_view text) {
    std::vector<std::string> words;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) ++i;
        std::size_t j = i;
        while (j < text.size() && !(text[j] == ' ' || text[j] == '\t' || text[j] == '\n' || text[j] == '\r')) ++j;
        if (j > i) words.emplace_back(text.substr(i, j - i));
        i = j;
    }
    return words;
}

std::string join_words(std::span<const std::string> words) {
    std::string out;
    for (const auto& w : words) {
        if (!out.empty()) out += ' ';
        out += w;
    }
    return out;
}

std::string position_key(std::string_view fen) {
    const auto fields = split_words(fen);
    std::string key;
    for (std::size_t i = 0; i < fields.size() && i < 4; ++i) {
        if (i) key += ' ';
        key += fields[i];
    }
    return key;
}

Result<std::vector<std::string>> normalize_moves(std::string_view start_fen, std::span<const std::string> moves) {
    auto pos = Position::from_fen(start_fen);
    if (!pos) return fail(ErrorCode::InvalidArgument, std::format("bad FEN '{}': {}", start_fen, pos.error()));
    std::vector<std::string> uci;
    uci.reserve(moves.size());
    for (std::size_t i = 0; i < moves.size(); ++i) {
        auto move = parse_uci(*pos, moves[i]);
        if (!move) move = parse_san(*pos, moves[i]);
        if (!move)
            return fail(ErrorCode::InvalidArgument, std::format("move {} '{}' is not legal here", i + 1, moves[i]));
        uci.push_back(to_uci(*move));
        pos->make_move(*move);
    }
    return uci;
}

Result<std::vector<std::string>> game_fens(const GameRecord& game) {
    auto pos = Position::from_fen(game.start_fen);
    if (!pos) return fail(ErrorCode::InvalidArgument, std::format("bad FEN '{}': {}", game.start_fen, pos.error()));
    std::vector<std::string> fens{pos->fen()};
    for (std::size_t i = 0; i < game.moves.size(); ++i) {
        auto move = parse_uci(*pos, game.moves[i]);
        if (!move)
            return fail(ErrorCode::InvalidArgument,
                        std::format("move {} '{}' is not a legal UCI move here", i + 1, game.moves[i]));
        pos->make_move(*move);
        fens.push_back(pos->fen());
    }
    return fens;
}

}  // namespace chess::storage
