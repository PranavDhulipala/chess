#pragma once
// The move list as a Qt model: one row per ply ("1. e4", "1… e5"), with the
// coach's grade as color and tooltip. Views (MoveListView) only display it.
//
// setNotes() is called with the controller's whole list after every change;
// it works out what changed and tells the views with the precise
// begin/end{Insert,Remove}Rows and dataChanged signals, so a view keeps its
// scroll position and selection instead of being reset every move.

#include <QAbstractListModel>

#include <vector>

#include "app/commands.hpp"

class MoveListModel final : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles { PlyRole = Qt::UserRole + 1, SanRole, GradeRole };

    explicit MoveListModel(QObject* parent = nullptr) : QAbstractListModel(parent) {}

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

    // The first move's number and whether Black made it (games from a FEN can start with Black).
    void setStart(int fullmove, bool black_first);
    void setNotes(const std::vector<chess::PlyNote>& notes);
    void setCurrentPly(int ply);  // highlighted row; -1: none
    void setShowGrades(bool on);

private:
    std::vector<chess::PlyNote> notes_;
    int fullmove_ = 1;
    bool black_first_ = false;
    int current_ = -1;
    bool show_grades_ = true;
};
