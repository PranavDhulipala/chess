/**
 * @file render.cpp
 * @brief Draws the synthetic board pictures with QPainter and QSvgRenderer.
 */
#include "vision/render.hpp"

#include <QBuffer>
#include <QFont>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QSvgRenderer>

#include <algorithm>
#include <cmath>
#include <span>

#include "core/position.hpp"
#include "vision/square_net.hpp"

namespace chess::vision {

namespace {

using nnue::train::Rng;

double uniform(Rng& rng, double lo, double hi) { return lo + (hi - lo) * rng.uniform(); }
bool chance(Rng& rng, double p) { return rng.uniform() < p; }
template <class T>
const T& pick(Rng& rng, std::span<const T> items) { return items[static_cast<std::size_t>(rng.below(items.size()))]; }

QColor nudge(QColor c, Rng& rng, int amount) {
    const auto shift = [&](int v) { return std::clamp(v + rng.range(-amount, amount + 1), 0, 255); };
    return QColor(shift(c.red()), shift(c.green()), shift(c.blue()), c.alpha());
}

struct Theme {
    QColor light, dark;
};

// Common sites' and apps' board colours; render() also makes up random ones.
const Theme Themes[] = {
    {{240, 217, 181}, {181, 136, 99}},   // lichess brown, this app's default
    {{222, 227, 230}, {140, 162, 173}},  // lichess blue
    {{255, 255, 221}, {134, 166, 102}},  // lichess green
    {{238, 238, 210}, {118, 150, 86}},   // chess.com green
    {{220, 220, 220}, {171, 171, 171}},  // grey
    {{234, 233, 210}, {75, 115, 153}},   // chess.com blue
    {{240, 216, 191}, {186, 85, 70}},    // chess.com red
    {{255, 206, 158}, {209, 139, 71}},   // light wood
    {{232, 235, 239}, {125, 135, 150}},  // slate
    {{241, 241, 241}, {130, 130, 130}},  // newspaper grey
};

// Last-move, selection and premove tints of lichess, chess.com and this app.
const QColor Highlights[] = {{155, 199, 0, 105}, {255, 255, 51, 127}, {205, 210, 106, 150}, {20, 85, 30, 110},
                             {80, 140, 255, 120}, {246, 246, 105, 200}, {187, 203, 43, 200}};
const QColor ArrowColours[] = {{21, 120, 27}, {136, 32, 32}, {0, 48, 136}, {230, 143, 0}, {255, 170, 0}, {159, 207, 63}};
const QColor WindowColours[] = {{22, 21, 18}, {38, 36, 33}, {48, 46, 43}, {245, 245, 245}, {255, 255, 255}, {232, 230, 227}};

const char* const PieceFiles[] = {"wP", "wN", "wB", "wR", "wQ", "wK", "bP", "bN", "bB", "bR", "bQ", "bK"};

// As BoardWidget::drawPiece: a solid glyph, white ones filled white with a dark outline, and a soft shadow.
void draw_glyph(QPainter& p, Piece piece, const QRectF& r) {
    static const char16_t glyphs[] = u"♟♞♝♜♛♚";  // pawn .. king
    QFont font;
    font.setFamilies({"Segoe UI Symbol", "DejaVu Sans", "Noto Sans Symbols2", "FreeSerif"});
    font.setPixelSize(std::max(1, static_cast<int>(r.height() * 0.8)));
    QPainterPath path;
    path.addText(0, 0, font, QString(QChar(glyphs[static_cast<int>(piece.type) - 1])));
    path.translate(r.center() - path.boundingRect().center());
    const bool white = piece.color == Color::White;
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 45));
    p.drawPath(path.translated(r.width() * 0.02, r.height() * 0.035));
    p.setPen(QPen(white ? QColor(30, 30, 30) : QColor(240, 240, 240, 90), std::max(1.0, r.height() * 0.025)));
    p.setBrush(white ? QColor(255, 255, 255) : QColor(25, 25, 25));
    p.drawPath(path);
}

