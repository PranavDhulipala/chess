#include "search/uci_server.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>
#include <sstream>

#include "core/notation.hpp"

namespace chess::search {

namespace {

std::vector<std::string_view> words_of(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
        if (i > start) out.push_back(line.substr(start, i - start));
    }
    return out;
}

template <typename T>
T number(std::string_view text, T fallback = 0) {
    T value{};
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    return ec == std::errc{} ? value : fallback;
}

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string join(std::span<const std::string_view> words) {
    std::string out;
    for (const auto w : words) {
        if (!out.empty()) out += ' ';
        out += w;
    }
    return out;
}

// The on/off switches, by UCI option name (for matches: "setoption name NullMove value false").
struct Switch {
    std::string_view name;
    bool Features::*member;
};
constexpr Switch Switches[] = {
    {"TTCutoffs", &Features::transposition_table},
    {"Quiescence", &Features::quiescence},
    {"PVS", &Features::pvs},
    {"MVVLVA", &Features::mvv_lva},
    {"Killers", &Features::killers},
    {"History", &Features::history},
    {"NullMove", &Features::null_move},
    {"LMR", &Features::late_move_reductions},
};

constexpr std::string_view BenchFens[] = {
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "r1bqkb1r/pppp1ppp/2n2n2/4p3/2B1P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 4 4",
    "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
    "6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1",
};

}  // namespace

std::string format_info(const Info& info) {
    const auto ms = std::max<std::int64_t>(1, info.time.count());
    std::string line = std::format("info depth {} seldepth {} score ", info.depth, info.seldepth);
    line += is_mate(info.score) ? std::format("mate {}", mate_moves(info.score)) : std::format("cp {}", info.score);
    line += std::format(" nodes {} nps {} hashfull {} time {} pv", info.nodes,
                        info.nodes * 1000 / static_cast<std::uint64_t>(ms), info.hashfull, info.time.count());
    for (const Move& m : info.pv) line += ' ' + to_uci(m);
    return line;
}

UciServer::UciServer(Output out, Options options, EvalChoice eval)
    : out_(std::move(out)), search_(options), eval_(std::move(eval)) {
    apply_eval();
}

void UciServer::apply_eval() {
    EvalSetup setup = make_evaluator(eval_);
    eval_description_ = std::move(setup.description);
    search_.set_evaluator(std::move(setup.evaluator));
}

UciServer::~UciServer() { stop_search(); }

void UciServer::send(std::string_view line) {
    std::lock_guard lock(out_mutex_);
    out_(line);
}

void UciServer::wait() {
    // A new command arrived while thinking: wait for a bounded search to end
    // (piped scripts send "go depth 8" then "position ..." at once), but stop
    // an infinite one, which would never end on its own.
    if (infinite_) stop_search();
    else if (thinker_.joinable()) thinker_.join();
}

void UciServer::stop_search() {
    if (!thinker_.joinable()) return;
    thinker_.request_stop();  // sticky: works even if the search hasn't started yet
    search_.stop();
    thinker_.join();
}

bool UciServer::handle(std::string_view line) {
    const auto words = words_of(line);
    if (words.empty()) return true;
    const std::string_view cmd = words[0];
    if (cmd == "uci") uci();
    else if (cmd == "isready") send("readyok");
    else if (cmd == "ucinewgame") {
        wait();
        search_.new_game();
    } else if (cmd == "setoption") set_option(words);
    else if (cmd == "position") set_position(words);
    else if (cmd == "go") go(words);
    else if (cmd == "stop") stop_search();
    else if (cmd == "quit") {
        stop_search();
        return false;
    } else if (cmd == "d") {
        std::istringstream board(ascii_board(position_));
        for (std::string row; std::getline(board, row);) send(row);
        send("Fen: " + position_.fen());
        send(std::format("Key: {:016X}", position_.hash()));
    } else if (cmd == "bench") bench(words.size() > 1 ? number<int>(words[1], 8) : 8);
    else send("info string unknown command: " + std::string(line));
    return true;
}

void UciServer::uci() {
    send("id name ChessCpp 0.9");
    send("id author the ChessCpp course");
    send("option name Hash type spin default 16 min 1 max 4096");
    send("option name Threads type spin default 1 min 1 max 256");
    send("option name Skill Level type spin default 20 min 0 max 20");
    send("option name UCI_LimitStrength type check default false");
    send("option name UCI_Elo type spin default 1500 min 800 max 2800");
    send("option name MultiPV type spin default 1 min 1 max 1");
    // Track 13: the variants (the option names variant GUIs use).
    send("option name UCI_Chess960 type check default false");
    std::string variants = "option name UCI_Variant type combo default chess";
    for (const Variant v : AllVariants) variants += std::format(" var {}", variant_id(v));
    send(variants);
    for (const Switch& s : Switches) send(std::format("option name {} type check default true", s.name));
    send(std::format("option name UseNNUE type check default {}", eval_.use_nnue ? "true" : "false"));
    send(std::format("option name EvalFile type string default {}",
                     eval_.eval_file.empty() ? std::string(DefaultNetworkName) : eval_.eval_file));
    send("info string evaluation " + eval_description_);
    send("uciok");
}

