/**
 * @file board_widget.hpp
 * @brief The chessboard widget: draws a position and lets the user move
 *        pieces by clicking or dragging.
 *
 * It knows the rules (through chess::Position), so it only ever emits legal
 * moves; a promotion asks for the piece with a small menu.
 *
 * In edit mode it doesn't move pieces: it reports clicked squares
 * instead, and the position editor decides what to do.
 */
#pragma once

#include <QColor>
#include <QWidget>

#include <array>
#include <optional>
#include <vector>

#include "core/position.hpp"
#include "ui/style.hpp"

class QVariantAnimation;

/**
 * @brief A square, resizable board that shows pieces, highlights and arrows
 *        and turns the user's clicks and drags into moves or square clicks.
 */
class BoardWidget : public QWidget {
    Q_OBJECT
public:
    /** @brief Creates an empty board showing no pieces. */
    explicit BoardWidget(QWidget* parent = nullptr);

    /**
     * @brief Shows a real position; moves made on the board are checked
     *        against its rules.
     * @param pos The position to show.
     * @note Passing the position already shown (same FEN) does nothing, so an
     *       animation or a selection in progress survives a refresh.
     */
    void setPosition(const chess::Position& pos);
    /**
     * @brief Shows any arrangement of pieces, legal or not (the editor's board).
     *        The board then has no legal moves to offer.
     * @param pieces The piece on each square, indexed by chess::Square.
     */
    void setPieces(const std::array<chess::Piece, 64>& pieces);

    /** @brief Draws the board with Black at the bottom when `flipped` is true. */
    void setFlipped(bool flipped);
    /** @brief Whether Black is at the bottom. */
    bool flipped() const { return flipped_; }
    /** @brief Highlights the from and to squares of `m`; nullopt highlights none. */
    void setLastMove(std::optional<chess::Move> m);
    /** @brief Highlights `squares` (hints, the hovered ranking row); empty for none. */
    void setHints(std::vector<chess::Square> squares);
    /** @brief An arrow drawn over the pieces, such as a suggested move or a plan's next step. */
    struct Arrow {
        chess::Square from = chess::NoSquare;
        chess::Square to = chess::NoSquare;
        QColor color;  // its alpha sets how strong it looks
        /** @brief Memberwise equality, so an unchanged list skips the repaint. */
        bool operator==(const Arrow&) const = default;
    };
    /**
     * @brief Replaces the arrows over the pieces.
     * @param arrows Drawn in order, so put the most important last (it ends up on top).
     */
    void setArrows(std::vector<Arrow> arrows);
    /**
     * @brief Sets which colour the user may move right now.
     * @param c The colour, or nullopt to let nobody move (the engine is thinking, the game is over).
     * @note Pieces can be picked up only while it is also that colour's turn in the shown position.
     */
    void setMovableColor(std::optional<chess::Color> c);
    /** @brief In edit mode clicks emit squareClicked() instead of moving pieces. */
    void setEditMode(bool on);
    /** @brief Sets the colours of the light and dark squares. */
    void setTheme(const ui::BoardTheme& theme);
    /**
     * @brief Slides the piece now on `m.to` in from `m.from` (a short animation).
     * @param m The move just played; call after setPosition() with the position after it.
     * @note A new position from setPosition() or setPieces() cuts the animation short.
     */
    void animateMove(const chess::Move& m);

    /** @brief The preferred size: 560 pixels square. */
    QSize sizeHint() const override { return {560, 560}; }

signals:
    /**
     * @brief The user made a legal move on the board (promotion piece already chosen).
     * @param move The move, legal in the position given to setPosition().
     */
    void moveChosen(chess::Move move);
    /**
     * @brief The user clicked a square in edit mode.
     * @param square The square clicked.
     * @param button The mouse button (the editor erases with the right button).
     */
    void squareClicked(chess::Square square, Qt::MouseButton button);

protected:
    /** @brief Draws squares, highlights, coordinates, pieces, move dots, arrows and the dragged piece. */
    void paintEvent(QPaintEvent*) override;
    /** @brief Selects a piece, completes a click-click move, or reports the square in edit mode. */
    void mousePressEvent(QMouseEvent*) override;
    /** @brief Turns a press into a drag once the mouse has moved a few pixels. */
    void mouseMoveEvent(QMouseEvent*) override;
    /** @brief Ends a drag: tries the move to the square under the cursor. */
    void mouseReleaseEvent(QMouseEvent*) override;

private:
    /** @brief The largest square that fits the widget, centred: where the board is drawn. */
    QRectF boardRect() const;
    /** @brief Where square `s` is drawn, taking the flip into account. */
    QRectF squareRect(chess::Square s) const;
    /** @brief The square under widget point `p`, or nullopt if `p` is off the board. */
    std::optional<chess::Square> squareAt(QPointF p) const;
    /** @brief Draws the glyph of `piece` into square rectangle `r`. */
    void drawPiece(QPainter& p, chess::Piece piece, const QRectF& r) const;
    /** @brief Whether the user may pick up the piece on `s`: the movable side's piece, on its turn. */
    bool canPick(chess::Square s) const;
    /** @brief Selects square `s`, or clears the selection with nullopt, and repaints. */
    void select(std::optional<chess::Square> s);
    /**
     * @brief The legal moves between two squares.
     * @param from The start square.
     * @param to The target square.
     * @return The moves; four for a promotion, none if there is no such move.
     */
    std::vector<chess::Move> movesBetween(chess::Square from, chess::Square to) const;
    /**
     * @brief Emits moveChosen() if `from`-`to` is legal, asking for the promotion piece if needed;
     *        otherwise selects `to` if the user may pick it up.
     * @param from The start square.
     * @param to The target square.
     * @param globalPos Where to open the promotion menu, in screen coordinates.
     */
    void tryMove(chess::Square from, chess::Square to, QPoint globalPos);

    ui::BoardTheme theme_ = ui::boardTheme("Brown");
    QVariantAnimation* animation_ = nullptr;
    std::optional<chess::Move> animated_;  // the move being animated
    qreal anim_t_ = 1.0;                   // 0: piece on `from`, 1: on `to`
    std::array<chess::Piece, 64> pieces_{};
    std::optional<chess::Position> position_;  // nullopt while showing setPieces()
    std::vector<chess::Move> legal_;
    bool flipped_ = false;
    bool edit_mode_ = false;
    std::optional<chess::Color> movable_;
    std::optional<chess::Move> last_move_;
    std::vector<chess::Square> hints_;
    std::vector<Arrow> arrows_;
    /** @brief Draws arrow `a` from the centre of its first square towards its second. */
    void drawArrow(QPainter& p, const Arrow& a) const;
    std::optional<chess::Square> selected_;
    std::optional<chess::Square> drag_from_;  // the square pressed; a drag only once dragging_ is set
    QPointF drag_pos_;
    bool dragging_ = false;
};
