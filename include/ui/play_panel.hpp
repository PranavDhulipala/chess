/**
 * @file play_panel.hpp
 * @brief The Play tab: game buttons, who plays each side, the Plan and
 *        Coach boxes, the move list and the move ranking.
 *
 * Top to bottom:
 *
 *   what the current game is, and New game…
 *   Rematch, Take back, Redo, Hint / Flip board, Pause, Offer draw, Resign / Switch sides
 *   Engine plays: [White] [Black]   (untick both to play both sides yourself)
 *   the Game review box             (ReviewPanel; once a game is over)
 *   the Plan box                    (PlanPanel)
 *   the Coach box: "Grade my moves" and what the coach says
 *   the move list, and |◀ ◀ ▶ ▶| to step through the game
 *   the move ranking                (MoveRanking)
 *
 * It also remembers which position of the game is on the board: the live
 * one, or an earlier one while you step back through the moves (goTo()).
 *
 * The window makes the Plan box and the ranking (they need engines) and this
 * tab only lays them out. Take back, Redo and Offer draw go straight to the
 * GameController; the buttons that need the window (new game, hint, flip,
 * ...) emit signals.
 */
#pragma once

#include <QWidget>

#include <cstddef>
#include <vector>

#include "app/game_controller.hpp"

class QCheckBox;
class QLabel;
class QListView;
class QPushButton;
class MoveListModel;
class MoveRanking;

/**
 * @brief The Play tab's widgets, and which position of the game is shown.
 * @note UI thread only.
 */
class PlayPanel final : public QWidget {
    Q_OBJECT
public:
    /**
     * @brief Builds the tab.
     * @param game The controller the buttons act on; must outlive this.
     * @param grade_moves The starting state of "Grade my moves".
     * @param plan_box The Plan box (a PlanPanel), laid out in the tab.
     * @param review_box The Game review box (a ReviewPanel), laid out above it.
     * @param ranking The move ranking, whose widgets are laid out at the bottom.
     * @param parent The Qt parent.
     */
    PlayPanel(chess::GameController& game, bool grade_moves, QWidget* plan_box, QWidget* review_box, MoveRanking& ranking,
              QWidget* parent = nullptr);

    // --- what the tab says
    /** @brief Says what the current game is (rich text). */
    void setSummary(const QString& html);
    /** @brief The line about the opponent engine (evaluation, threads). */
    void setOpponentInfo(const QString& text);
    /** @brief Shows `html` in the Coach box. */
    void setCoach(const QString& html);
    /**
     * @brief The status line under the board: whose move, the result, a review in progress, ...
     * @param opponent The opponent's name, for "Stockfish is thinking…".
     * @return Plain text.
     */
    QString status(const QString& opponent) const;
    /**
     * @brief Shows the coach's grade of a move in the Coach box, if "Grade my
     *        moves" is on and the grade has arrived.
     * @param ply The move's index in the game's notes.
     */
    void showFeedback(std::size_t ply);
    /** @brief Enables the buttons for the game's state; `play` is false while the Play tab isn't open. */
    void refreshControls(bool play);
    /**
     * @brief Online against a person: hides and disables everything that
     *        helps one side (coach, hints, plans, ranking, take back, pause, draw, engine sides).
     * @param online On or off.
     */
    void setOnline(bool online);
    /** @brief Toggles the Engine plays box of `side` (the W and B keys), if it is enabled. */
    void toggleEnginePlays(chess::Color side);

    // What the buttons allow right now: the Game menu mirrors it.
    /** @brief Whether Take back is enabled. */
    bool canTakeBack() const;
    /** @brief Whether Redo is enabled. */
    bool canRedo() const;
    /** @brief Whether Hint is enabled. */
    bool canHint() const;
    /** @brief Whether Offer draw is enabled. */
    bool canOfferDraw() const;
    /** @brief Whether Resign is enabled. */
    bool canResign() const;
    /** @brief Whether Pause / Resume is enabled. */
    bool canPause() const;

    // --- the move list, and which position is on the board
    /**
     * @brief Clears the move list for a new game and shows the live position.
     * @param first_move_number The number of the game's first move.
     * @param black_starts Whether Black makes the first move (a game from a FEN).
     */
    void startMoveList(int first_move_number, bool black_starts);
    /** @brief A move was played or taken back: updates the list and shows the live position. */
    void followGame();
    /**
     * @brief The coach's grades changed: updates the list.
     * @param review A game review's notes (every move graded, shown even with
     *        "Grade my moves" off); empty for the coach's own.
     */
    void updateNotes(const std::vector<chess::PlyNote>& review = {});
    /**
     * @brief Shows another position of the game, emitting shownPositionChanged().
     * @param position_index An index into game().positions(), clamped; the last one means "live".
     */
    void goTo(int position_index);
    /** @brief The index in game().positions() of the position shown. */
    int shownIndex() const;
    /** @brief The position shown; valid until the game changes. */
    const chess::Position& shownPosition() const;
    /** @brief Whether the live position is shown (moves can be made). */
    bool showingLive() const { return view_ < 0; }

signals:
    /** @brief New game… was clicked. */
    void newGameDialogRequested();
    /** @brief Rematch was clicked: a new game with the same options. */
    void rematchRequested();
    /** @brief Hint was clicked. */
    void hintRequested();
    /** @brief Flip board was clicked. */
    void flipRequested();
    /** @brief Pause or Resume was clicked. */
    void pauseRequested();
    /** @brief Resign was clicked (the window asks for confirmation). */
    void resignRequested();
    /** @brief Switch sides was clicked. */
    void switchSidesRequested();
    /** @brief The user ticked or unticked an Engine plays box: `side` is now played by the engine if `engine` is true. */
    void enginePlaysChanged(chess::Color side, bool engine);
    /** @brief "Grade my moves" was turned on or off. */
    void gradeMovesChanged(bool on);
    /** @brief goTo() changed the shown position; `stepped_forward` is true for one step forward, so the board can animate it. */
    void shownPositionChanged(bool stepped_forward);

private:
    /** @brief The game buttons' rows. */
    QLayout* buildGameButtons();
    /** @brief The Engine plays: [White] [Black] row. */
    QLayout* buildSides();
    /** @brief The Coach box, with "Grade my moves" ticked if `grade_moves`. */
    QWidget* buildCoachBox(bool grade_moves);
    /** @brief The |◀ ◀ ▶ ▶| row under the move list. */
    QLayout* buildNavigation();

    chess::GameController& game_;
    int view_ = -1;  // -1: the live position; otherwise the index of the position being reviewed

    QLabel* game_summary_ = nullptr;
    QLabel* opponent_info_ = nullptr;
    QPushButton* take_back_ = nullptr;
    QPushButton* redo_ = nullptr;
    QPushButton* hint_ = nullptr;
    QPushButton* pause_ = nullptr;
    QPushButton* draw_ = nullptr;
    QPushButton* resign_ = nullptr;
    QPushButton* switch_ = nullptr;
    QCheckBox* engine_white_ = nullptr;  // who plays each side: tick = the engine, untick = you
    QCheckBox* engine_black_ = nullptr;
    QCheckBox* coach_on_ = nullptr;
    std::vector<QWidget*> offline_only_;  // hidden in an online game
    bool online_ = false;
    QLabel* coach_ = nullptr;
    MoveListModel* move_model_ = nullptr;
    QListView* moves_ = nullptr;
    QPushButton* nav_first_ = nullptr;
    QPushButton* nav_prev_ = nullptr;
    QPushButton* nav_next_ = nullptr;
    QPushButton* nav_last_ = nullptr;
};
