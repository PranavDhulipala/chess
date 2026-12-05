#include "core/pgn.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <ranges>
#include <utility>

#include "core/notation.hpp"

namespace chess {

namespace {

bool is_space(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }
bool is_digit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }
bool is_symbol_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || std::string_view("_+#=:/-").contains(c);
}

// "!" -> 1, "?" -> 2, "!!" -> 3, "??" -> 4, "!?" -> 5, "?!" -> 6 (the standard NAGs).
std::optional<int> suffix_nag(std::string_view s) {
    constexpr std::array<std::string_view, 7> suffixes{"", "!", "?", "!!", "??", "!?", "?!"};
    const auto it = std::ranges::find(suffixes, s);
    if (it == suffixes.begin() || it == suffixes.end()) return std::nullopt;
    return static_cast<int>(it - suffixes.begin());
}

// Collapses runs of whitespace (including newlines) into one space and trims.
std::string normalize_space(std::string_view s) {
    std::string out;
    bool pending_space = false;
    for (const char c : s) {
        if (is_space(c)) {
            pending_space = !out.empty();
            continue;
        }
        if (pending_space) out += ' ';
        pending_space = false;
        out += c;
    }
    return out;
}

constexpr std::array<std::string_view, 4> Results{"1-0", "0-1", "1/2-1/2", "*"};
bool is_result(std::string_view s) { return std::ranges::find(Results, s) != Results.end(); }

// The tokenizer's cursor over the text, tracking the line number.
class Lexer {
public:
    explicit Lexer(std::string_view text) : text_(text) {}

    std::expected<std::vector<pgn::Lexeme>, PgnError> run();

private:
    char peek(std::size_t ahead = 0) const { return pos_ + ahead < text_.size() ? text_[pos_ + ahead] : '\0'; }
    char get() {
        const char c = text_[pos_++];
        if (c == '\n') ++line_;
        return c;
    }
    std::unexpected<PgnError> fail(std::string message) const { return std::unexpected(PgnError{line_, std::move(message)}); }
    void push(pgn::Token t, int line) { out_.push_back({std::move(t), line}); }

    std::expected<void, PgnError> tag_pair();
    std::expected<void, PgnError> symbol();

    std::string_view text_;
    std::size_t pos_ = 0;
    int line_ = 1;
    std::vector<pgn::Lexeme> out_;
};

// [Name "value"]  (we are just past the '[')
std::expected<void, PgnError> Lexer::tag_pair() {
    const int line = line_;
    // BEGIN SOLUTION(track1): Read a tag pair: name, then a quoted value with \" and \\ escapes, then ']'.
    auto skip_space = [&] {
        while (pos_ < text_.size() && is_space(peek())) get();
    };
    skip_space();
    const std::size_t name_start = pos_;
    while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_') get();
    std::string name(text_.substr(name_start, pos_ - name_start));
    if (name.empty()) return fail("tag without a name");
    skip_space();
    if (peek() != '"') return fail(std::format("tag {} needs a quoted value", name));
    get();
    std::string value;
    while (true) {
        if (pos_ >= text_.size()) return fail(std::format("unterminated value of tag {}", name));
        char c = get();
        if (c == '"') break;
        if (c == '\\' && (peek() == '"' || peek() == '\\')) c = get();
        value += c;
    }
    skip_space();
    if (peek() != ']') return fail(std::format("tag {} is missing its ']'", name));
    get();
    push(pgn::TagToken{std::move(name), std::move(value)}, line);
    return {};
    // STUB (void)line; return fail("tag pairs: not implemented");
    // END SOLUTION
}

