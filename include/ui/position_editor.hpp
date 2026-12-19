/**
 * @file position_editor.hpp
 * @brief The Position editor tab: set up any position, then play it.
 *
 *   - a palette of pieces (and Erase): pick one, click squares to place it;
 *     right-click a square to empty it
 *   - side to move and castling rights; Start position, Clear board, Flip board
 *   - a FEN box: shows the position's FEN, or loads one
 *   - says whether the position is legal; "Play from here" starts a game
 *   - Paste image (or Ctrl+V, or drop a picture): reads the position from a
 *     screenshot of a 2D board (src/vision); Flip pieces turns it around
 *
 * Presentation only: the editor's board may be illegal while you work, so it
 * keeps 64 pieces, not a chess::Position, and turns them into a FEN. The
 * board widget belongs to the window, which passes clicks in (onBoardSquare)
 * and shows pieces() while this tab is open.
 */
#pragma once

#include <QWidget>

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include "core/position.hpp"
#include "vision/square_net.hpp"

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QImage;
class QLabel;
class QLayout;
class QLineEdit;
class QPushButton;

/** @brief The editor tab: 64 squares of pieces plus side to move and castling, shown as a FEN. */
class PositionEditor final : public QWidget {
    Q_OBJECT
public:
    /** @brief Builds the tab with an empty board. */
    explicit PositionEditor(QWidget* parent = nullptr);

    /** @brief Starts editing from `pos`: its pieces, side to move and castling rights. */
    void load(const chess::Position& pos);
    /**
     * @brief A click on the window's board while this tab is open.
     * @param s The square clicked.
     * @param button The right button (or the eraser) empties the square;
     *        otherwise the chosen piece is placed, or removed if it is already
     *        there. Placing a king removes the other king of its colour.
     */
    void onBoardSquare(chess::Square s, Qt::MouseButton button);
    /** @brief The piece on each square, for the window's board. */
    const std::array<chess::Piece, 64>& pieces() const { return board_; }
    /**
     * @brief The position being edited, as a FEN.
     * @return The pieces, the side to move and those ticked castling rights
     *         whose king and rook are on their home squares; no en passant,
     *         move 1. It may describe an illegal position.
     */
    std::string fen() const;
    /**
     * @brief Reads the position from a screenshot of a 2D board and loads it,
     *        guessing the castling rights; White to move. Loads the square
     *        classifier's weights on first use.
     * @param image The picture; on failure the reason is shown under the buttons and the board is unchanged.
     */
    void pasteImage(const QImage& image);

signals:
    /** @brief The pieces, side to move or castling changed: the window redraws its board. */
    void boardChanged();
    /** @brief Flip board was clicked (the view turns; Flip pieces turns the position instead). */
    void flipRequested();
    /**
     * @brief "Play from here" was clicked with a legal position that has moves.
     * @param start The position.
     * @param me The side the user chose to play; nullopt for both sides.
     */
    void playRequested(const chess::Position& start, std::optional<chess::Color> me);

protected:
    /** @brief Accepts dragged pictures and files. */
    void dragEnterEvent(QDragEnterEvent* event) override;
    /** @brief A dropped picture or picture file goes to pasteImage(). */
    void dropEvent(QDropEvent* event) override;

private:
    /** @brief The palette: a row of white pieces, a row of black ones, and Erase. */
    QLayout* buildPalette();
    /** @brief Paste image, Flip pieces and the line saying what the last picture showed. */
    QLayout* buildImageRow();
    /** @brief Paste image / Ctrl+V: the clipboard's picture (in the browser, a picture file) to pasteImage(). */
    void pasteClipboard();
    /** @brief The "Load FEN" button: loads the FEN box's text, or says why it can't. */
    void loadFen();
    /** @brief Ticks the castling boxes to match `rights` (chess::CastlingRights bits). */
    void setCastling(std::uint8_t rights);
    /** @brief Updates the FEN box and the legality line, then emits boardChanged(). */
    void refresh();

    std::array<chess::Piece, 64> board_{};
    std::optional<chess::Piece> tool_;  // what a click places; nullopt: the eraser

    QButtonGroup* palette_ = nullptr;
    QComboBox* side_ = nullptr;
    std::array<QCheckBox*, 4> castling_{};  // White O-O, White O-O-O, Black O-O, Black O-O-O
    QLineEdit* fen_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* imageStatus_ = nullptr;
    std::optional<chess::vision::SquareNet> net_;  // loaded on the first picture
    QComboBox* me_ = nullptr;
    QPushButton* play_ = nullptr;
};
