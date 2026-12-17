/**
 * @file move_ranking.cpp
 * @brief MoveRanking: the MultiPV request, the ranked list and the good moves
 *        (arrows and the coach's summary).
 */
#include "ui/move_ranking.hpp"

#include <QEvent>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>

#include <algorithm>
#include <chrono>

#include "app/ranking.hpp"
#include "core/notation.hpp"
#include "ui/style.hpp"

using namespace chess;
using ui::colorName;
using ui::qs;

MoveRanking::MoveRanking(IEngine& analyst, Executor& executor, QObject* parent)
    : QObject(parent), analyst_(analyst), executor_(executor) {
    button_ = new QPushButton(tr("Rank all moves (best to worst)"));
    connect(button_, &QPushButton::clicked, this, &MoveRanking::rankRequested);
    info_ = new QLabel;
    info_->setWordWrap(true);
    list_ = new QTreeWidget;
    list_->setHeaderLabels({"#", tr("Move"), tr("Verdict"), tr("Eval")});
    list_->setRootIsDecorated(false);
    list_->setMouseTracking(true);
    list_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    list_->viewport()->installEventFilter(this);
    connect(list_, &QTreeWidget::itemEntered, this, [this](QTreeWidgetItem* item) {
        const auto row = static_cast<std::size_t>(list_->indexOfTopLevelItem(item));
        if (row < moves_.size()) emit hoverHints({moves_[row].from, moves_[row].to});
    });
}

void MoveRanking::clear() {
    fen_.clear();
    moves_.clear();
    arrows_.clear();
    arrows_fen_.clear();
    list_->clear();
    info_->clear();
}

std::vector<BoardWidget::Arrow> MoveRanking::arrowsFor(const std::string& fen) const {
    if (arrows_fen_.empty() || arrows_fen_ != fen) return {};
    return arrows_;
}

void MoveRanking::rank(const Position& pos, bool good_only, const QString& analyst_name) {
    const std::string fen = pos.fen();
    const auto legal = pos.legal_moves();
    clear();
    if (legal.empty()) {
        info_->setText(tr("No legal moves here: the game is over."));
        return;
    }
    fen_ = fen;
    const int n = good_only ? std::min(8, static_cast<int>(legal.size())) : static_cast<int>(legal.size());
    info_->setText(good_only ? tr("%1 is looking for the strong moves…").arg(analyst_name)
                             : tr("%1 is checking all %2 moves…").arg(analyst_name).arg(legal.size()));
    const auto time = std::chrono::milliseconds(good_only ? 1500 : std::min(4000, 1200 + 60 * n));
    // Engine thread: only post. UI thread: show the answer if it is still for the position asked about.
    analyst_.search_async({.fen = fen, .movetime = time, .multipv = n, .strength = Strength::full()},
                          [this, fen, good_only](SearchOutcome outcome) {
                              executor_.post([this, fen, good_only, outcome] {
                                  if (fen != fen_) return;  // a newer ranking was requested
                                  if (!outcome) {
                                      info_->setText(tr("Error: %1").arg(qs(outcome.error())));
                                      return;
                                  }
                                  if (const auto p = Position::from_fen(fen)) showRanking(*p, *outcome, good_only);
                              });
                          });
}

void MoveRanking::showRanking(const Position& pos, const SearchResult& result, bool good_only) {
    const QString side = colorName(pos.side_to_move());
    info_->setText((good_only ? tr("Strong moves for %1, best first: any of them keeps your position. "
                                   "Hover one to see it, then play the one you like.")
                              : tr("%1 to move. Scores are from %1's side: + is good for %1. "
                                   "Hover a move to see it on the board."))
                       .arg(side));
    arrows_.clear();
    arrows_fen_ = good_only ? fen_ : std::string{};
    int rank_no = 1;
    QStringList good;  // the good moves as rich text, for the coach
    for (const RankedMove& r : rank_moves(pos, result)) {
        if (good_only && (!r.score || !is_good(r.grade))) continue;
        const QString san = qs(to_san(pos, r.move));
        if (good_only) {
            const bool best = good.isEmpty();  // the list is best first
            const bool special = r.grade <= Grade::Best;  // brilliant, great or best: say so
            good << QStringLiteral("<span style='color:%1'><b>%2</b>%3</span> (%4)")
                        .arg(ui::gradeColor(r.grade), san, special ? QStringLiteral(" ") + qs(grade_symbol(r.grade)) : QString(),
                             qs(to_string(*r.score)));
            if (arrows_.size() < 6) addGoodMoveArrow(r.move, r.grade, best);  // more is clutter: the rest are in the list
        }
        auto* item = r.score ? new QTreeWidgetItem({QString::number(rank_no++), san, qs(grade_symbol(r.grade)) + " " + qs(grade_name(r.grade)),
                                                    qs(to_string(*r.score))})
                             : new QTreeWidgetItem({"", san, tr("not scored"), ""});
        if (r.score) item->setForeground(2, QColor(ui::gradeColor(r.grade)));
        list_->addTopLevelItem(item);
        moves_.push_back(r.move);
    }
    if (!good_only) return;
    emit goodMovesFound(tr("Good moves for %1, best first (scores from %1's side): %2<br>"
                           "<span style='color:gray'>!! brilliant (a sacrifice that works), ! great (the only good move), "
                           "★ best. Arrows: green = best, teal = brilliant, blue = also good. "
                           "Play any of them, or your own idea: the coach grades it.</span>")
                            .arg(side, good.join(QStringLiteral(", "))));
}

// Green for the best move, teal for a brilliant one (both drawn last, on
// top), blue for the other good moves.
void MoveRanking::addGoodMoveArrow(const Move& m, Grade grade, bool best) {
    const QColor colour = grade == Grade::Brilliant ? QColor(26, 163, 160, 210)
                          : best                    ? QColor(40, 160, 60, 200)
                                                    : QColor(60, 120, 230, 150);
    const BoardWidget::Arrow a{m.from, m.to, colour};
    if (best || grade == Grade::Brilliant) arrows_.push_back(a);
    else arrows_.insert(arrows_.begin(), a);
}

bool MoveRanking::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Leave && watched == list_->viewport()) emit hoverHints({});
    return QObject::eventFilter(watched, event);
}
