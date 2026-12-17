/**
 * @file play_panel.cpp
 * @brief PlayPanel: the Play tab's layout, its status and coach texts, and
 *        stepping through the game's positions.
 */
#include "ui/play_panel.hpp"

#include <QCheckBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <initializer_list>

#include "ui/move_list_model.hpp"
#include "ui/move_list_view.hpp"
#include "ui/move_ranking.hpp"
#include "ui/style.hpp"

using namespace chess;
using namespace std::chrono_literals;
using ui::colorName;
using ui::qs;

namespace {

// `them`: the opponent's name ("Stockfish", "Chess engine").
QString endMessage(const GameEnd& e, Color me, const QString& them) {
    const bool i_won = (e.outcome == Outcome::WhiteWins) == (me == Color::White);
    switch (e.ending) {
        case Ending::Checkmate: return i_won ? QObject::tr("Checkmate, you win! \U0001F389") : QObject::tr("Checkmate. %1 wins.").arg(them);
        case Ending::Stalemate: return QObject::tr("Stalemate: a draw.");
        case Ending::FiftyMoveRule: return QObject::tr("Draw by the 50-move rule.");
        case Ending::ThreefoldRepetition: return QObject::tr("Draw by threefold repetition.");
        case Ending::InsufficientMaterial: return QObject::tr("Draw: neither side has enough pieces to mate.");
        case Ending::Resignation: return i_won ? QObject::tr("%1 resigned. You win!").arg(them) : QObject::tr("You resigned. %1 wins.").arg(them);
        case Ending::DrawAgreed: return QObject::tr("Draw agreed.");
        case Ending::Timeout:
            if (e.outcome == Outcome::Draw) return QObject::tr("Time is up, but nobody can mate: draw.");
            return i_won ? QObject::tr("%1 ran out of time. You win!").arg(them) : QObject::tr("Your time is up. %1 wins.").arg(them);
        case Ending::None: break;
    }
    // A stored game (or a result decided elsewhere) without a known reason.
    switch (e.outcome) {
        case Outcome::WhiteWins: return QObject::tr("White won (1-0).");
        case Outcome::BlackWins: return QObject::tr("Black won (0-1).");
        case Outcome::Draw: return QObject::tr("Draw (½-½).");
        case Outcome::Ongoing: break;
    }
    return QObject::tr("Game over.");
}

}  // namespace

// ============================================================================
// Building the tab
// ============================================================================

PlayPanel::PlayPanel(GameController& game, bool grade_moves, QWidget* plan_box, QWidget* review_box, MoveRanking& ranking,
                     QWidget* parent)
    : QWidget(parent), game_(game) {
    auto* layout = new QVBoxLayout(this);

    // The game is set up in the New game dialog; the tab says what it is.
    game_summary_ = new QLabel;
    game_summary_->setWordWrap(true);
    game_summary_->setTextFormat(Qt::RichText);
    opponent_info_ = new QLabel;
    opponent_info_->setStyleSheet("color: gray");
    opponent_info_->setWordWrap(true);
    auto* setupRow = new QHBoxLayout;
    auto* new_game_dialog = new QPushButton(tr("New game…"));
    new_game_dialog->setToolTip(tr("Side, time control, opponent and strength (Ctrl+N)"));
    connect(new_game_dialog, &QPushButton::clicked, this, &PlayPanel::newGameDialogRequested);
    setupRow->addWidget(new_game_dialog, 1);
    layout->addWidget(game_summary_);
    layout->addWidget(opponent_info_);
    layout->addLayout(setupRow);

    layout->addLayout(buildGameButtons());
    layout->addLayout(buildSides());
    layout->addWidget(review_box);
    layout->addWidget(plan_box);
    QWidget* coach_box = buildCoachBox(grade_moves);
    layout->addWidget(coach_box);

    move_model_ = new MoveListModel(this);
    move_model_->setShowGrades(grade_moves);
    moves_ = new MoveListView;
    moves_->setModel(move_model_);
    moves_->setMinimumHeight(130);
    connect(moves_, &QListView::clicked, this, [this](const QModelIndex& index) {
        goTo(index.data(MoveListModel::PlyRole).toInt() + 1);
    });
    layout->addWidget(moves_, 2);
    layout->addLayout(buildNavigation());
    layout->addWidget(ranking.button());
    layout->addWidget(ranking.info());
    layout->addWidget(ranking.list(), 3);
    for (QWidget* w : std::initializer_list<QWidget*>{coach_box, ranking.button(), ranking.info(), ranking.list()}) offline_only_.push_back(w);
}

