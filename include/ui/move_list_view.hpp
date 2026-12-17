/**
 * @file move_list_view.hpp
 * @brief Shows a MoveListModel in two columns (White, Black) by wrapping a
 *        left-to-right list at half the view's width.
 */
#pragma once

#include <QListView>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStyledItemDelegate>

#include <algorithm>

/**
 * @brief An item delegate that makes every item fill its grid cell (half a
 *        row), so text isn't cut and the current-move highlight is a whole cell.
 */
class GridCellDelegate final : public QStyledItemDelegate {
public:
    /** @brief Creates the delegate for `view`, whose grid size it follows; `view` is also its parent. */
    explicit GridCellDelegate(QListView* view) : QStyledItemDelegate(view), view_(view) {}
    /**
     * @brief The size of an item.
     * @param option The style options.
     * @param index The item.
     * @return The view's grid cell less a pixel each side, or the default size if no grid is set.
     */
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QSize grid = view_->gridSize();
        return grid.isValid() ? grid - QSize(2, 2) : QStyledItemDelegate::sizeHint(option, index);
    }

private:
    QListView* view_;
};

/** @brief A read-only two-column move list; it takes no focus, so arrow keys stay with the board. */
class MoveListView final : public QListView {
public:
    /** @brief Creates the view with its grid delegate. */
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
    /** @brief Sets the grid to half the viewport's width, so each row holds a White and a Black move. */
    void resizeEvent(QResizeEvent* e) override {
        QListView::resizeEvent(e);
        const int w = std::max(60, (viewport()->width() - 2) / 2);
        setGridSize(QSize(w, fontMetrics().height() + 8));
        doItemsLayout();  // the delegate's size hints follow the grid
    }
};
