/**
 * @file vision_render_tests.cpp
 * @brief The screenshot reader on pictures drawn by the training renderer
 *        (Qt): the board finder on window screenshots, the shipped
 *        classifier on held-out piece sets, and picture to FEN in both
 *        orientations with the app's own pieces.
 *
 * The held-out sets come from scripts/fetch-piece-sets.sh (they are never
 * committed); without them that test skips itself.
 */
#include <gtest/gtest.h>

#include <QGuiApplication>

#include <cstdlib>
#include <filesystem>
#include <memory>

#include "core/position.hpp"
#include "vision/board_finder.hpp"
#include "vision/recognize.hpp"
#include "vision/render.hpp"

namespace {

using namespace chess;
using namespace chess::vision;
using nnue::train::Rng;

std::filesystem::path piece_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home ? home : ".") / ".cache" / "chess-vision" / "pieces";
}

// The placement field of a FEN, rank 8 first.
std::string placement(const std::array<Piece, 64>& pieces) {
    std::string out;
    for (int rank = 7; rank >= 0; --rank) {
        int empty = 0;
        for (int file = 0; file < 8; ++file) {
            const Piece p = pieces[static_cast<std::size_t>(make_square(file, rank))];
            if (p.empty()) {
                ++empty;
                continue;
            }
            if (empty) out += std::to_string(empty), empty = 0;
            out += to_char(p);
        }
        if (empty) out += std::to_string(empty);
        if (rank) out += '/';
    }
    return out;
}

class VisionRender : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        static int argc = 1;
        static char name[] = "vision_render_tests";
        static char* argv[] = {name, nullptr};
        qputenv("QT_QPA_PLATFORM", "offscreen");
        // Never destroyed: tearing Qt down during static destruction crashes.
        if (!QGuiApplication::instance()) new QGuiApplication(argc, argv);
        const auto path = find_weights("/nonexistent");
        ASSERT_TRUE(path);
        net_ = std::make_unique<SquareNet>(SquareNet::load_file(*path).value());
    }

    static inline std::unique_ptr<SquareNet> net_;
};

TEST_F(VisionRender, FindsTheBoardInRenderedScreenshots) {
    const BoardRenderer renderer(piece_dir(), {std::string(FontSet), "cburnett", "merida"});
    Rng rng(11);
    for (int i = 0; i < 60; ++i) {
        const Picture pic = renderer.render(random_position(rng, i % 2 == 0), i % 3 != 0, static_cast<std::size_t>(i) % renderer.sets().size(),
                                            i % 4 != 0, rng);
        const auto board = find_board(pic.image);
        ASSERT_TRUE(board) << "picture " << i << ": " << board.error();
        const double tolerance = 0.03 * pic.board.width / 8;
        EXPECT_NEAR(board->x, pic.board.x, tolerance) << "picture " << i;
        EXPECT_NEAR(board->y, pic.board.y, tolerance) << "picture " << i;
        EXPECT_NEAR(board->width, pic.board.width, tolerance) << "picture " << i;
    }
}

TEST_F(VisionRender, ClassifiesHeldOutPieceSets) {
    const BoardRenderer renderer(piece_dir(), {"staunty", "tatiana"});
    if (renderer.sets().size() < 2) GTEST_SKIP() << "no piece sets in " << piece_dir() << ": run scripts/fetch-piece-sets.sh";
    Rng rng(12);
    int right = 0, total = 0;
    for (int i = 0; i < 80; ++i) {
        const auto pieces = random_position(rng, false);
        const bool white_at_bottom = i % 2 == 0;
        const Picture pic = renderer.render(pieces, white_at_bottom, static_cast<std::size_t>(i) % 2, false, rng);
        for (int row = 0; row < 8; ++row)
            for (int col = 0; col < 8; ++col) {
                const Square sq = white_at_bottom ? make_square(col, 7 - row) : make_square(7 - col, row);
                right += class_piece(net_->classify(square_input(pic.image, pic.board, col, row))) == pieces[static_cast<std::size_t>(sq)];
                ++total;
            }
    }
    EXPECT_GE(100.0 * right / total, 99.0) << right << " of " << total << " squares right";
}

TEST_F(VisionRender, ReadsTheAppsOwnBoardInBothOrientations) {
    const BoardRenderer renderer(piece_dir(), {std::string(FontSet)});
    const char* const fens[] = {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
                                "r1bqk2r/pppp1ppp/2n2n2/2b1p3/2B1P3/3P1N2/PPP2PPP/RNBQK2R w KQkq - 1 5",
                                "6k1/5ppp/8/3Q4/8/2N5/5PPP/6K1 b - - 0 40"};
    Rng rng(13);
    for (const char* fen : fens)
        for (const bool white_at_bottom : {true, false}) {
            const Position pos = Position::from_fen(fen).value();
            std::array<Piece, 64> pieces{};
            for (Square sq = 0; sq < 64; ++sq) pieces[static_cast<std::size_t>(sq)] = pos.at(sq);
            const Picture pic = renderer.render(pieces, white_at_bottom, 0, true, rng);
            const auto seen = recognize(pic.image, *net_);
            ASSERT_TRUE(seen) << seen.error();
            EXPECT_EQ(seen->white_at_bottom, white_at_bottom) << fen;
            EXPECT_EQ(placement(seen->pieces), placement(pieces)) << (white_at_bottom ? "White" : "Black") << " at the bottom";
        }
}

}  // namespace