void PlayPanel::setOnline(bool online) {
    online_ = online;
    for (QWidget* w : offline_only_) w->setVisible(!online);
    refreshControls(true);
}

QLayout* PlayPanel::buildGameButtons() {
    auto* buttons = new QGridLayout;
    auto* rematch = new QPushButton(tr("Rematch"));
    rematch->setToolTip(tr("A new game with the same settings (Ctrl+R)"));
    take_back_ = new QPushButton(tr("Take back"));
    redo_ = new QPushButton(tr("Redo"));
    hint_ = new QPushButton(tr("Hint"));
    auto* flip = new QPushButton(tr("Flip board"));
    pause_ = new QPushButton(tr("Pause"));
    draw_ = new QPushButton(tr("Offer draw"));
    resign_ = new QPushButton(tr("Resign"));
    switch_ = new QPushButton(tr("Switch sides"));
    buttons->addWidget(rematch, 0, 0);
    buttons->addWidget(take_back_, 0, 1);
    buttons->addWidget(redo_, 0, 2);
    buttons->addWidget(hint_, 0, 3);
    buttons->addWidget(flip, 1, 0);
    buttons->addWidget(pause_, 1, 1);
    buttons->addWidget(draw_, 1, 2);
    buttons->addWidget(resign_, 1, 3);
    buttons->addWidget(switch_, 2, 0, 1, 4);
    // Against a person online: no help, no take-backs, no pausing their clock.
    for (QWidget* w : std::initializer_list<QWidget*>{rematch, take_back_, redo_, hint_, pause_, draw_, switch_}) offline_only_.push_back(w);
    take_back_->setToolTip(tr("Take back your last move (Ctrl+Z)"));
    redo_->setToolTip(tr("Replay a move you took back (Ctrl+Y)"));
    hint_->setToolTip(tr("Arrows for every good move here, best in green; play whichever you like (H)"));
    pause_->setToolTip(tr("Pause or resume the game and the clocks (P)"));
    switch_->setToolTip(tr("Swap sides with the engine: it plays your position, you play its side (S)"));
    connect(rematch, &QPushButton::clicked, this, &PlayPanel::rematchRequested);
    connect(take_back_, &QPushButton::clicked, this, [this] { game_.undo(); });
    connect(redo_, &QPushButton::clicked, this, [this] { game_.redo(); });
    connect(hint_, &QPushButton::clicked, this, &PlayPanel::hintRequested);
    connect(flip, &QPushButton::clicked, this, &PlayPanel::flipRequested);
    connect(pause_, &QPushButton::clicked, this, &PlayPanel::pauseRequested);
    connect(draw_, &QPushButton::clicked, this, [this] { game_.offer_draw(); });
    connect(resign_, &QPushButton::clicked, this, &PlayPanel::resignRequested);
    connect(switch_, &QPushButton::clicked, this, &PlayPanel::switchSidesRequested);
    return buttons;
}

// Who plays each side. Untick both to play both sides yourself; tick one
// whenever you want the engine to take that side over and show where it leads.
QLayout* PlayPanel::buildSides() {
    auto* sides = new QHBoxLayout;
    auto* label = new QLabel(tr("Engine plays:"));
    sides->addWidget(label);
    engine_white_ = new QCheckBox(tr("White"));
    engine_black_ = new QCheckBox(tr("Black"));
    engine_white_->setToolTip(tr("Tick: the engine moves for White. Untick: you do (W)"));
    engine_black_->setToolTip(tr("Tick: the engine moves for Black. Untick: you do (B)"));
    sides->addWidget(engine_white_);
    sides->addWidget(engine_black_);
    for (QWidget* w : std::initializer_list<QWidget*>{label, engine_white_, engine_black_}) offline_only_.push_back(w);
    sides->addStretch(1);
    connect(engine_white_, &QCheckBox::toggled, this, [this](bool on) { emit enginePlaysChanged(Color::White, on); });
    connect(engine_black_, &QCheckBox::toggled, this, [this](bool on) { emit enginePlaysChanged(Color::Black, on); });
    return sides;
}

