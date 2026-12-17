/**
 * @file move_list_model.hpp
 * @brief The move list as a Qt model: one row per ply ("1. e4", "1… e5"),
 *        with the coach's grade as colour and tooltip.
 *
 * Views (MoveListView) only display it. setNotes() is called with the
 * controller's whole list after every change; it works out what changed and
 * tells the views with the precise begin/end{Insert,Remove}Rows and
 * dataChanged signals, so a view keeps its scroll position and selection
 * instead of being reset every move.
 */
#pragma once

#include <QAbstractListModel>

#include <vector>

#include "app/commands.hpp"

/** @brief A flat list model of the game's plies, numbered and optionally graded. */
class MoveListModel final : public QAbstractListModel {
    Q_OBJECT
public:
    /** @brief The extra data role, besides display, colour and tooltip: the row's ply from 0 (int). */
    enum Roles { PlyRole = Qt::UserRole + 1 };

    /** @brief Creates an empty list starting at move 1 with White. */
    explicit MoveListModel(QObject* parent = nullptr) : QAbstractListModel(parent) {}

    /**
     * @brief The number of plies.
     * @param parent Must be invalid: the list has no children.
     * @return The number of rows.
     */
    int rowCount(const QModelIndex& parent = {}) const override;
    /**
     * @brief One row's data.
     * @param index The row.
     * @param role Qt::DisplayRole ("12. Nf3  !"), Qt::ForegroundRole and
     *        Qt::ToolTipRole (from the grade), Qt::BackgroundRole (the current
     *        ply), or one of Roles.
     * @return The value, or an invalid QVariant for other roles and rows.
     */
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

    /**
     * @brief Sets how the first move is numbered (games from a FEN can start
     *        with Black).
     * @param fullmove The first move's number.
     * @param black_first Whether Black made the first move.
     * @note A real change resets the model and clears the list and the current ply.
     */
    void setStart(int fullmove, bool black_first);
    /**
     * @brief Replaces the list with the controller's, signalling only the rows that changed.
     * @param notes Every ply of the game so far.
     */
    void setNotes(const std::vector<chess::PlyNote>& notes);
    /** @brief Highlights the row of `ply`; -1 highlights none. */
    void setCurrentPly(int ply);
    /** @brief Shows or hides the coach's grades (symbol, colour, tooltip). */
    void setShowGrades(bool on);

private:
    std::vector<chess::PlyNote> notes_;
    int fullmove_ = 1;
    bool black_first_ = false;
    int current_ = -1;
    bool show_grades_ = true;
};
