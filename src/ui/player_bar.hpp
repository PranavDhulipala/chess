#pragma once
// A strip above or below the board for one side (track 13): the crazyhouse
// pocket (click a piece, then a square; or drag it onto the board), the
// three-check counter, and in King of the Hill a reminder of the goal.
// Hidden in standard chess. All rules come from chess::Position and
// app/board_input.hpp; the strip only draws them.

#include <QWidget>

#include <optional>
#include <vector>

#include "app/board_input.hpp"
#include "core/position.hpp"

class PlayerBar : public QWidget {
    Q_OBJECT
public:
    explicit PlayerBar(QWidget* parent = nullptr);

    // `interactive`: the pocket can be used now (the user's turn, the user's side).
    void setPosition(const chess::Position& pos, chess::Color side, bool interactive);
    // Shows which pocket piece is picked up (None: none).
    void setSelected(chess::PieceType t);
    QSize sizeHint() const override { return {400, 40}; }

    // The MIME type a dragged pocket piece carries (one byte: the PieceType).
    static const char* mimeType() { return "application/x-chesscpp-drop"; }

signals:
    void pocketPieceClicked(chess::PieceType type);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;

private:
    QRectF slotRect(std::size_t i) const;
    std::optional<std::size_t> slotAt(QPointF p) const;

    chess::Variant variant_ = chess::Variant::Standard;
    chess::Color side_ = chess::Color::White;
    bool interactive_ = false;
    std::vector<chess::PocketSlot> slots_;
    int checks_ = 0;
    chess::PieceType selected_ = chess::PieceType::None;
    std::optional<std::size_t> pressed_;
    QPointF press_pos_;
};
