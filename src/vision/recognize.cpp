/**
 * @file recognize.cpp
 * @brief The board finder and the square classifier put together.
 */
#include "vision/recognize.hpp"

#include <system_error>

#include "vision/board_finder.hpp"

namespace chess::vision {

std::expected<Recognition, std::string> recognize(const Image& image, const SquareNet& net) {
    const auto board = find_board(image);
    if (!board) return std::unexpected(board.error());
    Recognition out;
    out.board = *board;
    std::array<Piece, 64> seen{};  // picture order: row 0 at the top
    double white_low = 0;          // > 0: White's pieces sit lower in the picture
    for (int row = 0; row < 8; ++row)
        for (int col = 0; col < 8; ++col) {
            const Piece p = class_piece(net.classify(square_input(image, *board, col, row)));
            seen[static_cast<std::size_t>(row) * 8 + static_cast<std::size_t>(col)] = p;
            if (p.empty()) continue;
            ++out.piece_count;
            const double weight = p.type == PieceType::King ? 4 : 1;
            white_low += weight * (row - 3.5) * (p.color == Color::White ? 1 : -1);
        }
    out.white_at_bottom = white_low >= 0;
    for (int row = 0; row < 8; ++row)
        for (int col = 0; col < 8; ++col) {
            const Square s = out.white_at_bottom ? make_square(col, 7 - row) : make_square(7 - col, row);
            out.pieces[static_cast<std::size_t>(s)] = seen[static_cast<std::size_t>(row) * 8 + static_cast<std::size_t>(col)];
        }
    return out;
}

std::optional<std::filesystem::path> find_weights(const std::filesystem::path& app_dir) {
    const std::filesystem::path name{std::string(WeightsFileName)};
    std::vector<std::filesystem::path> candidates{app_dir / "vision" / name, app_dir.parent_path() / "share" / "chess" / "vision" / name};
#ifdef CHESS_VISION_DIR
    candidates.push_back(std::filesystem::path(CHESS_VISION_DIR) / name);
#endif
    for (const auto& p : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec)) return p;
    }
    return std::nullopt;
}

}  // namespace chess::vision
