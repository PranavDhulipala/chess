/**
 * @file review_panel.cpp
 * @brief ReviewPanel: analysing a finished game, its summary, the move shown,
 *        the engine's line after a move, and playing on from any position.
 */
#include "ui/review_panel.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

#include "core/notation.hpp"
#include "ui/style.hpp"

using namespace chess;
using ui::colorName;
using ui::gray;
using ui::qs;

namespace {

constexpr std::size_t LineLength = 8;  // half-moves of "what happens" shown


// "14." before White's move, "14..." before Black's.
QString moveNumber(const Position& before) {
    return QString::number(before.fullmove_number()) + (before.side_to_move() == Color::White ? "." : "...");
}

// A position with no legal moves gets no analysis line from an engine: its
// score is known anyway (mated, or a stalemate draw), from the side to move's view.
std::optional<SearchResult> terminal(const Position& pos) {
    if (!pos.legal_moves().empty()) return std::nullopt;
    SearchResult r;
    r.lines.push_back({.depth = 1, .multipv = 1, .score = pos.in_check() ? Score::mate(0) : Score::cp(0), .pv = {}});
    return r;
}

bool isBad(Grade g) { return g >= Grade::Inaccuracy; }

}  // namespace

ReviewPanel::ReviewPanel(GameController& game, QWidget* parent) : QGroupBox(tr("Game review"), parent), game_(game) {
    auto* layout = new QVBoxLayout(this);
    start_ = new QPushButton(tr("Game review"));
    start_->setToolTip(tr("Grade every move of both sides, see the key moments, and replay your mistakes"));
    layout->addWidget(start_);

    const auto label = [layout] {
        auto* l = new QLabel;
        l->setWordWrap(true);
        l->setTextFormat(Qt::RichText);
        l->hide();
        layout->addWidget(l);
        return l;
    };
    summary_ = label();
    move_ = label();
    connect(summary_, &QLabel::linkActivated, this, [this](const QString& link) {
        // "c<side><grade>" is a count: list its moves (a second click closes the list); a number is a move.
        if (link.startsWith('c')) {
            const std::pair picked{static_cast<Color>(link.mid(1, 1).toInt()), static_cast<Grade>(link.mid(2).toInt())};
            listed_ = listed_ == picked ? std::nullopt : std::optional(picked);
            showSummary();
            return;
        }
        emit goToRequested(link.toInt() + 1);
    });

    auto* row = new QHBoxLayout;
    line_ = new QPushButton(tr("Show what happens"));
    line_->setToolTip(tr("Play the engine's line after this move on the board"));
    retry_ = new QPushButton(tr("Retry"));
    retry_->setToolTip(tr("Go back to before this move and play from there"));
    again_ = new QPushButton(tr("Try again"));
    show_best_ = new QPushButton(tr("Show best"));
    next_ = new QPushButton(tr("Next mistake"));
    back_ = new QPushButton(tr("Back"));
    back_->setToolTip(tr("Back to the game's move"));
    for (auto* b : {line_, retry_, again_, show_best_, next_, back_}) {
        b->hide();
        row->addWidget(b);
    }
    layout->addLayout(row);
    mistakes_ = new QPushButton(tr("Retry my mistakes"));
    mistakes_->setToolTip(tr("Play each of your mistakes and blunders again, one after the other"));
    mistakes_->hide();
    layout->addWidget(mistakes_);

    line_timer_ = new QTimer(this);
    line_timer_->setInterval(900);
    connect(line_timer_, &QTimer::timeout, this, &ReviewPanel::stepLine);
    reply_timer_ = new QTimer(this);
    reply_timer_->setSingleShot(true);
    reply_timer_->setInterval(700);
    connect(reply_timer_, &QTimer::timeout, this, &ReviewPanel::playReply);
    connect(start_, &QPushButton::clicked, this, &ReviewPanel::start);
    connect(line_, &QPushButton::clicked, this, &ReviewPanel::startLine);
    connect(retry_, &QPushButton::clicked, this, [this] {
        mistakes_left_.clear();
        if (const auto p = shownPly()) startRetry(*p);
    });
    connect(again_, &QPushButton::clicked, this, [this] { startRetry(retry_ply_); });
    connect(show_best_, &QPushButton::clicked, this, [this] {
        // After a move that didn't work, take it back (and the engine's answer) first.
        if (tried_review_ && !is_good(tried_review_->feedback.grade)) {
            reply_timer_->stop();
            tried_.resize(tried_.size() - (tried_.size() % 2 == 1 ? 1 : 2));
        }
        tried_review_.reset();
        show_best_arrow_ = true;
        if (const Position now = triedPosition(); !terminal(now)) game_.request_analysis(now.fen(), game_.settings().analysis_time);
        emit boardChanged();
        showMove();
    });
    connect(next_, &QPushButton::clicked, this, &ReviewPanel::nextMistake);
    connect(back_, &QPushButton::clicked, this, [this] {
        line_timer_->stop();
        reply_timer_->stop();
        mistakes_left_.clear();
        mode_ = Mode::Browse;
        emit boardChanged();
        showMove();
    });
    connect(mistakes_, &QPushButton::clicked, this, &ReviewPanel::retryMistakes);
    hide();
}