// A word of movetext: a move number, a result or a move (plus an optional !? suffix).
std::expected<void, PgnError> Lexer::symbol() {
    const std::size_t start = pos_;
    while (is_symbol_char(peek())) get();
    const std::string_view word = text_.substr(start, pos_ - start);
    // BEGIN SOLUTION(track1): Classify the word: digits (+ dots) = move number, a result, or a move with an optional !/? suffix as a NAG.
    if (std::ranges::all_of(word, is_digit)) {  // "12." or "12..." (or a bare "12")
        while (peek() == '.') get();
        return {};
    }
    if (is_result(word)) {
        push(pgn::ResultToken{word}, line_);
        return {};
    }
    push(pgn::MoveToken{word}, line_);
    const std::size_t suffix_start = pos_;
    while (peek() == '!' || peek() == '?') get();
    if (pos_ > suffix_start) {
        const auto nag = suffix_nag(text_.substr(suffix_start, pos_ - suffix_start));
        if (!nag) return fail(std::format("unknown annotation '{}'", text_.substr(suffix_start, pos_ - suffix_start)));
        push(pgn::NagToken{*nag}, line_);
    }
    return {};
    // STUB return fail(std::format("movetext: not implemented ('{}')", word));
    // END SOLUTION
}

std::expected<std::vector<pgn::Lexeme>, PgnError> Lexer::run() {
    bool line_start = true;
    while (pos_ < text_.size()) {
        const char c = peek();
        if (c == '\n') {
            get();
            line_start = true;
            continue;
        }
        const bool first_column = std::exchange(line_start, false);
        if (is_space(c)) {
            get();
            continue;
        }
        const int line = line_;
        if (c == '%' && first_column) {  // escape line: ignored
            while (pos_ < text_.size() && peek() != '\n') get();
        } else if (c == ';') {  // comment to end of line
            get();
            const std::size_t start = pos_;
            while (pos_ < text_.size() && peek() != '\n') get();
            push(pgn::CommentToken{text_.substr(start, pos_ - start)}, line);
        } else if (c == '{') {  // comment to the closing brace (no nesting)
            get();
            const std::size_t start = pos_;
            while (pos_ < text_.size() && peek() != '}') get();
            if (pos_ >= text_.size()) return std::unexpected(PgnError{line, "unterminated { comment"});
            push(pgn::CommentToken{text_.substr(start, pos_ - start)}, line);
            get();
        } else if (c == '[') {
            get();
            if (auto ok = tag_pair(); !ok) return std::unexpected(ok.error());
        } else if (c == '(') {
            get();
            push(pgn::VariationStart{}, line);
        } else if (c == ')') {
            get();
            push(pgn::VariationEnd{}, line);
        } else if (c == '$') {
            get();
            int value = 0, digits = 0;
            for (; is_digit(peek()) && digits < 4; ++digits) value = value * 10 + (get() - '0');
            if (digits == 0) return std::unexpected(PgnError{line, "'$' must be followed by a number"});
            push(pgn::NagToken{value}, line);
        } else if (c == '*') {
            get();
            push(pgn::ResultToken{text_.substr(pos_ - 1, 1)}, line);
        } else if (c == '!' || c == '?') {  // a detached suffix, as in "e4 !?"
            const std::size_t start = pos_;
            while (peek() == '!' || peek() == '?') get();
            const auto nag = suffix_nag(text_.substr(start, pos_ - start));
            if (!nag) return std::unexpected(PgnError{line, "unknown annotation"});
            push(pgn::NagToken{*nag}, line);
        } else if (is_symbol_char(c)) {
            if (auto ok = symbol(); !ok) return std::unexpected(ok.error());
        } else {
            return std::unexpected(PgnError{line, std::format("unexpected character '{}'", c)});
        }
    }
    return std::move(out_);
}

// Turns tokens into games.
class GameParser {
public:
    explicit GameParser(bool first_only) : first_only_(first_only) {}

    std::expected<std::vector<PgnGame>, PgnError> run(std::span<const pgn::Lexeme> lexemes) {
        for (const auto& [token, line] : lexemes) {
            line_ = line;
            if (auto ok = std::visit(*this, token); !ok) return std::unexpected(ok.error());
            if (first_only_ && !games_.empty()) return std::move(games_);
        }
        if (depth_ > 0) return fail("a variation is not closed");
        if (started_) finish(std::nullopt);
        if (games_.empty()) return std::unexpected(PgnError{line_, "no game found"});
        return std::move(games_);
    }

    using Result = std::expected<void, PgnError>;