// The rest of a browser window: a side panel with a move list, player bars, clocks.
void draw_window(QPainter& p, const QRectF& board, QSize size, QColor window, Rng& rng) {
    const bool dark = window.lightness() < 128;
    const QColor panel = dark ? window.lighter(130) : window.darker(108), text = dark ? QColor(200, 200, 200) : QColor(50, 50, 50);
    const double gap = uniform(rng, 8, 40);
    const QRectF side(board.right() + gap, board.top() + uniform(rng, -30, 30), size.width() - board.right() - 2 * gap, board.height());
    p.fillRect(side, panel);
    QFont font;
    font.setPixelSize(rng.range(11, 18));
    p.setFont(font);
    p.setPen(text);
    const char* const moves[] = {"e4", "e5", "Nf3", "Nc6", "Bb5", "a6", "Ba4", "Nf6", "O-O", "Be7", "Re1", "b5", "Bb3", "d6"};
    for (int line = 0; line < rng.range(3, 14); ++line)
        p.drawText(QPointF(side.left() + 10, side.top() + 24 + line * font.pixelSize() * 1.6),
                   QString("%1.  %2   %3").arg(line + 1).arg(pick<const char*>(rng, moves)).arg(pick<const char*>(rng, moves)));
    for (const double y : {board.top() - 30, board.bottom() + 6}) {
        if (y < 0 || y + 24 > size.height()) continue;
        p.fillRect(QRectF(board.left(), y, 24, 24), QColor::fromHsv(rng.range(0, 360), 120, 180));
        p.drawText(QPointF(board.left() + 32, y + 17), QString("player%1 (%2)").arg(rng.range(1, 9999)).arg(rng.range(800, 2800)));
        p.fillRect(QRectF(board.right() - 90, y, 90, 24), panel);
        p.drawText(QPointF(board.right() - 70, y + 17), QString("%1:%2").arg(rng.range(0, 10)).arg(rng.range(10, 60)));
    }
}

void draw_arrow(QPainter& p, QPointF from, QPointF to, double square, QColor colour) {
    const QLineF line(from, to);
    const QPointF dir = (to - from) / line.length(), normal(-dir.y(), dir.x());
    const double head = 0.45 * square, half = 0.28 * square;
    p.setPen(QPen(colour, 0.17 * square, Qt::SolidLine, Qt::FlatCap));
    p.drawLine(from, to - dir * head);
    p.setPen(Qt::NoPen);
    p.setBrush(colour);
    p.drawPolygon(QPolygonF({to, to - dir * head + normal * half, to - dir * head - normal * half}));
}

