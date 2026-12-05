#pragma once
// The chessboard: draws a position and lets the user move pieces by clicking
// or dragging. It knows the rules (through chess::Position) so it only ever
// emits legal moves; promotion asks which piece with a small menu.
//
// In edit mode it doesn't move pieces: it reports clicked squares instead,
// and the position editor decides what to do.
//
// Track 13: crazyhouse drops (setDropPiece, or a piece dragged in from a
// PlayerBar), Chess960 castling by clicking the rook or the king's target
// square, and the King of the Hill centre drawn on the board.

#include <QWidget>

#include <array>
#include <optional>
#include <vector>

#include "core/position.hpp"
#include "ui/style.hpp"

class QVariantAnimation;

class BoardWidget : public QWidget {
    Q_OBJECT
public:
    explicit BoardWidget(QWidget* parent = nullptr);

    // Shows a real position; moves are checked against its rules.
    void setPosition(const chess::Position& pos);
    // Shows any arrangement of pieces (the editor's board may be illegal).
    void setPieces(const std::array<chess::Piece, 64>& pieces);

    void setFlipped(bool flipped);
    bool flipped() const { return flipped_; }
    void setLastMove(std::optional<chess::Move> m);
    void setHints(std::vector<chess::Square> squares);  // highlighted squares (hints, hover)
    // Which color the user may move right now (nullopt: nobody).
    void setMovableColor(std::optional<chess::Color> c);
    void setEditMode(bool on);
    void setTheme(const ui::BoardTheme& theme);
    // Slides the piece now on m.to from m.from (call after setPosition). Short and skippable.
    void animateMove(const chess::Move& m);
    // Crazyhouse: the pocket piece to drop with the next click (None: none).
    void setDropPiece(chess::PieceType t);
    chess::PieceType dropPiece() const { return drop_piece_; }

    QSize sizeHint() const override { return {560, 560}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override { return w; }

signals:
    void moveChosen(chess::Move move);
    void squareClicked(chess::Square square, Qt::MouseButton button);
    void dropPieceChanged(chess::PieceType type);  // None once it is dropped or put back

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragMoveEvent(QDragMoveEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    QRectF boardRect() const;
    QRectF squareRect(chess::Square s) const;
    std::optional<chess::Square> squareAt(QPointF p) const;
    void drawPiece(QPainter& p, chess::Piece piece, const QRectF& r) const;
    bool canPick(chess::Square s) const;
    void select(std::optional<chess::Square> s);
    void tryMove(chess::Square from, chess::Square to, QPoint globalPos);
    bool canDrop() const;  // the user may drop a pocket piece now

    ui::BoardTheme theme_ = ui::boardTheme("Brown");
    QVariantAnimation* animation_ = nullptr;
    std::optional<chess::Move> animated_;  // the move being animated
    qreal anim_t_ = 1.0;                   // 0: piece on `from`, 1: on `to`
    std::array<chess::Piece, 64> pieces_{};
    std::optional<chess::Position> position_;
    std::vector<chess::Move> legal_;
    bool flipped_ = false;
    bool edit_mode_ = false;
    std::optional<chess::Color> movable_;
    std::optional<chess::Move> last_move_;
    std::vector<chess::Square> hints_;
    std::optional<chess::Square> selected_;
    std::optional<chess::Square> drag_from_;
    QPointF drag_pos_;
    bool dragging_ = false;
    chess::PieceType drop_piece_ = chess::PieceType::None;
    std::vector<chess::Square> drop_targets_;
};