// ============================================================================
// The review
// ============================================================================

std::string ReviewPanel::gameKey() const {
    std::string key = game_.game().start_position().fen();
    for (const Move& m : game_.game().moves()) key += ' ' + to_uci(m);
    return key;
}

void ReviewPanel::refresh() {
    const bool over = game_.started() && game_.state() == GameState::GameOver;
    if (started_ && (!over || gameKey() != key_)) stop();
    setVisible(over);
}

void ReviewPanel::start() {
    key_ = gameKey();
    started_ = true;
    reviews_.assign(game_.game().moves().size(), std::nullopt);
    listed_.reset();
    mode_ = Mode::Browse;
    start_->hide();
    // Every position, once: the coach caches by position, so those analysed during the game are free.
    for (const Position& pos : game_.game().positions())
        if (!terminal(pos)) game_.request_analysis(pos.fen(), game_.settings().analysis_time);
    regrade();
    showSummary();
    showMove();
    emit notesChanged();
    emit boardChanged();  // the moves graded already bring their arrows
}

void ReviewPanel::stop() {
    started_ = false;
    reviews_.clear();
    mistakes_left_.clear();
    line_timer_->stop();
    reply_timer_->stop();
    mode_ = Mode::Browse;
    start_->show();
    for (auto* w : std::initializer_list<QWidget*>{summary_, move_, line_, retry_, again_, show_best_, next_, back_, mistakes_}) w->hide();
    emit notesChanged();
    emit boardChanged();
}

void ReviewPanel::regrade() {
    const auto positions = game_.game().positions();
    const auto moves = game_.game().moves();
    bool changed = false;
    for (std::size_t p = 0; p < reviews_.size() && p < moves.size(); ++p) {
        if (reviews_[p]) continue;
        const SearchResult* pre = game_.analysis(positions[p].fen());
        const auto end = terminal(positions[p + 1]);
        const SearchResult* post = end ? &*end : game_.analysis(positions[p + 1].fen());
        if (!pre || !post) continue;
        reviews_[p] = review_move(positions[p], moves[p], *pre, *post);
        changed = changed || reviews_[p].has_value();
    }
    if (changed) emit notesChanged();
}

void ReviewPanel::analysisReady() {
    if (!started_) return;
    const auto graded = std::ranges::count_if(reviews_, [](const auto& r) { return r.has_value(); });
    regrade();
    if (std::ranges::count_if(reviews_, [](const auto& r) { return r.has_value(); }) != graded) {
        showSummary();
        if (mode_ == Mode::Browse) showMove();
        emit boardChanged();  // the new grades bring their arrows
    }
    if (mode_ == Mode::Retry) {
        gradeTry();
        emit boardChanged();  // Show best's arrow may have waited for this analysis
    }
}

bool ReviewPanel::analysing() const {
    return started_ && std::ranges::any_of(reviews_, [](const auto& r) { return !r.has_value(); });
}

std::vector<PlyNote> ReviewPanel::notes() const {
    if (!started_) return {};
    std::vector<PlyNote> notes = game_.notes();
    for (std::size_t p = 0; p < notes.size() && p < reviews_.size(); ++p) {
        if (!reviews_[p]) continue;
        notes[p].feedback = reviews_[p]->feedback;
        notes[p].best_san = reviews_[p]->best_san;
    }
    return notes;
}

// ============================================================================
// What the box says
// ============================================================================

