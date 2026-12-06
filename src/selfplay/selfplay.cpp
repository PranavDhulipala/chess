#include "selfplay/selfplay.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>

#include "search/score.hpp"
#include "search/search.hpp"

namespace chess::selfplay {

Record encode(const Position& pos, int score) {
    Record r;
    for (Square s = 0; s < 64; ++s) {
        const Piece p = pos.at(s);
        if (p.empty()) continue;
        const auto nibble = static_cast<std::uint8_t>(static_cast<int>(p.type) | (p.color == Color::Black ? 8 : 0));
        r.board[static_cast<std::size_t>(s / 2)] |= static_cast<std::uint8_t>(nibble << ((s & 1) * 4));
    }
    r.stm = pos.side_to_move() == Color::White ? 0 : 1;
    r.score = static_cast<std::int16_t>(std::clamp(score, -32'000, 32'000));
    return r;
}

Position decode(const Record& r) {
    std::string fen;
    for (int rank = 7; rank >= 0; --rank) {
        int empty = 0;
        for (int file = 0; file < 8; ++file) {
            const Square s = make_square(file, rank);
            const int nibble = (r.board[static_cast<std::size_t>(s / 2)] >> ((s & 1) * 4)) & 15;
            if (nibble == 0) {
                ++empty;
                continue;
            }
            if (empty) fen += static_cast<char>('0' + std::exchange(empty, 0));
            fen += to_char(Piece{static_cast<PieceType>(nibble & 7), nibble & 8 ? Color::Black : Color::White});
        }
        if (empty) fen += static_cast<char>('0' + empty);
        if (rank) fen += '/';
    }
    fen += r.stm ? " b - - 0 1" : " w - - 0 1";
    return *Position::from_fen(fen);
}

std::vector<Record> play_game(search::Evaluator& eval, const Settings& settings, std::mt19937_64& rng) {
    // BEGIN SOLUTION(track10): Play one self-play game: random opening plies, a fixed-node search per move, game end and adjudication; record the quiet positions, then label them with the result.
    search::Search engine({.threads = 1, .hash_mb = 16}, eval.clone());
    search::Limits limits;
    limits.nodes = settings.nodes;

    Position pos = Position::start();
    std::vector<std::uint64_t> keys;  // positions before the current one, for repetitions
    std::vector<Record> records;
    int white_result = 0;  // +1 White won, -1 Black won, 0 draw
    int resign_run = 0, draw_run = 0;

    for (int ply = 0; ply < settings.max_plies; ++ply) {
        const auto moves = pos.legal_moves();
        if (moves.empty()) {
            if (pos.in_check()) white_result = pos.side_to_move() == Color::White ? -1 : 1;
            break;
        }
        if (pos.halfmove_clock() >= 100 || pos.insufficient_material() ||
            std::count(keys.begin(), keys.end(), pos.hash()) >= 2)
            break;

        Move move;
        if (ply < settings.random_plies) {
            move = moves[std::uniform_int_distribution<std::size_t>(0, moves.size() - 1)(rng)];
        } else {
            const search::Result r = engine.go(pos, keys, limits);
            move = r.best;
            const int white_score = pos.side_to_move() == Color::White ? r.score : -r.score;
            // Quiet positions only: the network sees the board, not the capture about to happen.
            const bool quiet = !pos.in_check() && !pos.is_capture(move) && move.flag != MoveFlag::Promotion;
            if (quiet && !search::is_mate(r.score) && std::abs(r.score) <= settings.score_limit)
                records.push_back(encode(pos, r.score));

            resign_run = std::abs(white_score) >= settings.resign_cp ? resign_run + 1 : 0;
            draw_run = ply >= settings.draw_after_ply && std::abs(white_score) <= settings.draw_cp ? draw_run + 1 : 0;
            if (resign_run >= settings.resign_plies) {
                white_result = white_score > 0 ? 1 : -1;
                break;
            }
            if (draw_run >= settings.draw_plies) break;
        }
        keys.push_back(pos.hash());
        pos.make_move(move);
    }

    for (Record& rec : records) {
        const int stm_result = rec.stm == 0 ? white_result : -white_result;
        rec.result = static_cast<std::uint8_t>(stm_result + 1);
    }
    return records;
    // STUB return {};
    // END SOLUTION
}

RunStats run(const search::Evaluator& eval, const Settings& settings, int games, int threads, std::uint64_t seed,
             const std::function<void(const std::vector<Record>&)>& sink,
             const std::function<void(const RunStats&)>& progress) {
    const auto t0 = std::chrono::steady_clock::now();
    std::atomic<int> next{0};
    std::mutex mutex;  // guards stats, seen and sink
    RunStats stats;
    // Duplicates: same board and side to move. ponytail: every hash in memory, ~50 bytes each; fine below 1e8 positions.
    std::unordered_set<std::size_t> seen;
    const auto key = [](const Record& r) {
        return std::hash<std::string_view>{}({reinterpret_cast<const char*>(r.board.data()), r.board.size() + 1});
    };

    {
        std::vector<std::jthread> workers;
        for (int t = 0; t < std::max(1, threads); ++t) {
            workers.emplace_back([&] {
                auto my_eval = eval.clone();
                for (int g; (g = next++) < games;) {
                    std::mt19937_64 rng(seed + static_cast<std::uint64_t>(g));  // a game's seed is its number
                    auto records = play_game(*my_eval, settings, rng);
                    std::lock_guard lock(mutex);
                    std::erase_if(records, [&](const Record& r) {
                        const bool dup = !seen.insert(key(r)).second;
                        stats.duplicates += dup;
                        return dup;
                    });
                    sink(records);
                    ++stats.games;
                    stats.positions += records.size();
                    stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    if (progress) progress(stats);
                }
            });
        }
    }
    stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return stats;
}

}  // namespace chess::selfplay
