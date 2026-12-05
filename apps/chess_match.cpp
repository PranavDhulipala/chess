// chess_match: engine-vs-engine matches with Elo and SPRT (track 9).
//
//   chess_match --a own --b own,nmp=0 --games 400 --movetime 50 --concurrency 8 --sprt 0 10
//   chess_match --a own --b uci=/usr/games/stockfish,skill=3 --games 100
//
// Player specs (comma-separated):
//   own[,threads=N][,hash=MB][,tt=0][,qs=0][,pvs=0][,mvvlva=0][,killers=0][,history=0][,nmp=0][,lmr=0][,skill=N]
//      [,nnue=0|1|<file>]
//       our engine, in-process (OwnEngine); features switched off with =0; skill N caps the depth at 1 + N/2;
//       nnue: 1 (default) the bundled network if it loads, else PeSTO; 0 PeSTO; <file> another network
//   uci=<path>[,skill=N][,elo=N][,threads=N]
//       any UCI engine as a child process (UciEngine): Stockfish, chesscpp_engine ...
//
// Openings: --openings <file> (default: data/match_openings.txt next to the source,
// or the built-in list); each opening is played twice, colours swapped.

#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "engine/uci_engine.hpp"
#include "match/match.hpp"
#include "search/nnue_evaluator.hpp"
#include "search/own_engine.hpp"

namespace {

using namespace chess;

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::stringstream in(s);
    for (std::string part; std::getline(in, part, sep);) out.push_back(part);
    return out;
}

int to_int(const std::string& s) {
    int v = 0;
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}

std::expected<match::Player, std::string> parse_player(const std::string& spec) {
    const auto parts = split(spec, ',');
    if (parts.empty()) return std::unexpected("empty player spec");
    match::Player p;
    p.name = spec;
    if (parts[0] == "own") {
        search::Options options;
        search::EvalChoice eval;
        bool nnue_asked = false;  // nnue=1|file given: then a missing network is an error
        for (std::size_t i = 1; i < parts.size(); ++i) {
            const auto kv = split(parts[i], '=');
            if (kv.size() != 2) return std::unexpected("bad option " + parts[i]);
            const bool on = kv[1] != "0";
            auto& f = options.features;
            if (kv[0] == "threads") options.threads = to_int(kv[1]);
            else if (kv[0] == "hash") options.hash_mb = static_cast<std::size_t>(to_int(kv[1]));
            else if (kv[0] == "tt") f.transposition_table = on;
            else if (kv[0] == "qs") f.quiescence = on;
            else if (kv[0] == "pvs") f.pvs = on;
            else if (kv[0] == "mvvlva") f.mvv_lva = on;
            else if (kv[0] == "killers") f.killers = on;
            else if (kv[0] == "history") f.history = on;
            else if (kv[0] == "nmp") f.null_move = on;
            else if (kv[0] == "lmr") f.late_move_reductions = on;
            else if (kv[0] == "skill") p.strength = Strength::skill(to_int(kv[1]));  // depth 1 + skill/2
            else if (kv[0] == "nnue") {
                eval.use_nnue = kv[1] != "0";
                nnue_asked = eval.use_nnue;
                if (kv[1] != "0" && kv[1] != "1") eval.eval_file = kv[1];
            } else return std::unexpected("unknown option " + kv[0]);
        }
        // Load once up front (and say what was loaded); each engine gets its own clone.
        auto setup = std::make_shared<search::EvalSetup>(search::make_evaluator(eval));
        std::cerr << spec << ": evaluation " << setup->description << '\n';
        if (nnue_asked && !setup->nnue) return std::unexpected(spec + ": " + setup->description);
        p.make = [options, setup] { return std::make_unique<OwnEngine>(options, setup->evaluator->clone()); };
        return p;
    }
    if (parts[0].starts_with("uci=")) {
        UciEngine::Options options;
        options.exe = parts[0].substr(4);
        for (std::size_t i = 1; i < parts.size(); ++i) {
            const auto kv = split(parts[i], '=');
            if (kv.size() != 2) return std::unexpected("bad option " + parts[i]);
            if (kv[0] == "skill") p.strength = Strength::skill(to_int(kv[1]));
            else if (kv[0] == "elo") p.strength = Strength::rating(to_int(kv[1]));
            else if (kv[0] == "threads") options.threads = to_int(kv[1]);
            else return std::unexpected("unknown option " + kv[0]);
        }
        p.make = [options]() -> std::unique_ptr<IEngine> {
            auto engine = UciEngine::start(options);
            if (!engine) throw std::runtime_error("cannot start " + options.exe.string() + ": " + engine.error());
            return std::move(*engine);
        };
        return p;
    }
    return std::unexpected("a player is 'own[,...]' or 'uci=<path>[,...]', not " + spec);
}