void ReviewPanel::showSummary() {
    const auto graded = static_cast<std::size_t>(std::ranges::count_if(reviews_, [](const auto& r) { return r.has_value(); }));
    if (graded < reviews_.size()) {
        summary_->setText(gray(tr("Analysing the game: %1 of %2 moves graded…").arg(graded).arg(reviews_.size())));
        summary_->show();
        return;
    }
    const Color first = game_.game().start_position().side_to_move();
    const ReviewSummary s = summarize(reviews_, first);
    const auto side = [](Color c) { return static_cast<std::size_t>(c); };
    const auto accuracy = [&](Color c) {
        return s.accuracy[side(c)] ? QString::number(*s.accuracy[side(c)], 'f', 1) : tr("none");
    };
    const auto positions = game_.game().positions();
    const auto moveLink = [&](std::size_t p) {
        return QStringLiteral("<a href='%1'>%2 %3%4</a>")
            .arg(p)
            .arg(moveNumber(positions[p]), qs(game_.notes()[p].san), qs(grade_symbol(reviews_[p]->feedback.grade)));
    };
    QString html = tr("<b>Accuracy</b>: White <b>%1</b>, Black <b>%2</b>").arg(accuracy(Color::White), accuracy(Color::Black));
    html += "<table cellspacing='0' cellpadding='1'><tr><td>" + gray(tr("click a count")) +
            "</td><td align='right'>&nbsp;White&nbsp;</td><td align='right'>&nbsp;Black</td></tr>";
    for (int g = 0; g < 8; ++g) {
        const auto count = [&](Color c) {
            const int n = s.counts[side(c)][static_cast<std::size_t>(g)];
            if (n == 0) return QStringLiteral("0");
            const bool open = listed_ == std::pair{c, static_cast<Grade>(g)};
            return QStringLiteral("<a href='c%1%2'>%3</a>").arg(static_cast<int>(c)).arg(g).arg(open ? "<b>" + QString::number(n) + "</b>" : QString::number(n));
        };
        if (s.counts[side(Color::White)][static_cast<std::size_t>(g)] + s.counts[side(Color::Black)][static_cast<std::size_t>(g)] == 0) continue;
        html += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td><td align='right'>%3</td></tr>")
                    .arg(ui::gradeTag(static_cast<Grade>(g)), count(Color::White), count(Color::Black));
    }
    html += "</table>";
    if (listed_) {
        QStringList links;
        for (std::size_t p = 0; p < reviews_.size(); ++p)
            if (reviews_[p]->feedback.grade == listed_->second && positions[p].side_to_move() == listed_->first) links << moveLink(p);
        html += tr("%1's %2: %3<br>").arg(colorName(listed_->first), ui::gradeTag(listed_->second), links.join(", "));
    }
    if (!s.key_moments.empty()) {
        QStringList links;
        for (const std::size_t p : s.key_moments) links << moveLink(p);
        html += tr("<b>Key moments</b> (click one): %1").arg(links.join(", "));
    }
    summary_->setText(html);
    summary_->show();
    mistakes_->setVisible(!myMistakes().empty());
}

std::optional<std::size_t> ReviewPanel::shownPly() const {
    if (shown_ <= 0 || static_cast<std::size_t>(shown_) > reviews_.size()) return std::nullopt;
    return static_cast<std::size_t>(shown_ - 1);
}

void ReviewPanel::showPly(int index) {
    if (index != shown_) {
        shown_ = index;
        if (mode_ != Mode::Browse) {
            line_timer_->stop();
            mode_ = Mode::Browse;
            emit boardChanged();
        }
    }
    if (started_) showMove();
}

