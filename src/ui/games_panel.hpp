#pragma once
// The "Games" tab: a thin Qt view over GamesController (src/app). It lists
// the stored games and imports/exports PGN; opening a game is the window's
// job (it replays it with GameController::review()), so it only emits
// openRequested().
//
// Built only when chess_storage (SQLite) is (CHESSCPP_HAS_GAMES_DB).

#include <QWidget>

#include "app/games_controller.hpp"

class QLabel;
class QPushButton;
class QTreeWidget;

class GamesPanel final : public QWidget {
    Q_OBJECT
public:
    GamesPanel(chess::GamesController& games, QString location, QWidget* parent = nullptr);

    void refresh();
    int count() const;

signals:
    void openRequested(qint64 id);

private:
    void importPgn();
    void exportPgn(bool all);
    qint64 selectedId() const;

    chess::GamesController& games_;
    QString location_;
    QTreeWidget* list_ = nullptr;
    QLabel* info_ = nullptr;
    QPushButton* open_ = nullptr;
    QPushButton* export_one_ = nullptr;
};
