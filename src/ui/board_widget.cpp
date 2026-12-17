/**
 * @file board_widget.cpp
 * @brief BoardWidget: painting the board, pieces, highlights and arrows, and
 *        turning clicks and drags into legal moves.
 */
#include "ui/board_widget.hpp"

#include <QFont>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVariantAnimation>

#include <algorithm>


using namespace chess;

namespace {

const QColor LastMoveTint(205, 210, 106, 150);
const QColor SelectedTint(20, 85, 30, 110);
const QColor HintTint(80, 140, 255, 120);
const QColor CheckTint(230, 40, 40, 150);

// White pieces are drawn as the solid glyph filled white with a dark outline.
QFont pieceFont(qreal pixelSize) {
    QFont f;
    f.setFamilies({"Segoe UI Symbol", "DejaVu Sans", "Noto Sans Symbols2", "FreeSerif"});
    f.setPixelSize(std::max(1, static_cast<int>(pixelSize)));
    return f;
}

}  // namespace

BoardWidget::BoardWidget(QWidget* parent) : QWidget(parent) {
    setMinimumSize(320, 320);
    setMouseTracking(true);
    QSizePolicy sp(QSizePolicy::Expanding, QSizePolicy::Expanding);
    sp.setHeightForWidth(true);
    setSizePolicy(sp);
    animation_ = new QVariantAnimation(this);
    animation_->setStartValue(0.0);
    animation_->setEndValue(1.0);
    animation_->setDuration(180);
    animation_->setEasingCurve(QEasingCurve::OutCubic);
    connect(animation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        anim_t_ = v.toReal();
        update();
    });
    connect(animation_, &QVariantAnimation::finished, this, [this] {
        animated_.reset();
        anim_t_ = 1.0;
        update();
    });
}

void BoardWidget::setTheme(const ui::BoardTheme& theme) {
    theme_ = theme;
    update();
}

void BoardWidget::animateMove(const Move& m) {
    animation_->stop();
    animated_ = Move{m.from, m.to};
    anim_t_ = 0.0;
    animation_->start();
}

void BoardWidget::setPosition(const Position& pos) {
    if (position_ && position_->fen() == pos.fen()) return;  // a refresh, not a new position: keep animation and selection
    animation_->stop();
    animated_.reset();
    position_ = pos;
    for (Square s = 0; s < 64; ++s) pieces_[static_cast<std::size_t>(s)] = pos.at(s);
    legal_ = pos.legal_moves();
    selected_.reset();
    dragging_ = false;
    update();
}

void BoardWidget::setPieces(const std::array<Piece, 64>& pieces) {
    animation_->stop();
    animated_.reset();
    position_.reset();
    legal_.clear();
    pieces_ = pieces;
    selected_.reset();
    update();
}

void BoardWidget::setFlipped(bool flipped) {
    flipped_ = flipped;
    update();
}

void BoardWidget::setLastMove(std::optional<Move> m) {
    last_move_ = m;
    update();
}

void BoardWidget::setHints(std::vector<Square> squares) {
    if (squares == hints_) return;
    hints_ = std::move(squares);
    update();
}

void BoardWidget::setArrows(std::vector<Arrow> arrows) {
    if (arrows == arrows_) return;
    arrows_ = std::move(arrows);
    update();
}

void BoardWidget::drawArrow(QPainter& p, const Arrow& a) const {
    const QRectF from = squareRect(a.from), to = squareRect(a.to);
    const QPointF start = from.center(), end = to.center();
    const QLineF line(start, end);
    if (line.length() < 1) return;
    const qreal size = from.width();
    const qreal shaft = size * 0.16, head = size * 0.42, head_len = size * 0.38;
    // Build the arrow pointing right from the origin, then rotate it onto the move.
    const qreal len = line.length() - size * 0.18;  // stop short of the centre of the target square
    QPainterPath path;
    path.moveTo(size * 0.12, -shaft / 2);
    path.lineTo(len - head_len, -shaft / 2);
    path.lineTo(len - head_len, -head / 2);
    path.lineTo(len, 0);
    path.lineTo(len - head_len, head / 2);
    path.lineTo(len - head_len, shaft / 2);
    path.lineTo(size * 0.12, shaft / 2);
    path.closeSubpath();
    QTransform t;
    t.translate(start.x(), start.y());
    t.rotate(-line.angle());
    p.setPen(Qt::NoPen);
    p.setBrush(a.color);
    p.drawPath(t.map(path));
}

void BoardWidget::setMovableColor(std::optional<Color> c) {
    movable_ = c;
    if (!c) {
        selected_.reset();
        dragging_ = false;
    }
    update();
}

void BoardWidget::setEditMode(bool on) {
    edit_mode_ = on;
    selected_.reset();
    update();
}

