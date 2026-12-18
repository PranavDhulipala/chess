/**
 * @file board_finder.cpp
 * @brief X-corner detection, the 7x7 lattice fit and the two-colour check
 *        (the idea is in board_finder.hpp).
 */
#include "vision/board_finder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace chess::vision {

namespace {

// The four quadrants around a candidate corner are Patch x Patch pixels, one
// pixel away from it: the pixels right at a square's edge are often blended.
constexpr int Patch = 3;
constexpr int Gap = 1;
// Colour distances are sums of |dR| + |dG| + |dB| over a quadrant's Patch^2 pixels.
constexpr int MinResponse = 24 * Patch * Patch;
constexpr double MinSquare = 10;
constexpr std::size_t MaxCorners = 3000;
constexpr std::size_t MaxSpacings = 6;  // square sizes tried, most common corner gaps first
constexpr int MinLatticeCorners = 20;  // of 49: the rest may hide under highlights and arrows
constexpr int MinMatchingSquares = 52;
constexpr int MinSquareContrast = 30;
constexpr double MaxCrop = 0.25;  // of a square, at the picture's edge

constexpr char NoBoard[] =
    "No chessboard found: the picture has no 8x8 grid of light and dark squares. "
    "Paste a screenshot that shows a whole 2D board.";

using Rgb = std::array<int, 3>;

int distance(const Rgb& a, const Rgb& b) { return std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]); }

// Summed-area table per channel: the sum of any rectangle in four lookups.
class Integral {
public:
    explicit Integral(const Image& image) : w_(image.width + 1), sums_(static_cast<std::size_t>(w_) * (image.height + 1) * 3, 0) {
        for (int y = 0; y < image.height; ++y) {
            std::array<std::uint32_t, 3> row{};
            for (int x = 0; x < image.width; ++x)
                for (int c = 0; c < 3; ++c) {
                    row[c] += image.at(x, y)[c];
                    cell(x + 1, y + 1, c) = cell(x + 1, y, c) + row[c];
                }
        }
    }

    // Sums over [x0, x1) x [y0, y1).
    Rgb box(int x0, int y0, int x1, int y1) const {
        Rgb out{};
        for (int c = 0; c < 3; ++c)
            out[c] = static_cast<int>(cell(x1, y1, c) - cell(x0, y1, c) - cell(x1, y0, c) + cell(x0, y0, c));
        return out;
    }

private:
    std::uint32_t& cell(int x, int y, int c) { return sums_[(static_cast<std::size_t>(y) * w_ + x) * 3 + c]; }
    std::uint32_t cell(int x, int y, int c) const { return sums_[(static_cast<std::size_t>(y) * w_ + x) * 3 + c]; }

    int w_;
    std::vector<std::uint32_t> sums_;
};

// How much the pixel edge point (x, y) looks like an X corner: neighbouring
// quadrants differ, diagonal ones match. Positive only for a corner.
int corner_response(const Integral& in, int x, int y) {
    constexpr int a = Patch + Gap;
    const Rgb tl = in.box(x - a, y - a, x - Gap, y - Gap), tr = in.box(x + Gap, y - a, x + a, y - Gap);
    const Rgb bl = in.box(x - a, y + Gap, x - Gap, y + a), br = in.box(x + Gap, y + Gap, x + a, y + a);
    const int differ = std::min({distance(tl, tr), distance(tl, bl), distance(br, tr), distance(br, bl)});
    const int same = std::max(distance(tl, br), distance(tr, bl));
    return differ - 2 * same;
}

struct Corner {
    double x, y;
    int strength;
};

