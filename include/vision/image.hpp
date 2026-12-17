/**
 * @file image.hpp
 * @brief A picture in memory, 8-bit RGB, and where a board sits in it: what
 *        the screenshot reader works on. Qt only loads the picture.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace chess::vision {

/**
 * @brief An 8-bit RGB picture, rows top to bottom, 3 bytes a pixel.
 */
struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb;  // width * height * 3 bytes

    /**
     * @brief A blank picture.
     * @param w Width in pixels.
     * @param h Height in pixels.
     */
    Image(int w = 0, int h = 0) : width(w), height(h), rgb(static_cast<std::size_t>(w) * h * 3) {}

    /**
     * @brief The first of a pixel's three bytes.
     * @param x Column, 0 <= x < width.
     * @param y Row, 0 <= y < height.
     * @return Red, then green and blue follow.
     */
    std::uint8_t* at(int x, int y) { return rgb.data() + (static_cast<std::size_t>(y) * width + x) * 3; }

    /**
     * @brief The first of a pixel's three bytes.
     * @param x Column, 0 <= x < width.
     * @param y Row, 0 <= y < height.
     * @return Red, then green and blue follow.
     */
    const std::uint8_t* at(int x, int y) const { return rgb.data() + (static_cast<std::size_t>(y) * width + x) * 3; }

    /**
     * @brief A pixel's brightness (Rec. 601 luma).
     * @param x Column.
     * @param y Row.
     * @return 0 (black) to 255 (white).
     */
    float grey(int x, int y) const {
        const std::uint8_t* p = at(x, y);
        return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
    }
};

/**
 * @brief Where the 64 squares are in a picture, in pixels (fractions allowed).
 *        The square in picture column c, row r (row 0 at the top) spans
 *        x + c * width / 8 to x + (c + 1) * width / 8, and likewise down.
 */
struct BoardRect {
    double x = 0;       // left edge of the squares
    double y = 0;       // top edge of the squares
    double width = 0;   // eight squares wide
    double height = 0;  // eight squares high
};

}  // namespace chess::vision