QRectF BoardWidget::boardRect() const {
    const qreal side = std::min(width(), height());
    return {(width() - side) / 2.0, (height() - side) / 2.0, side, side};
}

QRectF BoardWidget::squareRect(Square s) const {
    const QRectF b = boardRect();
    const qreal size = b.width() / 8.0;
    const int col = flipped_ ? 7 - file_of(s) : file_of(s);
    const int row = flipped_ ? rank_of(s) : 7 - rank_of(s);
    return {b.left() + col * size, b.top() + row * size, size, size};
}

std::optional<Square> BoardWidget::squareAt(QPointF p) const {
    const QRectF b = boardRect();
    if (!b.contains(p)) return std::nullopt;
    const qreal size = b.width() / 8.0;
    const int col = std::clamp(static_cast<int>((p.x() - b.left()) / size), 0, 7);
    const int row = std::clamp(static_cast<int>((p.y() - b.top()) / size), 0, 7);
    const int file = flipped_ ? 7 - col : col;
    const int rank = flipped_ ? row : 7 - row;
    return make_square(file, rank);
}

void BoardWidget::drawPiece(QPainter& p, Piece piece, const QRectF& r) const {
    if (piece.empty()) return;
    QPainterPath path;
    path.addText(0, 0, pieceFont(r.height() * 0.8), ui::pieceGlyph(piece.type));
    const QRectF bounds = path.boundingRect();
    path.translate(r.center() - bounds.center());
    const bool white = piece.color == Color::White;
    // A soft shadow lifts the piece off the board.
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 45));
    p.drawPath(path.translated(r.width() * 0.02, r.height() * 0.035));
    p.setPen(QPen(white ? QColor(30, 30, 30) : QColor(240, 240, 240, 90), std::max(1.0, r.height() * 0.025)));
    p.setBrush(white ? QColor(255, 255, 255) : QColor(25, 25, 25));
    p.drawPath(path);
}

void BoardWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal size = boardRect().width() / 8.0;

    // Squares and highlights.
    std::optional<Square> check_square;
    if (position_ && position_->in_check()) check_square = position_->king_square(position_->side_to_move());
    for (Square s = 0; s < 64; ++s) {
        const QRectF r = squareRect(s);
        const bool light = (file_of(s) + rank_of(s)) % 2 == 1;
        p.fillRect(r, light ? theme_.light : theme_.dark);
        if (last_move_ && (s == last_move_->from || s == last_move_->to)) p.fillRect(r, LastMoveTint);
        if (selected_ && s == *selected_) p.fillRect(r, SelectedTint);
        if (std::ranges::find(hints_, s) != hints_.end()) p.fillRect(r, HintTint);
        if (check_square && s == *check_square) {
            QRadialGradient g(r.center(), r.width() * 0.6);
            g.setColorAt(0, CheckTint);
            g.setColorAt(1, Qt::transparent);
            p.fillRect(r, g);
        }
    }

    // Coordinates along the edges.
    QFont coord;
    coord.setPixelSize(std::max(8, static_cast<int>(size * 0.16)));
    coord.setBold(true);
    p.setFont(coord);
    for (int i = 0; i < 8; ++i) {
        const Square file_sq = make_square(flipped_ ? 7 - i : i, flipped_ ? 7 : 0);
        const QRectF fr = squareRect(file_sq).adjusted(2, 0, -3, -1);
        p.setPen((file_of(file_sq) + rank_of(file_sq)) % 2 ? theme_.dark : theme_.light);
        p.drawText(fr, Qt::AlignRight | Qt::AlignBottom, QString(QChar('a' + file_of(file_sq))));
        const Square rank_sq = make_square(flipped_ ? 7 : 0, flipped_ ? i : 7 - i);
        const QRectF rr = squareRect(rank_sq).adjusted(3, 1, 0, 0);
        p.setPen((file_of(rank_sq) + rank_of(rank_sq)) % 2 ? theme_.dark : theme_.light);
        p.drawText(rr, Qt::AlignLeft | Qt::AlignTop, QString::number(rank_of(rank_sq) + 1));
    }

    // Pieces (the dragged one is drawn last, under the cursor).
    for (Square s = 0; s < 64; ++s) {
        if (dragging_ && drag_from_ && s == *drag_from_) continue;
        if (animated_ && s == animated_->to) continue;
        drawPiece(p, pieces_[static_cast<std::size_t>(s)], squareRect(s));
    }
    if (animated_) {  // the moving piece, between its two squares
        const QRectF a = squareRect(animated_->from), b = squareRect(animated_->to);
        const QPointF at = a.topLeft() + (b.topLeft() - a.topLeft()) * anim_t_;
        drawPiece(p, pieces_[static_cast<std::size_t>(animated_->to)], QRectF(at, a.size()));
    }

    // Dots on the squares the selected piece can move to.
    std::vector<Square> targets;
    if (selected_)
        for (const Move& m : legal_)
            if (m.from == *selected_) targets.push_back(m.to);
    std::ranges::sort(targets);
    targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
    if (!targets.empty()) {
        p.setPen(Qt::NoPen);
        for (const Square to : targets) {
            const QRectF r = squareRect(to);
            if (!pieces_[static_cast<std::size_t>(to)].empty()) {
                p.setBrush(Qt::NoBrush);
                p.setPen(QPen(QColor(20, 85, 30, 120), r.width() * 0.08));
                p.drawEllipse(r.adjusted(r.width() * 0.06, r.width() * 0.06, -r.width() * 0.06, -r.width() * 0.06));
                p.setPen(Qt::NoPen);
            } else {
                p.setBrush(QColor(20, 85, 30, 110));
                p.drawEllipse(r.center(), r.width() * 0.15, r.width() * 0.15);
            }
        }
    }

    for (const Arrow& a : arrows_) drawArrow(p, a);

    if (dragging_ && drag_from_) {
        const QRectF r(drag_pos_.x() - size / 2, drag_pos_.y() - size / 2, size, size);
        drawPiece(p, pieces_[static_cast<std::size_t>(*drag_from_)], r);
    }
}

