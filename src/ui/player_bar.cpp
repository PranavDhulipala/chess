#include "ui/player_bar.hpp"

#include <QDrag>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include "ui/style.hpp"

using namespace chess;

PlayerBar::PlayerBar(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(40);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    hide();
}

void PlayerBar::setPosition(const Position& pos, Color side, bool interactive) {
    variant_ = pos.variant();
    side_ = side;
    interactive_ = interactive;
    slots_ = pocket_slots(pos, side);
    checks_ = pos.variant() == Variant::ThreeCheck ? pos.checks_given(side) : 0;
    if (!interactive) selected_ = PieceType::None;
    const bool shown = variant_ == Variant::Crazyhouse || variant_ == Variant::ThreeCheck || variant_ == Variant::KingOfTheHill ||
                       variant_ == Variant::Atomic || variant_ == Variant::Chess960;
    setVisible(shown);
    setCursor(interactive_ && !slots_.empty() ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void PlayerBar::setSelected(PieceType t) {
    selected_ = t;
    update();
}

QRectF PlayerBar::slotRect(std::size_t i) const {
    const qreal h = height() - 4;
    return {4 + static_cast<qreal>(i) * (h * 1.25), 2, h, h};
}

std::optional<std::size_t> PlayerBar::slotAt(QPointF p) const {
    for (std::size_t i = 0; i < slots_.size(); ++i)
        if (slotRect(i).contains(p)) return i;
    return std::nullopt;
}

void PlayerBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QString who = side_ == Color::White ? tr("White") : tr("Black");
    QFont label = font();
    label.setBold(true);
    p.setFont(label);
    p.setPen(palette().color(QPalette::WindowText));

    if (variant_ == Variant::Crazyhouse) {
        for (std::size_t i = 0; i < slots_.size(); ++i) {
            const QRectF r = slotRect(i);
            const PocketSlot& s = slots_[i];
            const bool picked = s.type == selected_ && s.count > 0;
            // A light chip, so white and black pieces both show on light and dark themes.
            p.setPen(picked ? QPen(QColor(20, 110, 40), 2.0) : Qt::NoPen);
            p.setBrush(picked ? QColor(205, 230, 190) : QColor(236, 233, 214, s.count > 0 ? 255 : 60));
            p.drawRoundedRect(r, 5, 5);
            {  // the piece; faint when there is none in hand
                QPainterPath path;
                QFont f;
                f.setFamilies({"Segoe UI Symbol", "DejaVu Sans", "Noto Sans Symbols2", "FreeSerif"});
                f.setPixelSize(static_cast<int>(r.height() * 0.8));
                path.addText(0, 0, f, ui::pieceGlyph(s.type));
                path.translate(r.center() - path.boundingRect().center());
                const bool white = side_ == Color::White;
                p.setOpacity(s.count > 0 ? 1.0 : 0.25);
                p.setPen(QPen(white ? QColor(30, 30, 30) : QColor(240, 240, 240, 90), 1.0));
                p.setBrush(white ? QColor(255, 255, 255) : QColor(25, 25, 25));
                p.drawPath(path);
                p.setOpacity(1.0);
                if (s.count > 1) {  // a small badge with the count
                    const QRectF badge(r.right() - 14, r.top(), 14, 14);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor("#c62828"));
                    p.drawEllipse(badge);
                    QFont bf = font();
                    bf.setPixelSize(10);
                    bf.setBold(true);
                    p.setFont(bf);
                    p.setPen(Qt::white);
                    p.drawText(badge, Qt::AlignCenter, QString::number(s.count));
                }
            }
        }
        const qreal x = slotRect(slots_.size()).left() + 4;
        p.setFont(label);
        p.setPen(QColor(110, 110, 110));
        p.drawText(QRectF(x, 0, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft,
                   interactive_ ? tr("%1's pocket: click or drag a piece onto the board").arg(who) : tr("%1's pocket").arg(who));
        return;
    }

    QString text;
    switch (variant_) {
        case Variant::ThreeCheck: {
            QString marks;
            for (int i = 0; i < 3; ++i) marks += i < checks_ ? QStringLiteral("✚") : QStringLiteral("○");
            text = tr("%1 · checks given: %2  %3 of 3").arg(who, marks).arg(checks_);
            break;
        }
        case Variant::KingOfTheHill: text = tr("%1 · bring your king to d4, e4, d5 or e5 to win").arg(who); break;
        case Variant::Atomic: text = tr("%1 · captures explode: blow up the enemy king").arg(who); break;
        case Variant::Chess960: text = tr("%1 · castle by moving the king onto its rook").arg(who); break;
        default: break;
    }
    p.drawText(rect().adjusted(6, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, text);
}

void PlayerBar::mousePressEvent(QMouseEvent* e) {
    pressed_.reset();
    if (!interactive_ || e->button() != Qt::LeftButton) return;
    const auto i = slotAt(e->position());
    if (!i || slots_[*i].count == 0) return;
    pressed_ = i;
    press_pos_ = e->position();
    selected_ = slots_[*i].type;
    update();
    emit pocketPieceClicked(slots_[*i].type);
}

void PlayerBar::mouseMoveEvent(QMouseEvent* e) {
    if (!pressed_ || !(e->buttons() & Qt::LeftButton)) return;
    if ((e->position() - press_pos_).manhattanLength() < 6) return;
    const PieceType type = slots_[*pressed_].type;
    pressed_.reset();
    auto* mime = new QMimeData;
    mime->setData(mimeType(), QByteArray(1, static_cast<char>(type)));
    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    // The piece under the cursor while dragging.
    const QRectF r = slotRect(0);
    QPixmap pm(static_cast<int>(r.width()), static_cast<int>(r.height()));
    pm.fill(Qt::transparent);
    {
        QPainter pp(&pm);
        pp.setRenderHint(QPainter::Antialiasing);
        QPainterPath path;
        QFont f;
        f.setFamilies({"Segoe UI Symbol", "DejaVu Sans", "Noto Sans Symbols2", "FreeSerif"});
        f.setPixelSize(static_cast<int>(r.height() * 0.8));
        path.addText(0, 0, f, ui::pieceGlyph(type));
        path.translate(QPointF(pm.width() / 2.0, pm.height() / 2.0) - path.boundingRect().center());
        const bool white = side_ == Color::White;
        pp.setPen(QPen(white ? QColor(30, 30, 30) : QColor(240, 240, 240, 90), 1.0));
        pp.setBrush(white ? QColor(255, 255, 255) : QColor(25, 25, 25));
        pp.drawPath(path);
    }
    drag->setPixmap(pm);
    drag->setHotSpot(QPoint(pm.width() / 2, pm.height() / 2));
    drag->exec(Qt::MoveAction);
}
