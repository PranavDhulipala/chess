/**
 * @file eval_bar.hpp
 * @brief The evaluation bar beside the board: the white part grows with
 *        White's win chance.
 */
#pragma once

#include <QWidget>

#include <optional>

#include "core/types.hpp"
#include "engine/uci.hpp"

/**
 * @brief A thin vertical bar showing who is winning, with the score printed
 *        at the winning side's end.
 */
class EvalBar : public QWidget {
    Q_OBJECT
public:
    /** @brief Creates a bar at an even score. */
    explicit EvalBar(QWidget* parent = nullptr);
    /**
     * @brief Shows a score.
     * @param white_view The score from White's point of view (not the side
     *        to move's), or nullopt while it is unknown: the bar sits at even.
     */
    void setScore(std::optional<chess::Score> white_view);
    /** @brief Fills the bar for the winner of a checkmate; `loser` is the side that was mated. */
    void setMated(chess::Color loser);
    /** @brief Puts White's end at the top when `flipped` is true, matching a flipped board. */
    void setFlipped(bool flipped);
    /** @brief The preferred size: 28 by 400 pixels (the width is fixed). */
    QSize sizeHint() const override { return {28, 400}; }

protected:
    /** @brief Draws the bar and the score (pawns to one decimal, "M3" for mate, "#" once mated). */
    void paintEvent(QPaintEvent*) override;

private:
    std::optional<chess::Score> score_;
    std::optional<chess::Color> mated_;
    bool flipped_ = false;
};
