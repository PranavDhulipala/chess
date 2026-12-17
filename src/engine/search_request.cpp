/**
 * @file search_request.cpp
 * @brief Turning a SearchRequest's game history into repetition keys and a UCI
 *        "position" command.
 */
#include "engine/engine.hpp"

#include "core/notation.hpp"
#include "core/position.hpp"

namespace chess {

std::vector<std::uint64_t> history_keys(const SearchRequest& request) {
    if (request.moves.empty() || request.start_fen.empty()) return {};
    auto pos = Position::from_fen(request.start_fen);
    const auto target = Position::from_fen(request.fen);
    if (!pos || !target) return {};
    std::vector<std::uint64_t> keys;
    keys.reserve(request.moves.size());
    for (const std::string& uci : request.moves) {
        const auto m = parse_uci(*pos, uci);
        if (!m) return {};
        keys.push_back(pos->hash());
        pos->make_move(*m);
    }
    if (pos->hash() != target->hash()) return {};
    return keys;
}

std::string uci_position(const SearchRequest& request) {
    // Send the moves only if they are legal and really reach `fen`: otherwise
    // the engine would search a different position from the one asked for.
    if (history_keys(request).empty()) return "position fen " + request.fen;
    std::string command = "position fen " + request.start_fen + " moves";
    for (const std::string& m : request.moves) command += " " + m;
    return command;
}

}  // namespace chess
