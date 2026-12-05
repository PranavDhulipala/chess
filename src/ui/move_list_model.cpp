#include "ui/move_list_model.hpp"

#include <QColor>
#include <QString>

#include <algorithm>
#include <utility>

#include "ui/style.hpp"

using namespace chess;

namespace {

bool same(const PlyNote& a, const PlyNote& b) {
    const bool fa = a.feedback.has_value(), fb = b.feedback.has_value();
    if (a.san != b.san || a.best_san != b.best_san || fa != fb) return false;
    return !fa || (a.feedback->grade == b.feedback->grade && a.feedback->note == b.feedback->note);
}

}  // namespace

int MoveListModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(notes_.size());
}

QVariant MoveListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) return {};
    const int ply = index.row();
    const PlyNote& n = notes_[static_cast<std::size_t>(ply)];
    const int k = ply + (black_first_ ? 1 : 0);  // counting from a White move
    const bool white = k % 2 == 0;
    const bool graded = show_grades_ && n.feedback.has_value();
    switch (role) {
        case Qt::DisplayRole: {
            QString text = QString::number(fullmove_ + k / 2) + (white ? ". " : QStringLiteral("… ")) + ui::qs(n.san);
            if (graded) text += "  " + ui::qs(grade_symbol(n.feedback->grade));
            return text;
        }
        case Qt::ForegroundRole:
            if (graded) return QColor(ui::gradeColor(n.feedback->grade));
            return ply == current_ ? QColor(Qt::black) : QVariant();
        case Qt::BackgroundRole:
            return ply == current_ ? QVariant(QColor(255, 236, 160)) : QVariant();
        case Qt::ToolTipRole: {
            if (!graded) return {};
            QString tip = ui::qs(grade_name(n.feedback->grade));
            if (!n.feedback->note.empty()) tip += "\n" + ui::qs(n.feedback->note);
            if (n.feedback->grade != Grade::Best) tip += tr("\nBest was %1").arg(ui::qs(n.best_san));
            return tip;
        }
        case PlyRole: return ply;
        case SanRole: return ui::qs(n.san);
        case GradeRole: return n.feedback ? QVariant(static_cast<int>(n.feedback->grade)) : QVariant();
        default: return {};
    }
}

void MoveListModel::setStart(int fullmove, bool black_first) {
    if (fullmove == fullmove_ && black_first == black_first_) return;
    beginResetModel();  // every row's number changes
    fullmove_ = fullmove;
    black_first_ = black_first;
    notes_.clear();
    current_ = -1;
    endResetModel();
}

void MoveListModel::setNotes(const std::vector<PlyNote>& notes) {
    const int old_n = rowCount();
    const int new_n = static_cast<int>(notes.size());
    // BEGIN SOLUTION(track7): Remove rows that are gone, report changed rows with dataChanged, insert new rows. Always begin*() before changing notes_ and end*() after.
    if (new_n < old_n) {
        beginRemoveRows({}, new_n, old_n - 1);
        notes_.resize(static_cast<std::size_t>(new_n));
        endRemoveRows();
    }
    for (int i = 0; i < std::min(old_n, new_n); ++i) {
        const auto u = static_cast<std::size_t>(i);
        if (same(notes_[u], notes[u])) continue;
        notes_[u] = notes[u];
        emit dataChanged(index(i), index(i));
    }
    if (new_n > old_n) {
        beginInsertRows({}, old_n, new_n - 1);
        notes_.insert(notes_.end(), notes.begin() + old_n, notes.end());
        endInsertRows();
    }
    // STUB beginResetModel();
    // STUB notes_ = notes;
    // STUB endResetModel();
    // END SOLUTION
    if (current_ >= new_n) current_ = -1;
}

void MoveListModel::setCurrentPly(int ply) {
    if (ply == current_) return;
    const int old = std::exchange(current_, ply);
    for (int row : {old, ply}) {
        if (row >= 0 && row < rowCount()) emit dataChanged(index(row), index(row));
    }
}

void MoveListModel::setShowGrades(bool on) {
    if (on == show_grades_) return;
    show_grades_ = on;
    if (rowCount() > 0) emit dataChanged(index(0), index(rowCount() - 1));
}
