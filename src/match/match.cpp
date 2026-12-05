#include "match/match.hpp"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <format>
#include <mutex>
#include <sstream>
#include <thread>

#include "core/notation.hpp"

namespace chess::match {

std::expected<std::vector<std::string>, std::string> parse_openings(std::string_view text) {
    std::vector<std::string> fens;
    std::istringstream in{std::string(text)};
    int lineno = 0;
    for (std::string line; std::getline(in, line);) {
        ++lineno;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos || line.front() == '#') continue;
        if (line.find('/') != std::string::npos) {  // a FEN
            auto pos = Position::from_fen(line);
            if (!pos) return std::unexpected(std::format("line {}: {}", lineno, pos.error()));
            fens.push_back(pos->fen());
            continue;
        }
        Position pos = Position::start();
        std::istringstream moves(line);
        for (std::string uci; moves >> uci;) {
            const auto m = parse_uci(pos, uci);
            if (!m) return std::unexpected(std::format("line {}: illegal move {}", lineno, uci));
            pos.make_move(*m);
        }
        fens.push_back(pos.fen());
    }
    if (fens.empty()) return std::unexpected("no openings");
    return fens;
}

namespace {

// A UCI score as centipawns from White's point of view (mates as ±10000).
int white_cp(const SearchResult& r, Color mover) {
    const auto s = r.score();
    if (!s) return 0;
    int cp = s->is_mate() ? (s->value > 0 ? 10'000 : -10'000) : s->value;
    return mover == Color::White ? cp : -cp;
}

Outcome win_for(Color c) { return c == Color::White ? Outcome::WhiteWins : Outcome::BlackWins; }

}  // namespace

GameRecord play_game(IEngine& white, IEngine& black, const std::string& start_fen, const Settings& settings,
                     Strength white_strength, Strength black_strength) {
    GameRecord record;
    record.opening_fen = start_fen;
    Game game(*Position::from_fen(start_fen));
    std::vector<int> scores;  // White's view, one per ply
    while (true) {
        if (const GameResult r = game.result(); r.outcome != Outcome::Ongoing) {
            record.outcome = r.outcome;
            record.reason = to_string(r);
            return record;
        }
        if (static_cast<int>(record.moves.size()) >= settings.max_plies) {
            record.outcome = Outcome::Draw;
            record.reason = "max plies";
            return record;
        }
        const Color mover = game.position().side_to_move();
        IEngine& engine = mover == Color::White ? white : black;
        SearchRequest request{.fen = game.position().fen(),
                              .movetime = settings.movetime,
                              .strength = mover == Color::White ? white_strength : black_strength};
        SearchResult result;
        try {
            result = engine.search(std::move(request)).get();
        } catch (const std::exception& e) {
            record.outcome = win_for(~mover);
            record.reason = std::string("engine error: ") + e.what();
            return record;
        }
        if (!game.play_uci(result.bestmove)) {
            record.outcome = win_for(~mover);
            record.reason = "illegal move " + result.bestmove;
            return record;
        }
        record.moves.push_back(result.bestmove);

        // Adjudication: both engines have agreed for a while.
        scores.push_back(white_cp(result, mover));
        const auto n = static_cast<int>(scores.size());
        if (n >= settings.resign_plies) {
            const auto recent = std::span(scores).last(static_cast<std::size_t>(settings.resign_plies));
            if (std::ranges::all_of(recent, [&](int s) { return s >= settings.resign_cp; })) {
                record.outcome = Outcome::WhiteWins;
                record.reason = "adjudicated";
                return record;
            }
            if (std::ranges::all_of(recent, [&](int s) { return s <= -settings.resign_cp; })) {
                record.outcome = Outcome::BlackWins;
                record.reason = "adjudicated";
                return record;
            }
        }
        if (n > settings.draw_after_ply && n >= settings.draw_plies) {
            const auto recent = std::span(scores).last(static_cast<std::size_t>(settings.draw_plies));
            if (std::ranges::all_of(recent, [&](int s) { return std::abs(s) <= settings.draw_cp; })) {
                record.outcome = Outcome::Draw;
                record.reason = "adjudicated draw";
                return record;
            }
        }
    }
}

MatchResult run_match(const Player& a, const Player& b, std::span<const std::string> openings, const Settings& settings,
                      const std::function<void(const Progress&)>& on_game) {
    MatchResult result;
    const int games = (std::max(settings.games, 2) + 1) / 2 * 2;  // whole pairs
    const SprtBounds bounds = sprt_bounds(settings.alpha, settings.beta);
    std::mutex mutex;
    std::atomic<int> next{0};
    std::atomic<bool> done{false};

    std::exception_ptr failure;
    auto play_games = [&] {
        // Each concurrent game has its own pair of engines.
        auto engine_a = a.make();
        auto engine_b = b.make();
        while (!done.load()) {
            const int index = next.fetch_add(1);
            if (index >= games) break;
            // Game 2k and 2k+1 play opening k with colours swapped.
            const std::string& fen = openings[static_cast<std::size_t>(index / 2) % openings.size()];
            const bool a_white = index % 2 == 0;
            GameRecord record = a_white ? play_game(*engine_a, *engine_b, fen, settings, a.strength, b.strength)
                                        : play_game(*engine_b, *engine_a, fen, settings, b.strength, a.strength);
            record.a_white = a_white;

            std::lock_guard lock(mutex);
            if (done.load()) break;  // the SPRT already decided: late games don't count
            const bool a_won = record.outcome == (a_white ? Outcome::WhiteWins : Outcome::BlackWins);
            const bool a_lost = record.outcome == (a_white ? Outcome::BlackWins : Outcome::WhiteWins);
            if (a_won) ++result.wdl.wins;
            else if (a_lost) ++result.wdl.losses;
            else ++result.wdl.draws;
            result.llr = sprt_llr(result.wdl, settings.elo0, settings.elo1);
            result.decision = sprt_decide(result.llr, bounds);
            result.games.push_back(std::move(record));
            if (on_game) on_game(Progress{result.wdl, result.llr, result.decision, &result.games.back()});
            if (settings.sprt && result.decision != SprtDecision::Continue) done.store(true);
        }
    };
    auto worker = [&] {
        try {
            play_games();
        } catch (...) {  // e.g. an engine that can't start: stop everything, rethrow below
            std::lock_guard lock(mutex);
            if (!failure) failure = std::current_exception();
            done.store(true);
        }
    };
    {
        std::vector<std::jthread> threads;
        for (int i = 0; i < std::max(1, settings.concurrency); ++i) threads.emplace_back(worker);
    }
    if (failure) std::rethrow_exception(failure);
    return result;
}

}  // namespace chess::match
