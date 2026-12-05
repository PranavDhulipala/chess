#pragma once
// A vertical bar showing who is winning: the white part grows as White's
// win chance grows. The score is always given from White's point of view.

#include <QWidget>

#include <optional>

#include "core/types.hpp"
#include "engine/uci.hpp"

class EvalBar : public QWidget {
    Q_OBJECT
public:
    explicit EvalBar(QWidget* parent = nullptr);
    void setScore(std::optional<chess::Score> white_view);  // nullopt: unknown
    void setMated(chess::Color loser);                      // the game ended in checkmate
    void setFlipped(bool flipped);                          // White at the top
    QSize sizeHint() const override { return {28, 400}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::optional<chess::Score> score_;
    std::optional<chess::Color> mated_;
    bool flipped_ = false;
};