void ReviewPanel::showMove() {
    for (auto* b : {line_, retry_, again_, show_best_, next_, back_}) b->hide();
    move_->show();
    const auto p = shownPly();
    if (mode_ == Mode::Line) {
        const auto positions = game_.game().positions();
        const std::size_t ply = *shownPly();
        QStringList sans;
        for (std::size_t i = 0; i < line_moves_.size(); ++i) {
            const Position& before = line_positions_[i];
            const QString number = i == 0 || before.side_to_move() == Color::White ? moveNumber(before) + " " : QString();
            const QString san = number + qs(to_san(before, line_moves_[i]));
            sans << (i < line_at_ ? "<b>" + san + "</b>" : gray(san));
        }
        move_->setText(tr("What happens after %1 %2: %3")
                           .arg(moveNumber(positions[ply]), qs(game_.notes()[ply].san),
                                sans.isEmpty() ? tr("the engine has no line here.") : sans.join(' ')));
        line_->setText(tr("Replay"));
        line_->setVisible(!line_moves_.empty());
        back_->show();
        return;
    }
    const auto positions = game_.game().positions();
    if (mode_ == Mode::Retry) {
        showRetry();
        return;
    }
    if (!p) {
        move_->setText(gray(tr("Step through the game with ▶ (Right arrow), click a count or a key moment, "
                               "or move a piece to play from here.")));
        return;
    }
    const Position& before = positions[*p];
    const QString played = moveNumber(before) + " " + qs(game_.notes()[*p].san);
    const auto& review = reviews_[*p];
    if (!review) {
        move_->setText(gray(tr("<b>%1</b>: still being analysed…").arg(played)));
        return;
    }
    QString text = ui::gradeTag(review->feedback.grade, played + ": ");
    if (!review->feedback.note.empty()) text += "<br>" + qs(review->feedback.note);
    if (review->best_uci == to_uci(game_.game().moves()[*p])) text += tr("<br>The engine's choice too.");
    else if (!review->best_uci.empty()) text += tr("<br>Best was <b>%1</b> (green arrow).").arg(qs(review->best_san));
    if (!positions[*p + 1].legal_moves().empty())
        text += gray(tr("<br>Move a piece to play on from here and see how the game could go."));
    move_->setText(text);
    line_->setText(tr("Show what happens"));
    line_->setVisible(!review->what_next.empty());
    retry_->setVisible(true);
}

void ReviewPanel::showRetry() {
    const auto positions = game_.game().positions();
    const Position& from = positions[retry_ply_];
    const QString who = colorName(from.side_to_move());
    const bool game_move = retry_ply_ < reviews_.size();  // false: playing on after the game's last move
    QStringList text;

    // The moves so far, numbered ("41... Kd5 42. Rd4+"), and the one you played last.
    Position pos = from;
    Position your_before = from;
    QStringList sans;
    for (std::size_t i = 0; i < tried_.size(); ++i) {
        if (i % 2 == 0) your_before = pos;
        const QString number = i == 0 || pos.side_to_move() == Color::White ? moveNumber(pos) + " " : QString();
        sans << number + qs(to_san(pos, tried_[i]));
        pos = pos.after(tried_[i]);
    }
    if (!sans.isEmpty()) text << tr("Your line: <b>%1</b>").arg(sans.join(' '));

    // The engine's best move here, for Show best.
    const auto best = [&] {
        const SearchResult* r = game_.analysis(pos.fen());
        const auto m = r ? parse_uci(pos, r->bestmove) : std::nullopt;
        return m ? tr("Best here is <b>%1</b> (green arrow): play it, or another move.").arg(qs(to_san(pos, *m)))
                 : gray(tr("Finding the best move…"));
    };

    if (tried_.empty()) {
        if (show_best_arrow_) text << best();
        else if (!game_move) text << tr("Play on from here as %1.").arg(who);
        else {
            const QString played = moveNumber(from) + " " + qs(game_.notes()[retry_ply_].san);
            const auto& review = reviews_[retry_ply_];
            if (review && review->best_uci == to_uci(game_.game().moves()[retry_ply_]))
                text << tr("Your turn as %1. The game went <b>%2</b>, the engine's choice: try another move and see what happens.").arg(who, played);
            else
                text << tr("Your turn as %1: find a better move than <b>%2</b>.").arg(who, played);
        }
    } else if (!tried_review_) {
        if (tried_.size() % 2 == 1) text << gray(tr("Checking your move…"));
    } else {
        const std::size_t yours = tried_.size() % 2 == 1 ? tried_.size() - 1 : tried_.size() - 2;
        const Grade g = tried_review_->feedback.grade;
        QString line = ui::gradeTag(g, qs(to_san(your_before, tried_[yours])) + ": ");
        if (!tried_review_->feedback.note.empty()) line += " " + qs(tried_review_->feedback.note);
        line += is_good(g) ? tr(" That works.") : tr(" Not yet.");
        if (is_good(g) && to_uci(tried_[yours]) != tried_review_->best_uci)
            line += gray(tr(" The engine's choice was <b>%1</b>.").arg(qs(tried_review_->best_san)));
        text << line;
    }
    if (!tried_.empty()) {
        if (pos.legal_moves().empty())
            text << (pos.in_check() ? tr("<b>Checkmate: %1 wins.</b>").arg(colorName(~pos.side_to_move())) : tr("<b>Stalemate: a draw.</b>"));
        else if (tried_.size() % 2 == 1) text << gray(tr("The engine answers…"));
        else text << (show_best_arrow_ ? best() : tr("Your move."));
    }

    again_->setVisible(!tried_.empty());
    show_best_->setVisible((yourTurn() && !show_best_arrow_) || (tried_review_ && !is_good(tried_review_->feedback.grade)));
    if (!mistakes_left_.empty()) {
        next_->setText(tr("Next mistake (%1 left)").arg(mistakes_left_.size()));
        next_->show();
    }
    move_->setText(text.join("<br>"));
    back_->show();
}