void UciServer::set_option(std::span<const std::string_view> words) {
    // setoption name <words...> value <words...>
    const auto name_at = std::ranges::find(words, std::string_view("name"));
    const auto value_at = std::ranges::find(words, std::string_view("value"));
    if (name_at == words.end()) return;
    const std::string name = lower(join(std::span(name_at + 1, value_at)));
    const std::string raw_value = value_at == words.end() ? "" : join(std::span(value_at + 1, words.end()));
    const std::string value = lower(raw_value);
    wait();  // options change between searches only
    if (name == "usennue" || name == "evalfile") {
        if (name == "usennue") eval_.use_nnue = value != "false";
        else eval_.eval_file = raw_value == "<empty>" ? std::string() : raw_value;  // file names keep their case
        apply_eval();
        send("info string evaluation " + eval_description_);
        return;
    }
    if (name == "hash") search_.set_hash_mb(std::clamp<std::size_t>(number<std::size_t>(value, 16), 1, 4096));
    else if (name == "threads") search_.set_threads(std::clamp(number<int>(value, 1), 1, 256));
    else if (name == "skill level") skill_level_ = std::clamp(number<int>(value, 20), 0, 20);
    else if (name == "uci_limitstrength") limit_strength_ = value == "true";
    else if (name == "uci_elo") elo_ = number<int>(value, 0);
    else if (name == "multipv") return;  // accepted, but only one line is ever reported
    else if (name == "uci_chess960") variant_ = value == "true" ? Variant::Chess960 : Variant::Standard;
    else if (name == "uci_variant") {
        if (const auto v = parse_variant(value)) variant_ = *v;
        else send("info string unknown variant: " + raw_value);
    }
    else {
        for (const Switch& s : Switches) {
            if (name == lower(s.name)) {
                Features f = search_.options().features;
                f.*s.member = value != "false";
                search_.set_features(f);
                return;
            }
        }
        send("info string unknown option: " + name);
    }
}

void UciServer::set_position(std::span<const std::string_view> words) {
    wait();
    // BEGIN SOLUTION(track9): Parse "position startpos|fen <6 fields> [moves ...]": build the position, play the moves (parse_uci), and record each position's key in history_ for repetitions.
    const auto moves_at = std::ranges::find(words, std::string_view("moves"));
    Position pos;
    if (words.size() >= 2 && words[1] == "startpos") {
        pos = Position::start(variant_);
    } else if (words.size() >= 3 && words[1] == "fen") {
        auto parsed = Position::from_fen(join(std::span(words.begin() + 2, moves_at)), variant_);
        if (!parsed) {
            send("info string bad fen: " + parsed.error());
            return;
        }
        pos = *parsed;
    } else {
        send("info string usage: position startpos|fen <fen> [moves ...]");
        return;
    }
    history_.clear();
    if (moves_at != words.end()) {
        for (auto it = moves_at + 1; it != words.end(); ++it) {
            const auto move = parse_uci(pos, *it);
            if (!move) {
                send("info string illegal move: " + std::string(*it));
                break;
            }
            history_.push_back(pos.hash());
            pos.make_move(*move);
        }
    }
    position_ = pos;
    // STUB (void)words;
    // STUB position_ = Position::start();
    // STUB history_.clear();
    // END SOLUTION
}

void UciServer::go(std::span<const std::string_view> words) {
    wait();
    Limits limits;
    for (std::size_t i = 1; i < words.size(); ++i) {
        const std::string_view key = words[i];
        const std::string_view next = i + 1 < words.size() ? words[i + 1] : std::string_view{};
        auto millis = [&] { return Millis(std::max<std::int64_t>(0, number<std::int64_t>(next))); };
        if (key == "infinite") { limits.infinite = true; continue; }
        if (key == "depth") limits.depth = number<int>(next);
        else if (key == "nodes") limits.nodes = number<std::uint64_t>(next);
        else if (key == "movetime") limits.movetime = millis();
        else if (key == "wtime") limits.wtime = millis();
        else if (key == "btime") limits.btime = millis();
        else if (key == "winc") limits.winc = millis();
        else if (key == "binc") limits.binc = millis();
        else if (key == "movestogo") limits.movestogo = number<int>(next);
        else continue;  // unknown word (e.g. "ponder"): skip it alone
        ++i;            // skip the value we just read
    }
    if (limits.depth == 0) limits.depth = depth_for_strength(skill_level_, limit_strength_ ? elo_ : 0);
    infinite_ = limits.infinite;
    thinker_ = std::jthread([this, limits, pos = position_, history = history_](std::stop_token cancel) {
        const Result r = search_.go(pos, history, limits, [this](const Info& info) { send(format_info(info)); }, cancel);
        if (r.best.from == NoSquare) {
            send(std::format("info depth 0 score {}", pos.in_check() ? "mate 0" : "cp 0"));
            send("bestmove (none)");
        } else if (r.ponder.from != NoSquare) {
            send("bestmove " + to_uci(r.best) + " ponder " + to_uci(r.ponder));
        } else {
            send("bestmove " + to_uci(r.best));
        }
    });
}

void UciServer::bench(int depth) {
    wait();
    std::uint64_t nodes = 0;
    const auto start = std::chrono::steady_clock::now();
    for (const std::string_view fen : BenchFens) {
        const Position pos = *Position::from_fen(fen);
        search_.new_game();
        Limits limits;
        limits.depth = depth;
        const Result r = search_.go(pos, {}, limits);
        nodes += r.nodes;
        send(std::format("info string {} depth {} nodes {} bestmove {}", fen, r.depth, r.nodes, to_uci(r.best)));
    }
    const auto ms = std::max<std::int64_t>(
        1, std::chrono::duration_cast<Millis>(std::chrono::steady_clock::now() - start).count());
    send(std::format("Total time (ms) : {}", ms));
    send(std::format("Nodes searched  : {}", nodes));
    send(std::format("Nodes/second    : {}", nodes * 1000 / static_cast<std::uint64_t>(ms)));
}

}  // namespace chess::search