// The strongest corner in each small neighbourhood, at the centre of its
// plateau (a sharp corner scores the same one pixel either side).
std::vector<Corner> find_corners(const Image& image) {
    const Integral integral(image);
    const int w = image.width, h = image.height, edge = Patch + Gap;
    std::vector<int> response(static_cast<std::size_t>(w) * h, 0);
    const auto r = [&](int x, int y) -> int& { return response[static_cast<std::size_t>(y) * w + x]; };
    for (int y = edge; y < h - edge; ++y)
        for (int x = edge; x < w - edge; ++x) r(x, y) = std::max(0, corner_response(integral, x, y));

    constexpr int Radius = 2;
    std::vector<Corner> corners;
    for (int y = Radius; y < h - Radius; ++y)
        for (int x = Radius; x < w - Radius; ++x) {
            const int v = r(x, y);
            if (v < MinResponse) continue;
            bool peak = true;
            for (int dy = -Radius; dy <= Radius && peak; ++dy)
                for (int dx = -Radius; dx <= Radius; ++dx)
                    if (r(x + dx, y + dy) > v) peak = false;
            if (!peak) continue;
            double sx = 0, sy = 0, n = 0;
            for (int dy = -Radius; dy <= Radius; ++dy)
                for (int dx = -Radius; dx <= Radius; ++dx) {
                    int& q = r(x + dx, y + dy);
                    if (q * 10 >= v * 7) {
                        sx += x + dx;
                        sy += y + dy;
                        n += 1;
                    }
                    if (dy > 0 || (dy == 0 && dx > 0)) q = 0;  // a plateau is one corner
                }
            corners.push_back({sx / n, sy / n, v});
        }
    if (corners.size() > MaxCorners) {
        std::ranges::nth_element(corners, corners.begin() + MaxCorners, std::greater{}, &Corner::strength);
        corners.resize(MaxCorners);
    }
    return corners;
}

// The likeliest square sizes along one axis, likeliest first. Every pair of
// corners in a line votes for the gap between them: a board's 7 corners per
// line vote 6 times for the square size (and less for its multiples), while
// corners on pieces' outlines vote all over the place.
std::vector<double> typical_spacings(const std::vector<Corner>& corners, bool horizontal, int longest) {
    std::vector<int> votes(static_cast<std::size_t>(longest) + 2, 0);
    for (const Corner& p : corners)
        for (const Corner& q : corners) {
            const double along = horizontal ? q.x - p.x : q.y - p.y, across = horizontal ? q.y - p.y : q.x - p.x;
            if (along >= MinSquare && along <= longest && std::abs(across) <= 1.5) ++votes[static_cast<std::size_t>(std::lround(along))];
        }
    std::vector<double> out;
    while (out.size() < MaxSpacings) {
        int best = 0, best_votes = 0;
        for (int b = 1; b <= longest; ++b) {
            const int v = votes[static_cast<std::size_t>(b - 1)] + votes[static_cast<std::size_t>(b)] + votes[static_cast<std::size_t>(b) + 1];
            if (v > best_votes) best = b, best_votes = v;
        }
        if (best_votes == 0) break;
        double sum = 0;
        for (int b = best - 1; b <= best + 1; ++b) sum += b * votes[static_cast<std::size_t>(b)];
        out.push_back(sum / best_votes);
        for (int b = static_cast<int>(best * 0.92); b <= std::min(longest + 1, static_cast<int>(best * 1.08) + 1); ++b) votes[static_cast<std::size_t>(b)] = 0;
    }
    return out;
}

struct Lattice {
    int count = 0;
    std::vector<std::array<double, 4>> points;  // x, y and the corner's column and row, 1..7
};