// ============================================================================
// Show what happens
// ============================================================================

void ReviewPanel::startLine() {
    const auto p = shownPly();
    if (!p || !reviews_[*p]) return;
    line_positions_ = {game_.game().positions()[*p + 1]};
    line_moves_.clear();
    for (const std::string& uci : reviews_[*p]->what_next) {
        if (line_moves_.size() == LineLength) break;
        const auto m = parse_uci(line_positions_.back(), uci);
        if (!m) break;
        line_moves_.push_back(*m);
        line_positions_.push_back(line_positions_.back().after(*m));
    }
    line_at_ = 0;
    mode_ = Mode::Line;
    line_timer_->start();
    emit boardChanged();
    showMove();
}

void ReviewPanel::stepLine() {
    if (line_at_ >= line_moves_.size()) {
        line_timer_->stop();
        return;
    }
    ++line_at_;
    emit boardChanged();
    showMove();
}

// ============================================================================
// Retry
// ============================================================================

void ReviewPanel::startRetry(std::size_t ply) {
    const auto positions = game_.game().positions();
    if (ply >= positions.size() || positions[ply].legal_moves().empty()) return;
    line_timer_->stop();
    reply_timer_->stop();
    mode_ = Mode::Retry;
    retry_ply_ = ply;
    tried_.clear();
    tried_review_.reset();
    show_best_arrow_ = false;
    game_.request_analysis(positions[ply].fen(), game_.settings().analysis_time);  // usually cached: grades your first move
    emit boardChanged();
    showMove();
}

bool ReviewPanel::tryMove(const Move& m) {
    if (!started_) return false;
    if (mode_ == Mode::Browse) startRetry(static_cast<std::size_t>(shown_));  // a move on the position shown
    if (!yourTurn()) return false;
    tried_.push_back(m);
    tried_review_.reset();
    show_best_arrow_ = false;
    if (const Position after = triedPosition(); !terminal(after)) game_.request_analysis(after.fen(), game_.settings().analysis_time);
    gradeTry();
    emit boardChanged();
    showMove();
    return true;
}

void ReviewPanel::gradeTry() {
    if (tried_.size() % 2 == 0 || tried_review_) return;  // no move of yours waiting
    Position before = game_.game().positions()[retry_ply_];
    for (std::size_t i = 0; i + 1 < tried_.size(); ++i) before = before.after(tried_[i]);
    const Position after = before.after(tried_.back());
    const SearchResult* pre = game_.analysis(before.fen());
    const auto end = terminal(after);
    const SearchResult* post = end ? &*end : game_.analysis(after.fen());
    if (!pre || !post) return;
    tried_review_ = review_move(before, tried_.back(), *pre, *post);
    if (tried_review_ && !end) reply_timer_->start();
    showMove();
}

void ReviewPanel::playReply() {
    if (mode_ != Mode::Retry || tried_.size() % 2 == 0) return;
    const Position now = triedPosition();
    const SearchResult* r = game_.analysis(now.fen());
    const auto m = r ? parse_uci(now, r->bestmove) : std::nullopt;
    if (!m) return;
    tried_.push_back(*m);
    // Analysed now, so your next move can be graded as soon as you play it.
    if (const Position next = now.after(*m); !terminal(next)) game_.request_analysis(next.fen(), game_.settings().analysis_time);
    emit boardChanged();
    showMove();
}