// Used when no --openings file is given or found.
constexpr std::string_view BuiltinOpenings = R"(e2e4 e7e5 g1f3 b8c6 f1b5 a7a6
e2e4 e7e5 g1f3 b8c6 f1c4 f8c5
e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6 b1c3 a7a6
e2e4 e7e6 d2d4 d7d5 b1c3 g8f6
e2e4 c7c6 d2d4 d7d5 e4e5 c8f5
d2d4 d7d5 c2c4 e7e6 b1c3 g8f6
d2d4 g8f6 c2c4 g7g6 b1c3 f8g7 e2e4 d7d6
d2d4 g8f6 c2c4 e7e6 b1c3 f8b4
c2c4 e7e5 b1c3 g8f6 g2g3
g1f3 d7d5 g2g3 g8f6 f1g2
)";

void usage() {
    std::cerr << "usage: chess_match --a <player> --b <player> [--games N] [--movetime ms] [--concurrency N]\n"
                 "                   [--openings file] [--sprt elo0 elo1] [--alpha a] [--beta b] [--max-plies N]\n"
                 "players: own[,threads=N,hash=MB,tt=0,qs=0,pvs=0,mvvlva=0,killers=0,history=0,nmp=0,lmr=0]\n"
                 "         uci=<path>[,skill=N,elo=N,threads=N]\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    std::vector<std::string> args(argv + 1, argv + argc);
    std::string spec_a = "own", spec_b = "own", openings_path;
    match::Settings settings;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= args.size()) {
                usage();
                std::exit(2);
            }
            return args[++i];
        };
        if (a == "--a") spec_a = next();
        else if (a == "--b") spec_b = next();
        else if (a == "--games") settings.games = to_int(next());
        else if (a == "--movetime") settings.movetime = std::chrono::milliseconds(to_int(next()));
        else if (a == "--concurrency") settings.concurrency = to_int(next());
        else if (a == "--openings") openings_path = next();
        else if (a == "--max-plies") settings.max_plies = to_int(next());
        else if (a == "--alpha") settings.alpha = std::stod(next());
        else if (a == "--beta") settings.beta = std::stod(next());
        else if (a == "--sprt") {
            settings.sprt = true;
            settings.elo0 = std::stod(next());
            settings.elo1 = std::stod(next());
        } else {
            usage();
            return 2;
        }
    }

    const auto a = parse_player(spec_a);
    const auto b = parse_player(spec_b);
    if (!a || !b) {
        std::cerr << (a ? b.error() : a.error()) << '\n';
        return 2;
    }

    std::string openings_text(BuiltinOpenings);
    if (!openings_path.empty()) {
        std::ifstream in(openings_path);
        if (!in) {
            std::cerr << "cannot read " << openings_path << '\n';
            return 2;
        }
        openings_text.assign(std::istreambuf_iterator<char>(in), {});
    }
    const auto openings = match::parse_openings(openings_text);
    if (!openings) {
        std::cerr << "openings: " << openings.error() << '\n';
        return 2;
    }

    std::cout << std::format("{} vs {}: up to {} games, {} ms/move, {} at a time, {} openings", a->name, b->name,
                             settings.games, settings.movetime.count(), settings.concurrency, openings->size());
    if (settings.sprt)
        std::cout << std::format(", SPRT [{}, {}] alpha {} beta {}", settings.elo0, settings.elo1, settings.alpha,
                                 settings.beta);
    std::cout << '\n';

    const auto bounds = match::sprt_bounds(settings.alpha, settings.beta);
    try {
        const auto result = match::run_match(*a, *b, *openings, settings, [&](const match::Progress& p) {
            const auto elo = match::estimate_elo(p.wdl);
            std::cout << std::format("game {:4}: {:<9} ({})  W {} D {} L {}  Elo {:+.1f} +/- {:.1f}  LLR {:.2f} [{:.2f}, {:.2f}]\n",
                                     p.wdl.games(),
                                     p.last->outcome == Outcome::WhiteWins   ? "1-0"
                                     : p.last->outcome == Outcome::BlackWins ? "0-1"
                                                                             : "1/2-1/2",
                                     p.last->reason, p.wdl.wins, p.wdl.draws, p.wdl.losses, elo.elo, elo.error95,
                                     p.llr, bounds.lower, bounds.upper)
                      << std::flush;
        });
        const auto elo = match::estimate_elo(result.wdl);
        std::cout << std::format("\nResult of {} vs {}: W {} D {} L {} ({} games), score {:.1f}%\n", a->name, b->name,
                                 result.wdl.wins, result.wdl.draws, result.wdl.losses, result.wdl.games(),
                                 100 * result.wdl.score());
        std::cout << std::format("Elo difference: {:+.1f} +/- {:.1f} (95%)\n", elo.elo, elo.error95);
        if (settings.sprt)
            std::cout << std::format("SPRT [{}, {}]: LLR {:.2f} [{:.2f}, {:.2f}] -> {}\n", settings.elo0, settings.elo1,
                                 result.llr, bounds.lower, bounds.upper,
                                 result.decision == match::SprtDecision::AcceptH1   ? "H1 accepted (A is stronger)"
                                 : result.decision == match::SprtDecision::AcceptH0 ? "H0 accepted (no gain)"
                                                                                    : "no decision yet");
    } catch (const std::exception& e) {
        std::cerr << "match failed: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