// Downscales, blurs, JPEG-compresses and noises the picture like real screenshots.
Picture degrade(QImage image, BoardRect board, Rng& rng) {
    if (chance(rng, 0.3)) {
        const double f = uniform(rng, 0.6, 1.4);
        const QSize was = image.size();
        image = image.scaled(std::max(1, static_cast<int>(was.width() * f)), std::max(1, static_cast<int>(was.height() * f)),
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        const double fx = static_cast<double>(image.width()) / was.width(), fy = static_cast<double>(image.height()) / was.height();
        board = {board.x * fx, board.y * fy, board.width * fx, board.height * fy};
    }
    if (chance(rng, 0.2)) {  // blur: down and back up
        const QSize was = image.size();
        const double f = uniform(rng, 0.5, 0.85);
        image = image.scaled(was * f, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(was, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    if (chance(rng, 0.5)) {
        QByteArray bytes;
        QBuffer buffer(&bytes);
        image.save(&buffer, "JPG", rng.range(35, 96));
        image.loadFromData(bytes, "JPG");
    }
    image = image.convertToFormat(QImage::Format_RGB888);
    Picture out{Image(image.width(), image.height()), board};
    for (int y = 0; y < image.height(); ++y) std::copy_n(image.constScanLine(y), image.width() * 3, out.image.at(0, y));
    if (chance(rng, 0.3)) {
        const int amount = rng.range(2, 9);
        for (std::uint8_t& v : out.image.rgb) v = static_cast<std::uint8_t>(std::clamp(v + rng.range(-amount, amount + 1), 0, 255));
    }
    return out;
}

}  // namespace

struct BoardRenderer::Impl {
    std::vector<std::string> names;
    std::vector<std::vector<std::unique_ptr<QSvgRenderer>>> svgs;  // 12 per set, none for FontSet
};

BoardRenderer::BoardRenderer(const std::filesystem::path& piece_dir, const std::vector<std::string>& sets) : impl_(std::make_unique<Impl>()) {
    for (const std::string& name : sets) {
        std::vector<std::unique_ptr<QSvgRenderer>> pieces;
        if (name != FontSet) {
            for (const char* file : PieceFiles) {
                auto svg = std::make_unique<QSvgRenderer>(QString::fromStdString((piece_dir / name / (std::string(file) + ".svg")).string()));
                if (!svg->isValid()) break;
                pieces.push_back(std::move(svg));
            }
            if (pieces.size() != 12) continue;
        }
        impl_->names.push_back(name);
        impl_->svgs.push_back(std::move(pieces));
    }
}

BoardRenderer::~BoardRenderer() = default;

const std::vector<std::string>& BoardRenderer::sets() const { return impl_->names; }

Picture BoardRenderer::render(const std::array<Piece, 64>& pieces, bool white_at_bottom, std::size_t set, bool screenshot, Rng& rng) const {
    const double s = uniform(rng, 26, 110);
    const double left = screenshot ? uniform(rng, 0, 220) : uniform(rng, 0, s / 2), top = screenshot ? uniform(rng, 0, 140) : uniform(rng, 0, s / 2);
    const double right = screenshot ? uniform(rng, 160, 520) : uniform(rng, 0, s / 2), bottom = screenshot ? uniform(rng, 0, 140) : uniform(rng, 0, s / 2);
    const QRectF board(left, top, 8 * s, 8 * s);
    const QSize size(static_cast<int>(std::ceil(left + 8 * s + right)), static_cast<int>(std::ceil(top + 8 * s + bottom)));
    const QColor window = nudge(pick<QColor>(rng, WindowColours), rng, 6);
    QImage image(size, QImage::Format_RGB32);
    image.fill(window);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    if (screenshot) draw_window(p, board, size, window, rng);

    Theme theme = pick<Theme>(rng, Themes);
    if (chance(rng, 0.2)) {
        const int hue = rng.range(0, 360);
        theme = {QColor::fromHsl(hue, rng.range(0, 120), rng.range(185, 240)), QColor::fromHsl(hue, rng.range(20, 160), rng.range(70, 150))};
    }
    theme = {nudge(theme.light, rng, 8), nudge(theme.dark, rng, 8)};
    const auto square_rect = [&](Square sq) {
        const int col = white_at_bottom ? file_of(sq) : 7 - file_of(sq), row = white_at_bottom ? 7 - rank_of(sq) : rank_of(sq);
        return QRectF(left + col * s, top + row * s, s, s);
    };
    const auto random_square = [&] { return static_cast<Square>(rng.below(64)); };
    // Dark first, light on top: anti-aliased edges then blend the two square colours, never the window's.
    p.fillRect(board, theme.dark);
    for (Square sq = 0; sq < 64; ++sq)
        if ((file_of(sq) + rank_of(sq)) % 2) p.fillRect(square_rect(sq), theme.light);

    if (chance(rng, 0.6)) {
        const QColor tint = pick<QColor>(rng, Highlights);
        for (int i = 0; i < 2; ++i) p.fillRect(square_rect(random_square()), tint);
    }
    if (chance(rng, 0.15)) {
        const QRectF r = square_rect(random_square());
        QRadialGradient glow(r.center(), r.width() * 0.6);
        glow.setColorAt(0, QColor(230, 40, 40, 150));
        glow.setColorAt(1, Qt::transparent);
        p.fillRect(r, glow);
    }
    if (chance(rng, 0.15)) {  // the dots on a selected piece's target squares
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(20, 85, 30, 90));
        for (int i = rng.range(2, 9); i > 0; --i) {
            const Square sq = random_square();
            if (pieces[static_cast<std::size_t>(sq)].empty()) p.drawEllipse(square_rect(sq).center(), 0.15 * s, 0.15 * s);
        }
    }
    if (chance(rng, 0.7)) {  // coordinates inside the edge squares, in the other square colour
        QFont font;
        font.setPixelSize(std::max(6, static_cast<int>(s * uniform(rng, 0.13, 0.22))));
        font.setBold(chance(rng, 0.5));
        p.setFont(font);
        for (int i = 0; i < 8; ++i) {
            const Square file_sq = white_at_bottom ? make_square(i, 0) : make_square(7 - i, 7);
            const Square rank_sq = white_at_bottom ? make_square(0, 7 - i) : make_square(7, i);
            for (const auto& [sq, align, text] : {std::tuple{file_sq, Qt::AlignRight | Qt::AlignBottom, QString(QChar('a' + file_of(file_sq)))},
                                                  std::tuple{rank_sq, Qt::AlignLeft | Qt::AlignTop, QString::number(rank_of(rank_sq) + 1)}}) {
                p.setPen((file_of(sq) + rank_of(sq)) % 2 ? theme.dark : theme.light);
                p.drawText(square_rect(sq).adjusted(0.05 * s, 0.03 * s, -0.05 * s, -0.03 * s), align, text);
            }
        }
    }

    const bool glyphs = impl_->names[set] == FontSet;
    const double scale = uniform(rng, 0.8, 1.0), dx = uniform(rng, -0.03, 0.03) * s, dy = uniform(rng, -0.03, 0.03) * s;
    for (Square sq = 0; sq < 64; ++sq) {
        const Piece piece = pieces[static_cast<std::size_t>(sq)];
        if (piece.empty()) continue;
        const QRectF r = square_rect(sq);
        const QRectF at(r.center().x() - scale * s / 2 + dx, r.center().y() - scale * s / 2 + dy, scale * s, scale * s);
        if (glyphs) draw_glyph(p, piece, at);
        else impl_->svgs[set][static_cast<std::size_t>(piece_class(piece) - 1)]->render(&p, at);
    }
    if (chance(rng, 0.3)) {
        QColor colour = pick<QColor>(rng, ArrowColours);
        colour.setAlpha(rng.range(120, 210));
        for (int i = rng.range(1, 4); i > 0; --i) {
            const Square a = random_square(), b = random_square();
            if (a != b) draw_arrow(p, square_rect(a).center(), square_rect(b).center(), s, colour);
        }
    }
    p.end();
    return degrade(std::move(image), {left, top, 8 * s, 8 * s}, rng);
}

std::array<Piece, 64> random_position(Rng& rng, bool scattered) {
    std::array<Piece, 64> out{};
    if (!scattered) {
        Position pos = Position::start();
        for (int ply = rng.range(0, 120); ply > 0; --ply) {
            const auto moves = pos.legal_moves();
            if (moves.empty()) break;
            pos.make_move(moves[static_cast<std::size_t>(rng.below(moves.size()))]);
        }
        for (Square sq = 0; sq < 64; ++sq) out[static_cast<std::size_t>(sq)] = pos.at(sq);
        return out;
    }
    const auto place = [&](Piece piece) {
        for (;;) {
            const auto sq = static_cast<std::size_t>(rng.below(64));
            const bool back_rank = sq < 8 || sq >= 56;
            if (out[sq].empty() && !(piece.type == PieceType::Pawn && back_rank)) {
                out[sq] = piece;
                return;
            }
        }
    };
    // Any number of kings: a classifier must see them as often as the rest.
    for (int i = rng.range(1, 32); i > 0; --i)
        place({static_cast<PieceType>(rng.range(1, 7)), chance(rng, 0.5) ? Color::White : Color::Black});
    return out;
}

}  // namespace chess::vision