QWidget* PlayPanel::buildCoachBox(bool grade_moves) {
    auto* box = new QGroupBox(tr("Coach"));
    auto* layout = new QVBoxLayout(box);
    coach_on_ = new QCheckBox(tr("Grade my moves"));
    coach_on_->setChecked(grade_moves);
    connect(coach_on_, &QCheckBox::toggled, this, [this](bool on) {
        move_model_->setShowGrades(on);
        emit gradeMovesChanged(on);
    });
    coach_ = new QLabel;
    coach_->setWordWrap(true);
    coach_->setTextFormat(Qt::RichText);
    coach_->setMinimumHeight(64);
    coach_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(coach_on_);
    layout->addWidget(coach_);
    return box;
}

QLayout* PlayPanel::buildNavigation() {
    auto* nav = new QHBoxLayout;
    nav_first_ = new QPushButton(QStringLiteral("|◀"));
    nav_prev_ = new QPushButton(QStringLiteral("◀"));
    nav_next_ = new QPushButton(QStringLiteral("▶"));
    nav_last_ = new QPushButton(QStringLiteral("▶|"));
    for (auto* b : {nav_first_, nav_prev_, nav_next_, nav_last_}) nav->addWidget(b);
    nav_first_->setToolTip(tr("Start of the game (Home)"));
    nav_prev_->setToolTip(tr("Previous move (Left arrow)"));
    nav_next_->setToolTip(tr("Next move (Right arrow)"));
    nav_last_->setToolTip(tr("Back to the game (End)"));
    connect(nav_first_, &QPushButton::clicked, this, [this] { goTo(0); });
    connect(nav_prev_, &QPushButton::clicked, this, [this] { goTo(shownIndex() - 1); });
    connect(nav_next_, &QPushButton::clicked, this, [this] { goTo(shownIndex() + 1); });
    connect(nav_last_, &QPushButton::clicked, this, [this] { goTo(static_cast<int>(game_.game().positions().size()) - 1); });
    return nav;
}

// ============================================================================
// What the tab says
// ============================================================================

void PlayPanel::setSummary(const QString& html) { game_summary_->setText(html); }
void PlayPanel::setOpponentInfo(const QString& text) { opponent_info_->setText(text); }
void PlayPanel::setCoach(const QString& html) { coach_->setText(html); }

void PlayPanel::showFeedback(std::size_t ply) {
    if (!coach_on_->isChecked()) return;
    const PlyNote& note = game_.notes()[ply];
    if (!note.feedback) return;
    const Feedback& fb = *note.feedback;
    QString html = ui::gradeTag(fb.grade, qs(note.san) + ": ");
    if (!fb.note.empty()) html += "<br>" + qs(fb.note);
    if (note.san != note.best_san) {
        html += tr("<br>Best was <b>%1</b>.").arg(qs(note.best_san));
        if (fb.grade == Grade::Mistake || fb.grade == Grade::Blunder)
            html += tr(" <span style='color:gray'>Tip: press <b>Take back</b> and look for it.</span>");
    }
    const auto positions = game_.game().positions();
    if (const SearchResult* after = game_.analysis(positions[ply + 1].fen()); after && after->score())
        html += "<br>" + ui::gray(tr("Position: %1.").arg(qs(describe_position(*after->score()))));
    setCoach(html);
}

QString PlayPanel::status(const QString& opponent) const {
    if (!showingLive()) {
        const int last = static_cast<int>(game_.game().positions().size()) - 1;
        return tr("Reviewing move %1 of %2. Press End to go back to the game.").arg(shownIndex()).arg(last);
    }
    switch (game_.state()) {
        case GameState::Idle:
            if (!game_.last_error().empty()) return tr("Engine problem: %1. Press Resume to try again.").arg(qs(game_.last_error()));
            if (game_.paused()) return tr("Paused. Press Resume (P) to continue.");
            return tr("Press New game to start.");
        case GameState::PlayerToMove: {
            const Color stm = game_.game().position().side_to_move();
            const bool both = !game_.engine_plays(Color::White) && !game_.engine_plays(Color::Black);
            const QString who = both ? tr("%1 to move (you play both sides).").arg(colorName(stm)) : tr("Your move.");
            return game_.game().position().in_check() ? tr("Check! %1").arg(who) : who;
        }
        case GameState::EngineThinking:
            return tr("%1 is thinking…").arg(opponent);
        case GameState::CoachAnalysing: return tr("The coach is looking at the position…");
        case GameState::GameOver: {
            const QString text = endMessage(game_.end(), game_.me(), opponent);
            return game_.reviewing() ? tr("Saved game: %1 Replay it with the arrows.").arg(text) : text;
        }
    }
    return {};
}