    // One overload per token type: std::visit picks the right one.
    // BEGIN SOLUTION(track1): Handle each token: tags (FEN!), moves (parse_san at depth 0), comments, NAGs, variations, results.
    Result operator()(const pgn::TagToken& t) {
        if (depth_ > 0) return fail("a tag inside a variation");
        if (!game_.moves.empty() || !game_.intro_comment.empty()) finish(std::nullopt);  // a new game without a result
        started_ = true;
        if (t.name == "FEN") {
            auto start = Position::from_fen(t.value);
            if (!start) return fail(std::format("bad FEN tag: {}", start.error()));
            game_.start = pos_ = *start;
        }
        game_.tags.push_back({t.name, t.value});
        return {};
    }
    Result operator()(const pgn::MoveToken& t) {
        if (depth_ > 0) return {};  // inside a variation: skipped
        started_ = true;
        const auto m = parse_san(pos_, t.san);
        if (!m) return fail(std::format("illegal or ambiguous move '{}'", t.san));
        game_.moves.push_back({*m, to_san(pos_, *m), {}, {}});
        pos_.make_move(*m);
        return {};
    }
    Result operator()(const pgn::CommentToken& t) {
        if (depth_ > 0) return {};
        started_ = true;
        std::string& target = game_.moves.empty() ? game_.intro_comment : game_.moves.back().comment;
        const std::string text = normalize_space(t.text);
        if (!text.empty()) target += (target.empty() ? "" : " ") + text;
        return {};
    }
    Result operator()(const pgn::NagToken& t) {
        if (depth_ > 0) return {};
        if (game_.moves.empty()) return fail("an annotation before the first move");
        game_.moves.back().nags.push_back(t.value);
        return {};
    }
    Result operator()(pgn::VariationStart) {
        if (depth_ == 0 && game_.moves.empty()) return fail("a variation before the first move");
        ++depth_;
        return {};
    }
    Result operator()(pgn::VariationEnd) {
        if (depth_ == 0) return fail("')' without '('");
        --depth_;
        return {};
    }
    Result operator()(const pgn::ResultToken& t) {
        if (depth_ > 0) return fail("a result inside a variation");
        finish(std::string(t.text));
        return {};
    }
    // STUB template <class T> Result operator()(const T&) { return fail("parser: not implemented"); }
    // END SOLUTION

private:
    std::unexpected<PgnError> fail(std::string message) const { return std::unexpected(PgnError{line_, std::move(message)}); }

    void finish(std::optional<std::string> result) {
        if (result) game_.result = *result;
        else if (const auto tag = game_.tag("Result"); tag && is_result(*tag)) game_.result = *tag;
        games_.push_back(std::exchange(game_, PgnGame{}));
        pos_ = Position::start();
        started_ = false;
    }

    bool first_only_;
    std::vector<PgnGame> games_;
    PgnGame game_;
    Position pos_ = Position::start();
    int depth_ = 0;
    int line_ = 1;
    bool started_ = false;
};

