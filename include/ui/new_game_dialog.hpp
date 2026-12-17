/**
 * @file new_game_dialog.hpp
 * @brief The New game dialog: side (White, Black, Random), time control
 *        (presets or custom), opponent and strength.
 *
 * It edits a chess::NewGameOptions; the logic (which engine plays) lives in
 * app/new_game.hpp, and the dialog shows plan_game's verdict before you
 * press Start.
 */
#pragma once

#include <QDialog>

#include "app/new_game.hpp"

class QButtonGroup;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;

/** @brief A modal dialog that edits a copy of the New game options; Start accepts it. */
class NewGameDialog : public QDialog {
    Q_OBJECT
public:
    /**
     * @brief Builds the dialog showing `options`.
     * @param options The options to start from (the last ones used).
     * @param stockfish_available Whether Stockfish can be chosen; if not, the
     *        dialog says our engine plays instead.
     * @param parent The Qt parent.
     */
    NewGameDialog(chess::NewGameOptions options, bool stockfish_available, QWidget* parent = nullptr);

    /** @brief The options as the dialog shows them now; read them after it is accepted. */
    chess::NewGameOptions options() const { return options_; }

private:
    /** @brief Copies the widgets' values into options_. */
    void readControls();
    /** @brief Updates the notes and the summary of what Start will do from options_, without echoing back into readControls(). */
    void refresh();

    chess::NewGameOptions options_;
    bool stockfish_available_;
    bool updating_ = false;  // refresh() is changing widgets: their signals are not user edits

    QButtonGroup* side_ = nullptr;
    QComboBox* time_ = nullptr;
    QDoubleSpinBox* minutes_ = nullptr;
    QSpinBox* increment_ = nullptr;
    QWidget* custom_time_ = nullptr;
    QLabel* speed_ = nullptr;
    QComboBox* engine_ = nullptr;
    QLabel* engine_note_ = nullptr;
    QComboBox* level_ = nullptr;
    QLabel* summary_ = nullptr;
};