Position ReviewPanel::triedPosition() const {
    Position pos = game_.game().positions()[retry_ply_];
    for (const Move& m : tried_) pos = pos.after(m);
    return pos;
}

bool ReviewPanel::yourTurn() const {
    return mode_ == Mode::Retry && tried_.size() % 2 == 0 && !triedPosition().legal_moves().empty();
}

std::vector<std::size_t> ReviewPanel::myMistakes() const {
    // Your side(s): the ones the engine didn't play; with the engine on both, both.
    std::vector<Color> sides;
    for (const Color c : {Color::White, Color::Black})
        if (!game_.engine_plays(c)) sides.push_back(c);
    if (sides.empty()) sides = {Color::White, Color::Black};
    std::vector<std::size_t> out;
    const auto positions = game_.game().positions();
    for (std::size_t p = 0; p < reviews_.size(); ++p)
        if (reviews_[p] && reviews_[p]->feedback.grade >= Grade::Mistake && std::ranges::find(sides, positions[p].side_to_move()) != sides.end())
            out.push_back(p);
    return out;
}

void ReviewPanel::retryMistakes() {
    mistakes_left_ = myMistakes();
    nextMistake();
}

void ReviewPanel::nextMistake() {
    if (mistakes_left_.empty()) return;
    const std::size_t p = mistakes_left_.front();
    mistakes_left_.erase(mistakes_left_.begin());
    emit goToRequested(static_cast<int>(p) + 1);  // the move list follows; it resets the mode, so retry after
    startRetry(p);
}

// ============================================================================
// What the board shows
// ============================================================================

std::optional<Position> ReviewPanel::boardPosition() const {
    switch (mode_) {
        case Mode::Browse: return std::nullopt;
        case Mode::Line: return line_positions_[line_at_];
        case Mode::Retry: return triedPosition();
    }
    return std::nullopt;
}

std::optional<Move> ReviewPanel::boardLastMove() const {
    switch (mode_) {
        case Mode::Browse: return std::nullopt;
        case Mode::Line:
            if (line_at_ > 0) return line_moves_[line_at_ - 1];
            if (const auto p = shownPly()) return game_.game().moves()[*p];
            return std::nullopt;
        case Mode::Retry: return tried_.empty() ? std::nullopt : std::optional(tried_.back());
    }
    return std::nullopt;
}

std::optional<Color> ReviewPanel::movableColor() const {
    if (!started_) return std::nullopt;
    if (mode_ == Mode::Browse) {
        // Any position of the game: a move on it plays on from there.
        const auto positions = game_.game().positions();
        if (shown_ < 0 || static_cast<std::size_t>(shown_) >= positions.size()) return std::nullopt;
        const Position& pos = positions[static_cast<std::size_t>(shown_)];
        return pos.legal_moves().empty() ? std::nullopt : std::optional(pos.side_to_move());
    }
    return yourTurn() ? std::optional(triedPosition().side_to_move()) : std::nullopt;
}

std::vector<BoardWidget::Arrow> ReviewPanel::arrows() const {
    const QColor green(46, 160, 67, 210), red(211, 47, 47, 170);
    const auto arrow = [](const Position& pos, const std::string& uci, QColor c) -> std::vector<BoardWidget::Arrow> {
        const auto m = parse_uci(pos, uci);
        if (!m) return {};
        return {{m->from, m->to, c}};
    };
    if (!started_) return {};
    const auto positions = game_.game().positions();
    if (mode_ == Mode::Retry) {
        if (!show_best_arrow_ || !yourTurn()) return {};
        const Position now = triedPosition();
        const SearchResult* r = game_.analysis(now.fen());
        return r ? arrow(now, r->bestmove, green) : std::vector<BoardWidget::Arrow>{};
    }
    const auto p = shownPly();
    if (mode_ != Mode::Browse || !p || !reviews_[*p]) return {};
    const MoveReview& r = *reviews_[*p];
    const std::string played = to_uci(game_.game().moves()[*p]);
    if (r.best_uci.empty() || r.best_uci == played) return {};
    std::vector<BoardWidget::Arrow> out;
    if (isBad(r.feedback.grade)) out = arrow(positions[*p], played, red);
    for (const auto& a : arrow(positions[*p], r.best_uci, green)) out.push_back(a);
    return out;
}
