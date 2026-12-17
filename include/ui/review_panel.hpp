/**
 * @file review_panel.hpp
 * @brief The Game review box on the Play tab: after a game, every move of
 *        both sides graded, an accuracy per side and the key moments, with
 *        the line that punishes a mistake and a chance to play it again.
 *
 *   Game review          appears when a game is over; analyses every position
 *   the summary          accuracy per side, grade counts and key moments; a
 *                        count lists its moves (links), a link goes to one
 *   the move shown       its grade, the best move (green arrow), the move
 *                        played if it was bad (red arrow)
 *   Show what happens    plays the engine's line after the move on the board
 *   Retry                the position before the move: play from there
 *   a move on the board  plays from the position shown: the coach grades
 *                        each of your moves and the engine answers, so you
 *                        see how the game could have gone (Try again, Show
 *                        best, Back)
 *   Retry my mistakes    Retry, mistake after mistake, for your side(s)
 *
 * The analyses are the GameController's (cached by position, so the ones
 * made during the game are reused). The move list stays the way to step
 * through the game: the window tells this box which position it shows
 * (showPly) and asks it what the board should show (boardPosition, arrows).
 */
#pragma once

#include <QGroupBox>

#include <optional>
#include <utility>
#include <string>
#include <vector>

#include "app/game_controller.hpp"
#include "app/game_review.hpp"
#include "ui/board_widget.hpp"

class QLabel;
class QPushButton;
class QTimer;

/**
 * @brief The Game review box.
 * @note UI thread only.
 */
class ReviewPanel final : public QGroupBox {
    Q_OBJECT
public:
    /**
     * @brief Builds the box, hidden until a game is over.
     * @param game The controller whose game it reviews and whose coach analyses; must outlive this.
     * @param parent The Qt parent.
     */
    explicit ReviewPanel(chess::GameController& game, QWidget* parent = nullptr);

    /** @brief Shows the box when a game is over, hides it otherwise; forgets a review of another game. */
    void refresh();
    /** @brief The move list shows position `index` (0 = the start): explain the move that led to it. */
    void showPly(int index);
    /** @brief An analysis from the coach is in: grade what it completes (the game's moves, your move in a retry). */
    void analysisReady();
    /** @brief Game review: analyses every position of the finished game and grades every move. */
    void start();
    /** @brief Whether a review has been started for this game. */
    bool active() const { return started_; }
    /** @brief Whether the review still waits for analyses. */
    bool analysing() const;
    /**
     * @brief The moves with their review grades, for the move list.
     * @return The game's notes with every reviewed move graded; empty without a review.
     */
    std::vector<chess::PlyNote> notes() const;

    // --- What the board shows
    /** @brief A position of its own on the board (a line being shown, a retry), or nullopt for the game's. */
    std::optional<chess::Position> boardPosition() const;
    /** @brief The last move to highlight with boardPosition(). */
    std::optional<chess::Move> boardLastMove() const;
    /** @brief Who may move on the board: the side to move while browsing or on its turn in a retry, else nobody. */
    std::optional<chess::Color> movableColor() const;
    /** @brief The arrows: the best move (green) and a bad move played (red), or the best move after Show best. */
    std::vector<BoardWidget::Arrow> arrows() const;
    /**
     * @brief A move made on the board.
     * @param m The move.
     * @return True if this box took it (a review is on: it starts or goes on with a retry), false otherwise.
     */
    bool tryMove(const chess::Move& m);

signals:
    /** @brief The board should be redrawn (a line moved on, a retry started or ended). */
    void boardChanged();
    /** @brief Go to position `index` of the game (a key moment was clicked). */
    void goToRequested(int index);
    /** @brief More moves are graded: refresh the move list. */
    void notesChanged();

private:
    enum class Mode { Browse, Line, Retry };

    void stop();
    void regrade();                       // grades every move whose two analyses are in
    void showSummary();
    void showMove();                      // the text and buttons for the move shown, in the current mode
    void showRetry();                     // showMove() in a retry: your line, the grade of your last move, whose turn
    void startLine();
    void stepLine();
    void startRetry(std::size_t ply);
    void retryMistakes();
    void gradeTry();                      // grades your last move once both analyses are in
    void playReply();                     // the engine's answer to your graded move
    chess::Position triedPosition() const;  // the retry's position: before the move, plus the moves tried
    bool yourTurn() const;                // in a retry: you may move (not waiting for a grade or a reply)
    void nextMistake();
    std::vector<std::size_t> myMistakes() const;  // the plies worth retrying, for the side(s) you played
    std::optional<std::size_t> shownPly() const;  // the move that led to the position shown
    std::string gameKey() const;                  // which game the review is of

    chess::GameController& game_;
    QPushButton* start_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* move_ = nullptr;
    QPushButton* line_ = nullptr;
    QPushButton* retry_ = nullptr;
    QPushButton* again_ = nullptr;
    QPushButton* show_best_ = nullptr;
    QPushButton* next_ = nullptr;
    QPushButton* back_ = nullptr;
    QPushButton* mistakes_ = nullptr;
    QTimer* line_timer_ = nullptr;
    QTimer* reply_timer_ = nullptr;  // a pause before the engine answers, so you see your grade first

    bool started_ = false;
    std::string key_;                                  // gameKey() when the review started
    std::vector<std::optional<chess::MoveReview>> reviews_;  // one per move of the game
    int shown_ = 0;                                    // the position the move list shows
    std::optional<std::pair<chess::Color, chess::Grade>> listed_;  // the count clicked: its moves are listed
    Mode mode_ = Mode::Browse;

    // Show what happens: the positions along the engine's line, and how far it has got.
    std::vector<chess::Position> line_positions_;
    std::vector<chess::Move> line_moves_;
    std::size_t line_at_ = 0;

    // Retry: the position it starts from (index into the game's positions), the
    // moves played since (yours and the engine's in turn), the grade of your
    // last one, and the mistakes still to go.
    std::size_t retry_ply_ = 0;
    std::vector<chess::Move> tried_;
    std::optional<chess::MoveReview> tried_review_;
    bool show_best_arrow_ = false;
    std::vector<std::size_t> mistakes_left_;
};
