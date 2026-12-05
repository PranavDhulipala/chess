#pragma once
// The "New game" screen without Qt (track 13, part 2): what the player picked
// (NewGameOptions), stored in the settings, and the step that turns a pick
// into a game to start (plan_game): the side, the start position (variant,
// Chess960 number, handicap) and the engine that can play it.
//
//   NewGameOptions o = NewGameOptions::load(store);      // the last choice
//   o.variant = Variant::Crazyhouse;  o.side = Side::Black;
//   auto setup = plan_game(o, /*stockfish_available=*/true, rng);
//   // setup->engine == EngineKind::Own: Stockfish does not play crazyhouse,
//   // setup->engine_note says so; setup->me == Black: the engine moves first.
//   o.save(store);
//
// HandicapDraft is the model of the handicap editor: a preset, or pieces
// clicked off the giver's side one by one.

#include <array>
#include <expected>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "app/game_mode.hpp"
#include "app/handicap.hpp"
#include "app/settings.hpp"
#include "core/position.hpp"
#include "core/variant.hpp"

namespace chess {

enum class EngineKind : std::uint8_t { Stockfish, Own };
std::string_view engine_name(EngineKind e);  // "Stockfish", "ChessCpp engine"

// Which engine plays `v`: the preferred one if it can (and is installed),
// otherwise our own engine, with a sentence saying why ("Stockfish does not
// play Crazyhouse: the ChessCpp engine plays it."). Empty note: no change.
struct EngineChoice {
    EngineKind engine = EngineKind::Own;
    std::string note;
};
EngineChoice choose_engine(Variant v, EngineKind preferred, bool stockfish_available);

// Squares are stored as if White gave the odds; mirror() turns them round for Black.
constexpr Square mirror(Square s) { return make_square(file_of(s), 7 - rank_of(s)); }

// The handicap editor: the giver's pieces that come off the board.
class HandicapDraft {
public:
    explicit HandicapDraft(Color giver = Color::Black) : giver_(giver) {}

    Color giver() const { return giver_; }
    void set_giver(Color giver) { giver_ = giver; }  // the removals follow (they are kept for White)

    // Replaces the removals by the preset's pieces (None: no handicap).
    void set_preset(Handicap h);
    // Clicks on `s` (a real square, seen from the board): a piece of the giver
    // that is not the king comes off, or goes back. False if `s` holds no such piece.
    bool toggle(Square s);
    // Sets the removals directly, in White's terms (from the settings).
    void set_removed_white(std::vector<Square> squares);

    // The preset whose pieces are exactly the ones removed (None if the
    // removals are custom, or empty).
    Handicap preset() const;
    bool empty() const { return removed_white_.empty(); }
    bool custom() const { return !empty() && preset() == Handicap::None; }
    const std::vector<Square>& removed_white() const { return removed_white_; }
    std::vector<Square> removed() const;  // the real squares, for the giver's colour

    // The start position without the removed pieces (for the editor's board).
    std::array<Piece, 64> board() const;
    // The position to play from: HandicapBuilder with the preset (pawn and
    // move also hands the first move over) or with the pieces one by one.
    std::expected<Position, std::string> build() const;
    // "Knight odds", "Custom: b8, g8 removed", "No handicap".
    std::string describe() const;

private:
    Color giver_;
    std::vector<Square> removed_white_;
};

// What the player picked on the New game screen. Stored under "newgame/*".
struct NewGameOptions {
    Variant variant = Variant::Standard;
    int chess960_position = -1;           // 0..959, -1: random
    Side side = Side::White;
    std::optional<TimeControl> time;      // none: untimed
    EngineKind engine = EngineKind::Stockfish;
    int level = 4;                        // 1..11, as levels()
    // Handicap (standard chess only): a preset, or custom squares in White's
    // terms (the computer gives the odds, whichever colour it plays).
    Handicap handicap = Handicap::None;
    std::vector<Square> handicap_squares;  // non-empty: custom removals (preset ignored)

    // Missing or broken values fall back to the defaults; before the first
    // save the old Play-tab settings ("play/*") are used.
    static NewGameOptions load(const SettingsStore& store);
    void save(SettingsStore& store) const;

    HandicapDraft handicap_draft(Color giver) const;
    bool has_handicap() const { return handicap != Handicap::None || !handicap_squares.empty(); }
};

// A game ready to start.
struct GameSetup {
    GameMode mode;            // VsComputer, Variant or Handicap
    Position start;
    Color me = Color::White;  // the learner's colour (Random resolved)
    EngineKind engine = EngineKind::Own;
    std::string engine_note;  // why the engine is not the one picked (empty: it is)
    std::string description;  // "Blitz 3+2, Crazyhouse vs computer (level 5), you play Black"
};

// Checks the options, resolves the side, builds the start position and picks
// the engine. Errors: a handicap in a variant, an impossible handicap, a bad
// Chess960 number, a level out of range.
std::expected<GameSetup, std::string> plan_game(const NewGameOptions& options, bool stockfish_available, std::mt19937& rng);

}  // namespace chess
