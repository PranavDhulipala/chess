/**
 * @file game_file.cpp
 * @brief Saving and opening games as PGN text.
 */
#include "app/game_file.hpp"

#include <chrono>
#include <format>

#include "core/pgn.hpp"

namespace chess {

std::string_view result_string(Outcome o) {
    switch (o) {
        case Outcome::WhiteWins: return "1-0";
        case Outcome::BlackWins: return "0-1";
        case Outcome::Draw: return "1/2-1/2";
        case Outcome::Ongoing: break;
    }
    return "*";
}

std::string save_pgn(const GameController& game, const std::string& white, const std::string& black) {
    const std::chrono::year_month_day today{std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())};
    PgnGame pgn = to_pgn(game.game(), {{"Event", "Chess game"},
                                       {"Site", "Chess"},
                                       {"Date", std::format("{:%Y.%m.%d}", today)},
                                       {"White", white},
                                       {"Black", black}});
    pgn.result = result_string(game.end().outcome);
    return write_pgn(pgn);
}

std::expected<OpenedGame, std::string> open_pgn(std::string_view text) {
    const auto pgn = read_pgn(text);
    if (!pgn) return std::unexpected("not a PGN game: " + to_string(pgn.error()));
    OpenedGame opened{game_from_pgn(*pgn), std::string(pgn->tag("White").value_or("?")),
                      std::string(pgn->tag("Black").value_or("?")), Outcome::Ongoing};
    for (const Outcome o : {Outcome::WhiteWins, Outcome::BlackWins, Outcome::Draw})
        if (pgn->result == result_string(o)) opened.outcome = o;
    return opened;
}

}  // namespace chess
