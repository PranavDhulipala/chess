#pragma once
// Shows a MoveListModel in two columns (White, Black) by wrapping a
// left-to-right list at half the view's width.

#include <QListView>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStyledItemDelegate>

#include <algorithm>

// Every item fills its grid cell (half a row), so text isn't cut and the
// current-move highlight is a whole cell.
class GridCellDelegate final : public QStyledItemDelegate {
public:
    explicit GridCellDelegate(QListView* view) : QStyledItemDelegate(view), view_(view) {}
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QSize grid = view_->gridSize();
        return grid.isValid() ? grid - QSize(2, 2) : QStyledItemDelegate::sizeHint(option, index);
    }

private:
    QListView* view_;
};

class MoveListView final : public QListView {
public:
    explicit MoveListView(QWidget* parent = nullptr) : QListView(parent) {
        setItemDelegate(new GridCellDelegate(this));
        setFlow(QListView::LeftToRight);
        setWrapping(true);
        setResizeMode(QListView::Adjust);
        setSelectionMode(QAbstractItemView::NoSelection);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);  // fixed width: the grid doesn't jump when it appears
        setFocusPolicy(Qt::NoFocus);                          // arrow keys belong to the board navigation
    }

protected:
    void resizeEvent(QResizeEvent* e) override {
        QListView::resizeEvent(e);
        const int w = std::max(60, (viewport()->width() - 2) / 2);
        setGridSize(QSize(w, fontMetrics().height() + 8));
        doItemsLayout();  // the delegate's size hints follow the grid
    }
};
