/**
 * @file pgn.cpp
 * @brief The PGN reader (a single-pass scanner over the text) and the PGN writer.
 */
#include "core/pgn.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>

#include "core/notation.hpp"

namespace chess {

namespace {

bool is_space(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

constexpr std::array<std::string_view, 4> Results{"1-0", "0-1", "1/2-1/2", "*"};
bool is_result(std::string_view s) { return std::ranges::find(Results, s) != Results.end(); }

// Reads the text left to right, keeping the line number for error messages.
class Reader {
public:
    explicit Reader(std::string_view text) : text_(text) {}

    std::expected<PgnGame, PgnError> run() {
        while (skip_space()) {
            const char c = text_[pos_];
            if (c == '[') {
                if (!game_.moves.empty()) break;  // the next game's tags
                if (auto ok = tag_pair(); !ok) return std::unexpected(ok.error());
            } else if (c == '{') {
                const auto close = text_.find('}', pos_);
                if (close == std::string_view::npos) return fail("unterminated { comment");
                advance_to(close + 1);
            } else if (c == ';') {
                advance_to(std::min(text_.find('\n', pos_), text_.size()));
            } else if (c == '(') {
                ++depth_;
                ++pos_;
            } else if (c == ')') {
                if (depth_ == 0) return fail("')' without '('");
                --depth_;
                ++pos_;
            } else if (auto ok = word(); !ok) {
                return std::unexpected(ok.error());
            } else if (done_) {
                break;
            }
        }
        if (depth_ > 0) return fail("a variation is not closed");
        if (!done_ && game_.tags.empty() && game_.moves.empty()) return fail("no game found");
        if (!done_)
            if (const auto tag = game_.tag("Result"); tag && is_result(*tag)) game_.result = *tag;
        return std::move(game_);
    }

private:
    std::unexpected<PgnError> fail(std::string message) const { return std::unexpected(PgnError{line_, std::move(message)}); }

    // Moves past whitespace; false at the end of the text.
    bool skip_space() {
        while (pos_ < text_.size() && is_space(text_[pos_])) advance_to(pos_ + 1);
        return pos_ < text_.size();
    }
    void advance_to(std::size_t end) {
        line_ += static_cast<int>(std::count(text_.begin() + static_cast<std::ptrdiff_t>(pos_),
                                             text_.begin() + static_cast<std::ptrdiff_t>(end), '\n'));
        pos_ = end;
    }

    // [Name "value"]
    std::expected<void, PgnError> tag_pair() {
        ++pos_;
        skip_space();
        const std::size_t name_start = pos_;
        while (pos_ < text_.size() && (std::isalnum(static_cast<unsigned char>(text_[pos_])) || text_[pos_] == '_')) ++pos_;
        std::string name(text_.substr(name_start, pos_ - name_start));
        if (name.empty()) return fail("tag without a name");
        skip_space();
        if (pos_ >= text_.size() || text_[pos_] != '"') return fail(std::format("tag {} needs a quoted value", name));
        std::string value;
        for (++pos_;; ++pos_) {
            if (pos_ >= text_.size()) return fail(std::format("unterminated value of tag {}", name));
            if (text_[pos_] == '"') break;
            if (text_[pos_] == '\\' && pos_ + 1 < text_.size()) ++pos_;  // \" and \\ escapes
            value += text_[pos_];
        }
        ++pos_;
        skip_space();
        if (pos_ >= text_.size() || text_[pos_] != ']') return fail(std::format("tag {} is missing its ']'", name));
        ++pos_;
        if (name == "FEN") {
            const auto start = Position::from_fen(value);
            if (!start) return fail(std::format("bad FEN tag: {}", start.error()));
            game_.start = board_ = *start;
        }
        game_.tags.push_back({std::move(name), std::move(value)});
        return {};
    }

    // A word of movetext: a move number, a NAG, a result or a move (with an optional !? suffix).
    std::expected<void, PgnError> word() {
        const std::size_t start = pos_;
        while (pos_ < text_.size() && !is_space(text_[pos_]) && !std::string_view("{}()[];").contains(text_[pos_])) ++pos_;
        std::string_view w = text_.substr(start, pos_ - start);
        if (depth_ > 0 || w.starts_with('$')) return {};
        if (is_result(w)) {
            game_.result = std::string(w);
            done_ = true;
            return {};
        }
        // "12." or "12..." may be glued to the move ("12.e4").
        const auto digits = w.find_first_not_of("0123456789");
        if (digits != std::string_view::npos && digits > 0 && w[digits] == '.') w.remove_prefix(digits);
        while (w.starts_with('.')) w.remove_prefix(1);
        while (w.ends_with('!') || w.ends_with('?')) w.remove_suffix(1);
        if (w.empty() || std::ranges::all_of(w, [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }))
            return {};
        const auto m = parse_san(board_, w);
        if (!m) return fail(std::format("illegal or ambiguous move '{}'", w));
        game_.moves.push_back(*m);
        board_.make_move(*m);
        return {};
    }

    std::string_view text_;
    std::size_t pos_ = 0;
    int line_ = 1;
    int depth_ = 0;      // inside this many variations
    bool done_ = false;  // the game's result was read
    PgnGame game_;
    Position board_ = Position::start();
};

std::string escape(std::string_view s) {
    std::string out;
    for (const char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out;
}

}  // namespace

std::optional<std::string_view> PgnGame::tag(std::string_view name) const {
    const auto it = std::ranges::find(tags, name, &PgnTag::name);
    if (it == tags.end()) return std::nullopt;
    return it->value;
}

std::string to_string(const PgnError& e) { return std::format("line {}: {}", e.line, e.message); }

std::expected<PgnGame, PgnError> read_pgn(std::string_view text) { return Reader(text).run(); }

std::string write_pgn(const PgnGame& game) {
    // The Seven Tag Roster comes first, in this order, with these defaults.
    constexpr std::array<std::pair<std::string_view, std::string_view>, 7> roster{{
        {"Event", "?"}, {"Site", "?"}, {"Date", "????.??.??"}, {"Round", "?"},
        {"White", "?"}, {"Black", "?"}, {"Result", "*"},
    }};
    std::string out;
    auto write_tag = [&](std::string_view name, std::string_view value) {
        out += std::format("[{} \"{}\"]\n", name, escape(value));
    };
    for (const auto& [name, fallback] : roster)
        write_tag(name, name == "Result" ? std::string_view(game.result) : game.tag(name).value_or(fallback));
    if (game.start != Position::start()) {
        write_tag("SetUp", "1");
        write_tag("FEN", game.start.fen());
    }
    for (const PgnTag& t : game.tags) {
        const bool in_roster = std::ranges::find(roster, std::string_view(t.name), [](const auto& r) { return r.first; }) != roster.end();
        if (!in_roster && t.name != "SetUp" && t.name != "FEN") write_tag(t.name, t.value);
    }

    // The movetext, wrapped at 80 columns.
    std::vector<std::string> words;
    Position pos = game.start;
    for (std::size_t i = 0; i < game.moves.size(); ++i) {
        if (pos.side_to_move() == Color::White) words.push_back(std::format("{}.", pos.fullmove_number()));
        else if (i == 0) words.push_back(std::format("{}...", pos.fullmove_number()));
        words.push_back(to_san(pos, game.moves[i]));
        pos.make_move(game.moves[i]);
    }
    words.push_back(game.result);
    out += '\n';
    std::string line;
    for (const std::string& w : words) {
        if (!line.empty() && line.size() + 1 + w.size() > 80) {
            out += line + '\n';
            line.clear();
        }
        if (!line.empty()) line += ' ';
        line += w;
    }
    return out + line + '\n';
}

PgnGame to_pgn(const Game& game, std::vector<PgnTag> tags) {
    PgnGame pgn{std::move(tags), game.start_position(), {game.moves().begin(), game.moves().end()}, "*"};
    switch (game.result().outcome) {
        case Outcome::WhiteWins: pgn.result = "1-0"; break;
        case Outcome::BlackWins: pgn.result = "0-1"; break;
        case Outcome::Draw: pgn.result = "1/2-1/2"; break;
        case Outcome::Ongoing: break;
    }
    return pgn;
}

Game game_from_pgn(const PgnGame& pgn) {
    Game game(pgn.start);
    for (const Move& m : pgn.moves) game.play(m);
    return game;
}

}  // namespace chess
