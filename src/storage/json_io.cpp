#include "storage/json_io.hpp"

#include <format>

#include <nlohmann/json.hpp>

namespace chess::storage {

using nlohmann::json;

std::string export_games_json(std::span<const GameRecord> games) {
    json list = json::array();
    for (const auto& g : games) {
        list.push_back({{"id", g.id},
                        {"white", g.white},
                        {"black", g.black},
                        {"event", g.event},
                        {"result", g.result},
                        {"start_fen", g.start_fen},
                        {"moves", g.moves},
                        {"created_at", g.created_at}});
    }
    const json doc = {{"format", "chesscpp.games"}, {"version", kGamesJsonVersion}, {"games", list}};
    return doc.dump(2);
}

namespace {

// A string field that may be missing (-> fallback) but must be a string if present.
[[maybe_unused]] Result<std::string> optional_string(  // maybe_unused: only the solution calls it
    const json& object, const char* key, std::string fallback, std::size_t index) {
    auto it = object.find(key);
    if (it == object.end() || it->is_null()) return fallback;
    if (!it->is_string())
        return fail(ErrorCode::InvalidArgument, std::format("games[{}].{} must be a string", index, key));
    return it->get<std::string>();
}

}  // namespace

Result<std::vector<GameRecord>> import_games_json(std::string_view text) {
    // allow_exceptions = false: malformed input gives a "discarded" value
    // instead of throwing, so the error stays in our Result.
    const json doc = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (doc.is_discarded()) return fail(ErrorCode::InvalidArgument, "not valid JSON");

    // BEGIN SOLUTION(track12): Check the envelope (an object, format "chesscpp.games", version 1, a "games" array). For each game read the fields tolerantly (unknown fields ignored, missing ones defaulted), and normalize the moves (UCI or SAN) to UCI.
    if (!doc.is_object()) return fail(ErrorCode::InvalidArgument, "expected a JSON object");
    // (json::value() would throw on a field of the wrong type, so check types ourselves.)
    const auto format = doc.find("format");
    if (format == doc.end() || *format != "chesscpp.games")
        return fail(ErrorCode::InvalidArgument, "not a chesscpp.games document");
    const auto version_it = doc.find("version");
    const int version =
        version_it != doc.end() && version_it->is_number_integer() ? version_it->get<int>() : 0;
    if (version != kGamesJsonVersion)
        return fail(ErrorCode::InvalidArgument,
                    std::format("unsupported version {} (this program reads version {})", version, kGamesJsonVersion));
    const auto games_it = doc.find("games");
    if (games_it == doc.end() || !games_it->is_array())
        return fail(ErrorCode::InvalidArgument, "\"games\" must be an array");

    std::vector<GameRecord> games;
    std::size_t index = 0;
    for (const auto& item : *games_it) {
        if (!item.is_object()) return fail(ErrorCode::InvalidArgument, std::format("games[{}] is not an object", index));
        GameRecord g;
        for (auto [field, key] : {std::pair{&g.white, "white"}, std::pair{&g.black, "black"},
                                  std::pair{&g.event, "event"}, std::pair{&g.result, "result"},
                                  std::pair{&g.start_fen, "start_fen"}}) {
            auto value = optional_string(item, key, *field, index);
            if (!value) return std::unexpected(value.error());
            *field = std::move(*value);
        }
        std::vector<std::string> moves;
        if (auto m = item.find("moves"); m != item.end()) {
            if (m->is_string()) {
                moves = split_words(m->get<std::string>());  // "e2e4 e7e5" is accepted too
            } else if (m->is_array()) {
                for (const auto& move : *m) {
                    if (!move.is_string())
                        return fail(ErrorCode::InvalidArgument, std::format("games[{}].moves must be strings", index));
                    moves.push_back(move.get<std::string>());
                }
            } else {
                return fail(ErrorCode::InvalidArgument, std::format("games[{}].moves must be an array", index));
            }
        }
        auto uci = normalize_moves(g.start_fen, moves);
        if (!uci) return fail(ErrorCode::InvalidArgument, std::format("games[{}]: {}", index, uci.error().message));
        g.moves = std::move(*uci);
        games.push_back(std::move(g));
        ++index;
    }
    return games;
    // STUB return not_implemented();
    // END SOLUTION
}

}  // namespace chess::storage