// The 7x7 window of lattice points, anchored on some corner, that holds the most corners.
Lattice fit_lattice(const std::vector<Corner>& corners, double sx, double sy) {
    const double tol_x = std::max(1.5, 0.08 * sx), tol_y = std::max(1.5, 0.08 * sy);
    Lattice best;
    for (const Corner& anchor : corners) {
        std::array<std::array<int, 16>, 16> sum{};  // prefix sums over the 15x15 offsets -7..7
        std::array<std::array<bool, 15>, 15> hit{};
        for (const Corner& q : corners) {
            const double fi = (q.x - anchor.x) / sx, fj = (q.y - anchor.y) / sy;
            const double i = std::round(fi), j = std::round(fj);
            if (std::abs(i) > 7 || std::abs(j) > 7) continue;
            if (std::abs(fi - i) * sx > tol_x || std::abs(fj - j) * sy > tol_y) continue;
            hit[static_cast<std::size_t>(i + 7)][static_cast<std::size_t>(j + 7)] = true;
        }
        for (std::size_t i = 0; i < 15; ++i)
            for (std::size_t j = 0; j < 15; ++j) sum[i + 1][j + 1] = sum[i][j + 1] + sum[i + 1][j] - sum[i][j] + hit[i][j];
        int top = 0;
        std::size_t top_i = 0, top_j = 0;
        for (std::size_t i0 = 1; i0 <= 7; ++i0)
            for (std::size_t j0 = 1; j0 <= 7; ++j0) {
                const int n = sum[i0 + 7][j0 + 7] - sum[i0][j0 + 7] - sum[i0 + 7][j0] + sum[i0][j0];
                if (n > top) top = n, top_i = i0, top_j = j0;
            }
        if (top <= best.count) continue;
        best.count = top;
        best.points.clear();
        for (const Corner& q : corners) {
            const double fi = (q.x - anchor.x) / sx, fj = (q.y - anchor.y) / sy;
            const double i = std::round(fi) + 7 - static_cast<double>(top_i) + 1;
            const double j = std::round(fj) + 7 - static_cast<double>(top_j) + 1;
            if (i < 1 || i > 7 || j < 1 || j > 7) continue;
            if (std::abs(fi - std::round(fi)) * sx > tol_x || std::abs(fj - std::round(fj)) * sy > tol_y) continue;
            best.points.push_back({q.x, q.y, i, j});
        }
    }
    return best;
}

// Least squares v = start + step * k over the lattice points.
bool fit_line(const Lattice& lattice, int value, int index, double& start, double& step) {
    double n = 0, sk = 0, sv = 0, skk = 0, skv = 0;
    for (const auto& p : lattice.points) {
        const double k = p[static_cast<std::size_t>(index)], v = p[static_cast<std::size_t>(value)];
        n += 1, sk += k, sv += v, skk += k * k, skv += k * v;
    }
    const double det = n * skk - sk * sk;
    if (det <= 0) return false;
    step = (n * skv - sk * sv) / det;
    start = (sv - step * sk) / n;
    return true;
}

// The colour of a square's background: the median of its four corners,
// which pieces seldom reach and a coordinate letter covers at most one of.
Rgb background(const Image& image, const BoardRect& b, int col, int row) {
    const double w = b.width / 8, h = b.height / 8;
    const int px = std::max(1, static_cast<int>(w * 0.1)), py = std::max(1, static_cast<int>(h * 0.1));
    std::array<Rgb, 4> corners{};
    for (int k = 0; k < 4; ++k) {
        const double fx = k % 2 ? 0.85 : 0.05, fy = k / 2 ? 0.85 : 0.05;
        const int x0 = std::clamp(static_cast<int>(b.x + (col + fx) * w), 0, image.width - px);
        const int y0 = std::clamp(static_cast<int>(b.y + (row + fy) * h), 0, image.height - py);
        Rgb sum{};
        for (int y = y0; y < y0 + py; ++y)
            for (int x = x0; x < x0 + px; ++x)
                for (int c = 0; c < 3; ++c) sum[static_cast<std::size_t>(c)] += image.at(x, y)[c];
        for (int c = 0; c < 3; ++c) corners[static_cast<std::size_t>(k)][static_cast<std::size_t>(c)] = sum[static_cast<std::size_t>(c)] / (px * py);
    }
    Rgb out{};
    for (std::size_t c = 0; c < 3; ++c) {
        std::array<int, 4> v{corners[0][c], corners[1][c], corners[2][c], corners[3][c]};
        std::ranges::sort(v);
        out[c] = (v[1] + v[2]) / 2;
    }
    return out;
}

