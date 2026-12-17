/**
 * @file move_ranking.hpp
 * @brief The move ranking at the bottom of the Play tab: every legal move of
 *        the position on the board, best to worst, with the coach's grades.
 *
 * "Rank all moves" asks the analyst engine (MultiPV) about every legal move.
 * Hint (H) uses it too, with good_only: just the strong moves, which the
 * board then draws as arrows (arrowsFor()).
 *
 * It makes three widgets (the button, a line of text, the list) that the
 * Play tab lays out with its own; it is not a widget itself, so they sit in
 * the tab's layout exactly like its other rows.
 *
 * The window owns the board, so it passes the position in and the ranking
 * answers with signals: hovering a row asks for that move's squares to be
 * highlighted, and a good-moves search hands its summary to the coach.
 */
#pragma once

#include <QObject>

#include <string>
#include <vector>

#include "app/executor.hpp"
#include "core/position.hpp"
#include "engine/engine.hpp"
#include "ui/board_widget.hpp"

class QLabel;
class QPushButton;
class QTreeWidget;

/**
 * @brief Ranks a position's moves with the analyst engine and shows them in a list.
 * @note UI thread only. Engine answers come back through the executor, and an
 *       answer for a position no longer being ranked is dropped.
 */
class MoveRanking final : public QObject {
    Q_OBJECT
public:
    /**
     * @brief Creates the ranking and its widgets (without a parent until the Play tab lays them out).
     * @param analyst The engine that ranks (MultiPV); not owned, must outlive this.
     * @param executor Carries the engine's answers to the UI thread; not owned.
     * @param parent The Qt parent.
     */
    MoveRanking(chess::IEngine& analyst, chess::Executor& executor, QObject* parent = nullptr);

    /** @brief The "Rank all moves" button, for the Play tab's layout. */
    QPushButton* button() const { return button_; }
    /** @brief The line of text above the list (progress, how to read it, errors). */
    QLabel* info() const { return info_; }
    /** @brief The ranked list itself. */
    QTreeWidget* list() const { return list_; }

    /**
     * @brief Clears the list and asks the analyst to rank the moves of `pos`.
     * @param pos The position whose moves are ranked.
     * @param good_only Only the strong moves (at most 8 searched), shown as
     *        arrows and summarised with goodMovesFound(); otherwise all moves.
     * @param analyst_name Who does it, in the messages ("Stockfish").
     */
    void rank(const chess::Position& pos, bool good_only, const QString& analyst_name);
    /** @brief Empties the list and the arrows; an answer still on its way is then ignored. */
    void clear();
    /** @brief The FEN of the position being ranked ("" if none). */
    const std::string& fen() const { return fen_; }
    /**
     * @brief The good moves' arrows, if `fen` is the position they were found for.
     * @param fen The position on the board.
     * @return The arrows, best last; empty for any other position or after a full ranking.
     */
    std::vector<BoardWidget::Arrow> arrowsFor(const std::string& fen) const;

signals:
    /** @brief The "Rank all moves" button was clicked; the window answers with rank(). */
    void rankRequested();
    /**
     * @brief The mouse moved over a row, or left the list.
     * @param squares The hovered move's from and to squares; empty when the mouse left the list.
     */
    void hoverHints(const std::vector<chess::Square>& squares);
    /**
     * @brief A good-moves ranking finished.
     * @param coach_html The strong moves with their grades and a legend, as rich text for the Coach box.
     */
    void goodMovesFound(const QString& coach_html);

protected:
    /** @brief Emits hoverHints({}) when the mouse leaves the list; never consumes the event. */
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /**
     * @brief Fills the list from the analyst's answer.
     * @param pos The position ranked.
     * @param result The MultiPV search result.
     * @param good_only Whether to keep only the good moves and make their arrows.
     */
    void showRanking(const chess::Position& pos, const chess::SearchResult& result, bool good_only);
    /**
     * @brief Adds a good move's arrow; the best and brilliant ones go last, so they are drawn on top.
     * @param m The move.
     * @param grade Its grade (brilliant moves are teal).
     * @param best Whether it is the best move (green; the others are blue).
     */
    void addGoodMoveArrow(const chess::Move& m, chess::Grade grade, bool best);

    chess::IEngine& analyst_;
    chess::Executor& executor_;
    std::string fen_;                         // the position being ranked
    std::vector<chess::Move> moves_;          // the moves in the list, row by row
    std::vector<BoardWidget::Arrow> arrows_;  // the good moves, drawn while arrows_fen_ is on the board
    std::string arrows_fen_;

    QPushButton* button_ = nullptr;
    QLabel* info_ = nullptr;
    QTreeWidget* list_ = nullptr;
};