bool BoardWidget::canPick(Square s) const {
    if (!position_ || !movable_ || position_->side_to_move() != *movable_) return false;
    const Piece piece = pieces_[static_cast<std::size_t>(s)];
    return !piece.empty() && piece.color == *movable_;
}

void BoardWidget::select(std::optional<Square> s) {
    selected_ = s;
    update();
}

void BoardWidget::mousePressEvent(QMouseEvent* e) {
    const auto sq = squareAt(e->position());
    if (!sq) return;
    if (edit_mode_) {
        emit squareClicked(*sq, e->button());
        return;
    }
    if (e->button() != Qt::LeftButton) {
        select(std::nullopt);
        return;
    }
    if (selected_ && *selected_ != *sq && !canPick(*sq)) {
        tryMove(*selected_, *sq, e->globalPosition().toPoint());  // second click of click-click
        return;
    }
    if (canPick(*sq)) {
        select(*sq);
        drag_from_ = *sq;
        drag_pos_ = e->position();
        dragging_ = false;  // becomes a drag once the mouse moves a little
    } else {
        select(std::nullopt);
    }
}

void BoardWidget::mouseMoveEvent(QMouseEvent* e) {
    if (!drag_from_ || !(e->buttons() & Qt::LeftButton)) return;
    if (!dragging_ && (e->position() - drag_pos_).manhattanLength() < 4) return;
    dragging_ = true;
    drag_pos_ = e->position();
    update();
}

void BoardWidget::mouseReleaseEvent(QMouseEvent* e) {
    if (!drag_from_) return;
    const Square from = *drag_from_;
    const bool was_dragging = dragging_;
    drag_from_.reset();
    dragging_ = false;
    update();
    if (!was_dragging) return;  // a plain click: keep the piece selected
    const auto to = squareAt(e->position());
    if (to && *to != from) tryMove(from, *to, e->globalPosition().toPoint());
}

std::vector<Move> BoardWidget::movesBetween(Square from, Square to) const {
    std::vector<Move> out;
    for (const Move& m : legal_)
        if (m.from == from && m.to == to) out.push_back(m);
    return out;
}

void BoardWidget::tryMove(Square from, Square to, QPoint globalPos) {
    std::vector<Move> candidates = movesBetween(from, to);
    if (candidates.empty()) {
        select(canPick(to) ? std::optional(to) : std::nullopt);
        return;
    }
    if (candidates.size() == 1) {
        select(std::nullopt);
        emit moveChosen(candidates.front());
        return;
    }
    // A promotion: ask which piece. popup(), not exec(): the browser build
    // can't block in a nested event loop.
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const std::pair<PieceType, const char*> options[] = {
        {PieceType::Queen, "Queen"}, {PieceType::Rook, "Rook"}, {PieceType::Bishop, "Bishop"}, {PieceType::Knight, "Knight"}};
    for (const auto& [type, name] : options) {
        QAction* a = menu->addAction(ui::pieceGlyph(type) + "  " + tr(name));
        QFont f = menu->font();
        f.setPointSize(f.pointSize() + 4);
        a->setFont(f);
        connect(a, &QAction::triggered, this, [this, candidates, type] {
            for (const Move& m : candidates)
                if (m.promotion == type) emit moveChosen(m);
        });
    }
    // Hiding comes before the triggered action, and also covers a dismissed menu.
    connect(menu, &QMenu::aboutToHide, this, [this] { select(std::nullopt); });
    menu->popup(globalPos);
}
