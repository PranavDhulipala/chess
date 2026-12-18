/**
 * @file vision_tests.cpp
 * @brief The screenshot reader without Qt: the board finder on screenshots
 *        drawn here pixel by pixel (margins, panels, highlights, pieces,
 *        coordinates), pictures without a board, the square input and the
 *        weights file.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "vision/board_finder.hpp"
#include "vision/recognize.hpp"
#include "vision/square_net.hpp"

namespace {

using namespace chess;
using namespace chess::vision;

using Rgb = std::array<std::uint8_t, 3>;

// Paints a rectangle with fractional edges: edge pixels get the covered share of the colour.
void fill(Image& image, double x, double y, double w, double h, Rgb c, double alpha = 1) {
    for (int py = std::max(0, static_cast<int>(y)); py < std::min(image.height, static_cast<int>(std::ceil(y + h))); ++py)
        for (int px = std::max(0, static_cast<int>(x)); px < std::min(image.width, static_cast<int>(std::ceil(x + w))); ++px) {
            const double cover_x = std::min<double>(px + 1, x + w) - std::max<double>(px, x);
            const double cover_y = std::min<double>(py + 1, y + h) - std::max<double>(py, y);
            const double a = alpha * std::clamp(cover_x, 0.0, 1.0) * std::clamp(cover_y, 0.0, 1.0);
            std::uint8_t* p = image.at(px, py);
            for (std::size_t k = 0; k < 3; ++k) p[k] = static_cast<std::uint8_t>(std::lround(p[k] * (1 - a) + c[k] * a));
        }
}

void disc(Image& image, double cx, double cy, double r, Rgb c) {
    for (int y = std::max(0, static_cast<int>(cy - r)); y <= std::min(image.height - 1, static_cast<int>(cy + r)); ++y)
        for (int x = std::max(0, static_cast<int>(cx - r)); x <= std::min(image.width - 1, static_cast<int>(cx + r)); ++x)
            if (std::hypot(x + 0.5 - cx, y + 0.5 - cy) <= r) std::copy(c.begin(), c.end(), image.at(x, y));
}

// A window with a side panel of "text" and a board at (x, y) with square size s:
// lichess colours, a highlighted last move, round "pieces" and coordinates in the corners.
Image screenshot(int width, int height, double x, double y, double s) {
    Image image(width, height);
    fill(image, 0, 0, width, height, {38, 36, 33});
    const double panel = x + 8 * s + 12;
    fill(image, panel, y, width - panel - 10, 8 * s, {58, 56, 52});
    for (int line = 0; line < 12; ++line)
        for (int word = 0; word < 4; ++word) fill(image, panel + 10 + word * 40, y + 12 + line * 20, 30, 9, {200, 200, 200});
    const Rgb light{240, 217, 181}, dark{181, 136, 99};
    for (int row = 0; row < 8; ++row)
        for (int col = 0; col < 8; ++col) {
            const double sx = x + col * s, sy = y + row * s;
            fill(image, sx, sy, s, s, (row + col) % 2 ? dark : light);
            if ((row == 6 && col == 4) || (row == 4 && col == 4)) fill(image, sx, sy, s, s, {155, 199, 0}, 0.4);
            if (col == 0) fill(image, sx + 0.05 * s, sy + 0.05 * s, 0.12 * s, 0.18 * s, (row + col) % 2 ? light : dark);
            if (row == 7) fill(image, sx + 0.8 * s, sy + 0.75 * s, 0.12 * s, 0.18 * s, (row + col) % 2 ? light : dark);
            if (row < 2 || row > 5 || (row + 3 * col) % 5 == 0) {
                const bool white = row > 3;
                disc(image, sx + s / 2, sy + s / 2, 0.38 * s, {30, 30, 30});
                disc(image, sx + s / 2, sy + s / 2, 0.34 * s, white ? Rgb{250, 250, 250} : Rgb{40, 40, 40});
            }
        }
    return image;
}

struct Placement {
    int width, height;
    double x, y, square;
};

class FindBoard : public ::testing::TestWithParam<Placement> {};

TEST_P(FindBoard, FindsTheSquaresInAWindow) {
    const Placement p = GetParam();
    const auto board = find_board(screenshot(p.width, p.height, p.x, p.y, p.square));
    ASSERT_TRUE(board) << board.error();
    const double tolerance = std::max(1.0, 0.03 * p.square);
    EXPECT_NEAR(board->x, p.x, tolerance);
    EXPECT_NEAR(board->y, p.y, tolerance);
    EXPECT_NEAR(board->width, 8 * p.square, tolerance);
    EXPECT_NEAR(board->height, 8 * p.square, tolerance);
}

INSTANTIATE_TEST_SUITE_P(Placements, FindBoard,
                         ::testing::Values(Placement{400, 260, 7, 33, 23.5}, Placement{900, 500, 120, 60, 40},
                                           Placement{700, 491, 0, 0, 61.25}, Placement{1400, 900, 200.5, 100.25, 90.4},
                                           Placement{1920, 1080, 450, 140, 100},
                                           // A phone screenshot of just the board, its bottom fifth of a row cropped.
                                           Placement{588, 575, 0, 0, 73.5}));

TEST(FindBoard, ABoardCutInHalfSaysSo) {
    const auto board = find_board(screenshot(588, 552, 0, 0, 73.5));  // half the bottom row is missing
    ASSERT_FALSE(board);
    EXPECT_NE(board.error().find("cut off"), std::string::npos) << board.error();
}

TEST(FindBoard, NoBoardSaysWhy) {
    Image image(800, 500);
    fill(image, 0, 0, 800, 500, {245, 245, 245});
    for (int line = 0; line < 20; ++line)
        for (int word = 0; word < 8; ++word) fill(image, 20 + word * 90, 20 + line * 22, 70, 10, {40, 40, 40});
    const auto board = find_board(image);
    ASSERT_FALSE(board);
    EXPECT_NE(board.error().find("No chessboard found"), std::string::npos) << board.error();

    const auto tiny = find_board(Image(40, 40));
    ASSERT_FALSE(tiny);
    EXPECT_NE(tiny.error().find("too small"), std::string::npos);
}

TEST(SquareInput, AnEmptySquareIsFlat) {
    Image image(160, 160);
    fill(image, 0, 0, 160, 160, {181, 136, 99});
    const auto input = square_input(image, {0, 0, 160, 160}, 3, 5);
    for (int i = 0; i < InputSide * InputSide; ++i) EXPECT_EQ(input[static_cast<std::size_t>(i)], 0.0f);
}

TEST(SquareNet, PieceClassesRoundTrip) {
    for (int cls = 0; cls < Classes; ++cls) EXPECT_EQ(piece_class(class_piece(cls)), cls);
    EXPECT_EQ(piece_class(NoPiece), 0);
    EXPECT_EQ(class_piece(piece_class({PieceType::Knight, Color::Black})), (Piece{PieceType::Knight, Color::Black}));
}

TEST(SquareNet, SaveAndLoadAreBitExact) {
    SquareNet net;
    net.randomize(42);
    for (std::size_t i = 0; i < 100; ++i) net.params()[net.params().size() - 1 - i] = 0.001f * static_cast<float>(i);  // biases
    const auto bytes = net.save();
    const auto loaded = SquareNet::load(bytes);
    ASSERT_TRUE(loaded) << loaded.error();
    EXPECT_EQ(loaded->save(), bytes);
    net.quantize();
    ASSERT_EQ(loaded->params().size(), net.params().size());
    EXPECT_TRUE(std::ranges::equal(loaded->params(), net.params()));
}

TEST(SquareNet, LoadRejectsOtherFiles) {
    SquareNet net;
    auto bytes = net.save();
    EXPECT_FALSE(SquareNet::load(std::span(bytes).first(bytes.size() - 1)));
    bytes[0] = std::byte{'X'};
    const auto wrong = SquareNet::load(bytes);
    ASSERT_FALSE(wrong);
    EXPECT_NE(wrong.error().find("not a square classifier"), std::string::npos);
}

TEST(SquareNet, TheShippedWeightsLoad) {
    const auto path = find_weights("/nonexistent");
    ASSERT_TRUE(path) << "src/vision/" << WeightsFileName << " is missing";
    const auto net = SquareNet::load_file(*path);
    EXPECT_TRUE(net) << net.error();
}

}  // namespace