void PlayPanel::refreshControls(bool play) {
    const bool live = game_.started() && game_.state() != GameState::GameOver;
    take_back_->setEnabled(play && game_.can_undo());
    redo_->setEnabled(play && game_.can_redo() && game_.state() != GameState::GameOver);
    hint_->setEnabled(play && game_.my_turn() && showingLive());
    switch_->setEnabled(play && live && !game_.reviewing());
    for (auto [box, side] : {std::pair{engine_white_, Color::White}, std::pair{engine_black_, Color::Black}}) {
        const QSignalBlocker block(box);  // showing the state is not a click
        box->setChecked(game_.engine_plays(side));
        box->setEnabled(play && live && !game_.reviewing());
    }
    draw_->setEnabled(play && game_.my_turn());
    resign_->setEnabled(play && live);
    pause_->setEnabled(play && live);
    pause_->setText(game_.paused() ? tr("Resume") : tr("Pause"));
    if (online_)  // hidden, and off for the Game menu and the shortcuts too
        for (QWidget* w : std::initializer_list<QWidget*>{take_back_, redo_, hint_, pause_, draw_, switch_, engine_white_, engine_black_}) w->setEnabled(false);
    const int idx = shownIndex();
    const int last = static_cast<int>(game_.game().positions().size()) - 1;
    nav_first_->setEnabled(idx > 0);
    nav_prev_->setEnabled(idx > 0);
    nav_next_->setEnabled(idx < last);
    nav_last_->setEnabled(idx < last);
}

void PlayPanel::toggleEnginePlays(Color side) {
    QCheckBox* box = side == Color::White ? engine_white_ : engine_black_;
    if (box->isEnabled()) box->toggle();
}

bool PlayPanel::canTakeBack() const { return take_back_->isEnabled(); }
bool PlayPanel::canRedo() const { return redo_->isEnabled(); }
bool PlayPanel::canHint() const { return hint_->isEnabled(); }
bool PlayPanel::canOfferDraw() const { return draw_->isEnabled(); }
bool PlayPanel::canResign() const { return resign_->isEnabled(); }
bool PlayPanel::canPause() const { return pause_->isEnabled(); }

// ============================================================================
// The move list, and which position is on the board
// ============================================================================

void PlayPanel::startMoveList(int first_move_number, bool black_starts) {
    view_ = -1;
    move_model_->setStart(first_move_number, black_starts);
}

void PlayPanel::followGame() {
    const int plies = static_cast<int>(game_.game().moves().size());
    move_model_->setNotes(game_.notes());
    move_model_->setCurrentPly(plies - 1);
    if (plies > 0) moves_->scrollTo(move_model_->index(plies - 1));
    view_ = -1;
}

void PlayPanel::updateNotes(const std::vector<PlyNote>& review) {
    move_model_->setNotes(review.empty() ? game_.notes() : review);
    move_model_->setShowGrades(!review.empty() || coach_on_->isChecked());
}

const Position& PlayPanel::shownPosition() const {
    const auto positions = game_.game().positions();
    if (view_ < 0 || view_ >= static_cast<int>(positions.size())) return positions.back();
    return positions[static_cast<std::size_t>(view_)];
}

int PlayPanel::shownIndex() const {
    return view_ < 0 ? static_cast<int>(game_.game().positions().size()) - 1 : view_;
}

void PlayPanel::goTo(int index) {
    const int last = static_cast<int>(game_.game().positions().size()) - 1;
    index = std::clamp(index, 0, last);
    const int before = shownIndex();
    view_ = index == last ? -1 : index;
    emit shownPositionChanged(index == before + 1);
    move_model_->setCurrentPly(index - 1);
    if (index > 0) moves_->scrollTo(move_model_->index(index - 1));
    game_.request_analysis(shownPosition().fen(), 400ms);
}