// How many squares have the colour of their kind (light or dark); 0 unless
// the two kinds clearly differ.
int alternating_squares(const Image& image, const BoardRect& b) {
    std::array<std::vector<Rgb>, 2> groups;
    std::array<Rgb, 64> colour{};
    for (int i = 0; i < 64; ++i) {
        colour[static_cast<std::size_t>(i)] = background(image, b, i % 8, i / 8);
        groups[static_cast<std::size_t>((i % 8 + i / 8) % 2)].push_back(colour[static_cast<std::size_t>(i)]);
    }
    std::array<Rgb, 2> typical{};
    for (std::size_t g = 0; g < 2; ++g)
        for (std::size_t c = 0; c < 3; ++c) {
            std::vector<int> v;
            for (const Rgb& rgb : groups[g]) v.push_back(rgb[c]);
            std::ranges::nth_element(v, v.begin() + 16);
            typical[g][c] = v[16];
        }
    if (distance(typical[0], typical[1]) < MinSquareContrast) return 0;
    int matching = 0;
    for (std::size_t i = 0; i < 64; ++i) {
        const std::size_t own = (i % 8 + i / 8) % 2;
        if (distance(colour[i], typical[own]) < distance(colour[i], typical[1 - own])) ++matching;
    }
    return matching;
}

}  // namespace

std::expected<BoardRect, std::string> find_board(const Image& image) {
    if (image.width < 8 * MinSquare || image.height < 8 * MinSquare) return std::unexpected("The picture is too small to hold a chessboard.");
    const std::vector<Corner> corners = find_corners(image);
    // Other things in the window can make corners too: try the likeliest
    // square sizes and keep the one that explains the most corners.
    // A screenshot may crop the board's last row a little, so the square can
    // be bigger than the short side allows.
    const int longest = std::max(image.width, image.height) / 8 + 1;
    const std::vector<double> rows = typical_spacings(corners, false, longest);
    Lattice lattice;
    double sx = 0, sy = 0;
    for (const double x : typical_spacings(corners, true, longest)) {
        double y = x;  // the row spacing nearest the column spacing, if within 10%
        for (const double r : rows)
            if (std::abs(r - x) <= 0.1 * x && (y == x || std::abs(r - x) < std::abs(y - x))) y = r;
        Lattice candidate = fit_lattice(corners, x, y);
        if (candidate.count > lattice.count) lattice = std::move(candidate), sx = x, sy = y;
    }
    if (lattice.count < MinLatticeCorners) return std::unexpected(NoBoard);
    // The square size came from whole-pixel votes: refit the lattice with the
    // fitted steps, which catches the corners far from the anchor too.
    double x0 = 0, y0 = 0;
    for (int pass = 0; pass < 2; ++pass) {
        if (pass > 0) lattice = fit_lattice(corners, sx, sy);
        if (!fit_line(lattice, 0, 2, x0, sx) || !fit_line(lattice, 1, 3, y0, sy)) return std::unexpected(NoBoard);
    }
    const BoardRect found{x0, y0, 8 * sx, 8 * sy};
    // The edge squares may be cropped by up to MaxCrop of a square: sampling
    // repeats the edge pixels, and the piece is still mostly there.
    const auto inside = [&](const BoardRect& b) {
        const double mx = 1 + MaxCrop * b.width / 8, my = 1 + MaxCrop * b.height / 8;
        return b.x >= -mx && b.y >= -my && b.x + b.width <= image.width + mx && b.y + b.height <= image.height + my;
    };
    if (!inside(found)) return std::unexpected("The board is cut off at the edge of the picture: paste a screenshot of the whole board.");
    // A whole line of corners can hide under highlights or arrows and shift
    // the lattice by a square: keep whichever neighbour alternates best.
    BoardRect board = found;
    int best = alternating_squares(image, board);
    for (const auto& [dx, dy] : {std::pair{-1, 0}, std::pair{1, 0}, std::pair{0, -1}, std::pair{0, 1}}) {
        const BoardRect shifted{found.x + dx * sx, found.y + dy * sy, found.width, found.height};
        if (!inside(shifted)) continue;
        if (const int score = alternating_squares(image, shifted); score > best) best = score, board = shifted;
    }
    if (best < MinMatchingSquares) return std::unexpected(NoBoard);
    return board;
}

}  // namespace chess::vision
