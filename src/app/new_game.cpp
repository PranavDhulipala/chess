#include "app/new_game.hpp"

#include <algorithm>
#include <charconv>
#include <format>

#include "app/levels.hpp"

namespace chess {

namespace {

std::string_view handicap_id(Handicap h) {
    switch (h) {
        case Handicap::None: return "none";
        case Handicap::Queen: return "queen";
        case Handicap::Rook: return "rook";
        case Handicap::Knight: return "knight";
        case Handicap::TwoPieces: return "two-pieces";
        case Handicap::PawnAndMove: return "pawn-and-move";
    }
    return "none";
}

constexpr std::array<Handicap, 5> Presets{Handicap::PawnAndMove, Handicap::Knight, Handicap::Rook, Handicap::Queen,
                                          Handicap::TwoPieces};

// The squares a preset takes, for a White giver, sorted.
std::vector<Square> preset_squares(Handicap h) {
    std::vector<Square> out = HandicapBuilder(Color::White).preset(h).removed();
    std::ranges::sort(out);
    return out;
}

std::optional<int> to_int(const std::optional<std::string>& s) {
    if (!s) return std::nullopt;
    int v = 0;
    const auto [end, ec] = std::from_chars(s->data(), s->data() + s->size(), v);
    if (ec != std::errc{} || end != s->data() + s->size()) return std::nullopt;
    return v;
}

}  // namespace

std::string_view engine_name(EngineKind e) { return e == EngineKind::Stockfish ? "Stockfish" : "ChessCpp engine"; }

EngineChoice choose_engine(Variant v, EngineKind preferred, bool stockfish_available) {
    // BEGIN SOLUTION(track13): Keep the preferred engine when it can play `v`; otherwise fall back to our own engine (it plays every variant) and say why in one sentence.
    if (preferred == EngineKind::Own) return {EngineKind::Own, {}};
    if (!stockfish_available) return {EngineKind::Own, "Stockfish was not found: the ChessCpp engine plays instead."};
    // Stockfish plays standard chess and Chess960 (UciEngine::supports).
    if (v == Variant::Standard || v == Variant::Chess960) return {EngineKind::Stockfish, {}};
    return {EngineKind::Own, std::format("Stockfish does not play {}: the ChessCpp engine plays it.", variant_name(v))};
    // STUB (void)v; (void)stockfish_available;
    // STUB return {preferred, {}};
    // END SOLUTION
}

// ---------------------------------------------------------------------------
// HandicapDraft
// ---------------------------------------------------------------------------

void HandicapDraft::set_preset(Handicap h) { removed_white_ = preset_squares(h); }

void HandicapDraft::set_removed_white(std::vector<Square> squares) {
    removed_white_.clear();
    const Position start = Position::start();
    for (const Square s : squares) {
        const Piece p = s >= 0 && s < 64 ? start.at(s) : NoPiece;
        if (p.empty() || p.color != Color::White || p.type == PieceType::King) continue;  // ignore what can't be removed
        if (std::ranges::find(removed_white_, s) == removed_white_.end()) removed_white_.push_back(s);
    }
    std::ranges::sort(removed_white_);
}

bool HandicapDraft::toggle(Square s) {
    // BEGIN SOLUTION(track13): Only the giver's pieces, never its king: turn the real square into White's terms (mirror for a Black giver), then take the piece off or put it back; keep the list sorted so presets compare equal.
    if (s < 0 || s >= 64) return false;
    const Piece p = Position::start().at(s);
    if (p.empty() || p.color != giver_ || p.type == PieceType::King) return false;
    const Square w = giver_ == Color::White ? s : mirror(s);
    if (const auto it = std::ranges::find(removed_white_, w); it != removed_white_.end()) removed_white_.erase(it);
    else removed_white_.push_back(w);
    std::ranges::sort(removed_white_);
    return true;
    // STUB (void)s;
    // STUB return false;
    // END SOLUTION
}

Handicap HandicapDraft::preset() const {
    if (removed_white_.empty()) return Handicap::None;
    for (const Handicap h : Presets)
        if (preset_squares(h) == removed_white_) return h;
    return Handicap::None;
}

std::vector<Square> HandicapDraft::removed() const {
    std::vector<Square> out;
    for (const Square s : removed_white_) out.push_back(giver_ == Color::White ? s : mirror(s));
    return out;
}

std::array<Piece, 64> HandicapDraft::board() const {
    const Position start = Position::start();
    std::array<Piece, 64> b{};
    for (Square s = 0; s < 64; ++s) b[static_cast<std::size_t>(s)] = start.at(s);
    for (const Square s : removed()) b[static_cast<std::size_t>(s)] = NoPiece;
    return b;
}

std::expected<Position, std::string> HandicapDraft::build() const {
    HandicapBuilder builder(giver_);
    if (const Handicap h = preset(); h != Handicap::None) {
        builder.preset(h);  // pawn and move also gives the receiver the first move
    } else {
        for (const Square s : removed()) builder.remove(s);
    }
    return builder.build();
}

std::string HandicapDraft::describe() const {
    if (empty()) return std::string(handicap_name(Handicap::None));
    if (const Handicap h = preset(); h != Handicap::None) return std::string(handicap_name(h));
    std::string squares;
    for (const Square s : removed()) squares += (squares.empty() ? "" : ", ") + square_name(s);
    return std::format("Custom: {} removed", squares);
}

// ---------------------------------------------------------------------------
// NewGameOptions
// ---------------------------------------------------------------------------

NewGameOptions NewGameOptions::load(const SettingsStore& store) {
    NewGameOptions o;
    const int max_level = static_cast<int>(levels().size());
    if (!store.get("newgame/variant")) {
        // Never saved: start from the old Play tab's settings (AppSettings keys).
        if (const auto l = to_int(store.get("play/level")); l && *l >= 0 && *l < max_level) o.level = *l + 1;
        if (const auto c = to_int(store.get("play/color")); c && *c >= 0 && *c <= 2) o.side = static_cast<Side>(*c);
        if (store.get("play/opponent") == std::optional<std::string>("own")) o.engine = EngineKind::Own;
        if (const auto t = to_int(store.get("play/time_control"));
            t && *t > 0 && *t < static_cast<int>(time_control_options().size()))
            o.time = time_control_options()[static_cast<std::size_t>(*t)].tc;
        return o;
    }
    if (const auto v = parse_variant(store.get("newgame/variant").value_or(""))) o.variant = *v;
    if (const auto n = to_int(store.get("newgame/chess960")); n && *n >= -1 && *n <= 959) o.chess960_position = *n;
    const std::string side = store.get("newgame/side").value_or("white");
    o.side = side == "black" ? Side::Black : side == "random" ? Side::Random : Side::White;
    if (const auto t = store.get("newgame/time"); t && *t != "-") o.time = parse_time_control(*t);
    o.engine = store.get("newgame/engine") == std::optional<std::string>("own") ? EngineKind::Own : EngineKind::Stockfish;
    if (const auto l = to_int(store.get("newgame/level")); l && *l >= 1 && *l <= max_level) o.level = *l;
    if (const auto h = parse_handicap(store.get("newgame/handicap").value_or("none"))) o.handicap = *h;
    const std::string squares = store.get("newgame/handicap_squares").value_or("");
    for (std::size_t i = 0; i + 2 <= squares.size(); i += 3)
        if (const auto s = parse_square(std::string_view(squares).substr(i, 2))) o.handicap_squares.push_back(*s);
    return o;
}

void NewGameOptions::save(SettingsStore& store) const {
    store.set("newgame/variant", std::string(variant_id(variant)));
    store.set("newgame/chess960", std::to_string(chess960_position));
    store.set("newgame/side", side == Side::Black ? "black" : side == Side::Random ? "random" : "white");
    store.set("newgame/time", time ? format_time_control(*time) : "-");
    store.set("newgame/engine", engine == EngineKind::Own ? "own" : "stockfish");
    store.set("newgame/level", std::to_string(level));
    store.set("newgame/handicap", std::string(handicap_id(handicap)));
    std::string squares;
    for (const Square s : handicap_squares) squares += (squares.empty() ? "" : ",") + square_name(s);
    store.set("newgame/handicap_squares", squares);
}

HandicapDraft NewGameOptions::handicap_draft(Color giver) const {
    HandicapDraft d(giver);
    if (!handicap_squares.empty()) d.set_removed_white(handicap_squares);
    else d.set_preset(handicap);
    return d;
}

// ---------------------------------------------------------------------------
// plan_game
// ---------------------------------------------------------------------------

std::expected<GameSetup, std::string> plan_game(const NewGameOptions& o, bool stockfish_available, std::mt19937& rng) {
    // BEGIN SOLUTION(track13): Build the GameMode (handicap, variant or plain), validate it, resolve the side, make the start position (a chosen Chess960 number, or the handicap with the engine as giver), then pick the engine for the variant.
    if (o.has_handicap() && o.variant != Variant::Standard) return std::unexpected(std::string("handicaps are for standard chess"));
    if (o.chess960_position < -1 || o.chess960_position > 959) return std::unexpected(std::string("Chess960 positions are numbered 0 to 959"));

    const HandicapDraft preview = o.handicap_draft(Color::Black);
    GameMode mode = o.variant != Variant::Standard ? GameMode::variant_game(o.variant, o.level, o.side, o.time)
                    : preview.preset() != Handicap::None
                        ? GameMode::handicap_game(preview.preset(), o.level, o.side)
                        : GameMode::vs_computer(o.level, o.side, o.time);
    mode.time = o.time;
    if (auto ok = mode.validate(); !ok) return std::unexpected(ok.error());

    GameSetup setup;
    setup.me = mode.resolve_side(rng);
    mode.handicap_giver = ~setup.me;  // the computer gives the odds
    if (o.has_handicap()) {
        auto start = o.handicap_draft(mode.handicap_giver).build();
        if (!start) return std::unexpected(start.error());
        setup.start = std::move(*start);
    } else if (o.variant == Variant::Chess960 && o.chess960_position >= 0) {
        setup.start = Position::chess960_start(o.chess960_position);
    } else {
        auto start = mode.start_position(rng);
        if (!start) return std::unexpected(start.error());
        setup.start = std::move(*start);
    }

    const EngineChoice choice = choose_engine(o.variant, o.engine, stockfish_available);
    setup.engine = choice.engine;
    setup.engine_note = choice.note;
    setup.description = mode.describe();
    if (preview.custom()) {  // describe() knows presets only
        setup.description = std::format("{}, {} vs computer (level {})", o.time ? format_time_control(*o.time) : "Untimed",
                                        preview.describe(), o.level);
    }
    if (o.side == Side::Random) setup.description += setup.me == Color::White ? " (you got White)" : " (you got Black)";
    setup.mode = std::move(mode);
    return setup;
    // STUB (void)o; (void)stockfish_available; (void)rng;
    // STUB return std::unexpected(std::string("not implemented"));
    // END SOLUTION
}

}  // namespace chess
