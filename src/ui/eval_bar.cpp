/**
 * @file eval_bar.cpp
 * @brief EvalBar: the score turned into a win chance and drawn as the bar.
 */
#include "ui/eval_bar.hpp"

#include <QPainter>

#include "app/coach.hpp"

EvalBar::EvalBar(QWidget* parent) : QWidget(parent) {
    setFixedWidth(28);
    setToolTip(tr("Evaluation: the white part is White's share of the winning chances"));
}

void EvalBar::setScore(std::optional<chess::Score> white_view) {
    score_ = white_view;
    mated_.reset();
    update();
}

void EvalBar::setMated(chess::Color loser) {
    score_.reset();
    mated_ = loser;
    update();
}

void EvalBar::setFlipped(bool flipped) {
    flipped_ = flipped;
    update();
}

void EvalBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QRectF r = rect().adjusted(2, 2, -2, -2);
    p.fillRect(r, QColor(40, 40, 40));
    double white_share = score_ ? 0.5 + 0.5 * chess::win_chance(chess::to_centipawns(*score_)) : 0.5;
    if (mated_) white_share = *mated_ == chess::Color::Black ? 1.0 : 0.0;
    const double h = r.height() * white_share;
    const QRectF white_part = flipped_ ? QRectF(r.left(), r.top(), r.width(), h)
                                       : QRectF(r.left(), r.bottom() - h, r.width(), h);
    p.fillRect(white_part, QColor(240, 240, 240));

    if (!score_ && !mated_) return;
    QString text;
    if (mated_) text = QStringLiteral("#");
    else if (score_->is_mate()) text = QStringLiteral("M%1").arg(std::abs(score_->value));
    else text = QString::number(std::abs(score_->value) / 100.0, 'f', 1);
    QFont f = font();
    f.setPixelSize(10);
    f.setBold(true);
    p.setFont(f);
    // Print the number on the winning side's end of the bar.
    const bool white_ahead = mated_ ? *mated_ == chess::Color::Black : chess::to_centipawns(*score_) >= 0;
    const bool at_top = white_ahead == flipped_;
    p.setPen(white_ahead ? QColor(40, 40, 40) : QColor(240, 240, 240));
    const QRectF tr = at_top ? QRectF(r.left(), r.top() + 2, r.width(), 14) : QRectF(r.left(), r.bottom() - 16, r.width(), 14);
    p.drawText(tr, Qt::AlignCenter, text);
}