std::string escape(std::string_view s) {
    std::string out;
    for (const char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out;
}

// The movetext as words: "1.", "e4", "$1", "{a", "comment}", ..., "1-0".
std::vector<std::string> movetext_words(const PgnGame& game) {
    std::vector<std::string> words;
    auto add_comment = [&](std::string_view text) {
        std::string clean(text);
        std::erase(clean, '}');  // a '}' would end the comment early
        const std::string normal = normalize_space(clean);
        if (normal.empty()) return;
        std::string braced = "{" + normal + "}";
        for (const auto part : braced | std::views::split(' ')) words.emplace_back(part.begin(), part.end());
    };
    // BEGIN SOLUTION(track1): Number the moves ("12." before White, "12..." before Black at the start or after a comment), add NAGs and comments.
    add_comment(game.intro_comment);
    int number = game.start.fullmove_number();
    Color side = game.start.side_to_move();
    bool need_number = true;
    for (const PgnMove& m : game.moves) {
        if (side == Color::White) words.push_back(std::format("{}.", number));
        else if (need_number) words.push_back(std::format("{}...", number));
        words.push_back(m.san);
        for (const int nag : m.nags) words.push_back(std::format("${}", nag));
        need_number = !m.comment.empty();
        add_comment(m.comment);
        if (side == Color::Black) ++number;
        side = ~side;
    }
    // STUB (void)add_comment;
    // STUB for (const PgnMove& m : game.moves) words.push_back(m.san);
    // END SOLUTION
    words.push_back(game.result);
    return words;
}

// Joins words with spaces into lines of at most `width` characters.
std::string wrap(std::span<const std::string> words, std::size_t width) {
    std::string out, line;
    for (const std::string& w : words) {
        if (!line.empty() && line.size() + 1 + w.size() > width) {
            out += line + '\n';
            line.clear();
        }
        if (!line.empty()) line += ' ';
        line += w;
    }
    if (!line.empty()) out += line + '\n';
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------

std::optional<std::string_view> PgnGame::tag(std::string_view name) const {
    const auto it = std::ranges::find(tags, name, &PgnTag::name);
    if (it == tags.end()) return std::nullopt;
    return it->value;
}

void PgnGame::set_tag(std::string_view name, std::string value) {
    const auto it = std::ranges::find(tags, name, &PgnTag::name);
    if (it != tags.end()) it->value = std::move(value);
    else tags.push_back({std::string(name), std::move(value)});
}

std::string to_string(const PgnError& e) { return std::format("line {}: {}", e.line, e.message); }

std::expected<std::vector<pgn::Lexeme>, PgnError> pgn::tokenize(std::string_view text) { return Lexer(text).run(); }

std::expected<PgnGame, PgnError> read_pgn(std::string_view text) {
    // (C++23 has and_then / transform for this; MSVC 19.34 doesn't yet.)
    const auto lexemes = pgn::tokenize(text);
    if (!lexemes) return std::unexpected(lexemes.error());
    auto games = GameParser(true).run(*lexemes);
    if (!games) return std::unexpected(games.error());
    return std::move(games->front());
}

std::expected<std::vector<PgnGame>, PgnError> read_pgn_games(std::string_view text) {
    const auto lexemes = pgn::tokenize(text);
    if (!lexemes) return std::unexpected(lexemes.error());
    return GameParser(false).run(*lexemes);
}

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
    const bool custom_start = game.start != Position::start();
    if (custom_start) {
        write_tag("SetUp", "1");
        write_tag("FEN", game.start.fen());
    }
    for (const PgnTag& t : game.tags) {
        const bool in_roster = std::ranges::find(roster, std::string_view(t.name), [](const auto& r) { return r.first; }) != roster.end();
        if (!in_roster && t.name != "SetUp" && t.name != "FEN") write_tag(t.name, t.value);
    }
    out += '\n';
    out += wrap(movetext_words(game), 80);
    return out;
}

PgnGame to_pgn(const Game& game, std::vector<PgnTag> tags) {
    PgnGame pgn;
    pgn.tags = std::move(tags);
    pgn.start = game.start_position();
    const auto moves = game.moves();
    const auto positions = game.positions();
    for (std::size_t i = 0; i < moves.size(); ++i) pgn.moves.push_back({moves[i], to_san(positions[i], moves[i]), {}, {}});
    switch (game.result().outcome) {
        case Outcome::WhiteWins: pgn.result = "1-0"; break;
        case Outcome::BlackWins: pgn.result = "0-1"; break;
        case Outcome::Draw: pgn.result = "1/2-1/2"; break;
        case Outcome::Ongoing: pgn.result = "*"; break;
    }
    return pgn;
}

Game game_from_pgn(const PgnGame& pgn) {
    Game game(pgn.start);
    for (const PgnMove& m : pgn.moves) game.play(m.move);
    return game;
}

// Defining a deprecated function is not a use of it: no warning here.
Game to_game(const PgnGame& pgn) {
    // BEGIN SOLUTION(track12): Keep the deprecated to_game working as a thin wrapper over its replacement.
    return game_from_pgn(pgn);
    // STUB return Game(pgn.start);
    // END SOLUTION
}

}  // namespace chess
