#pragma once
// The New game dialog (track 13): variant (with a Chess960 number), side
// (White, Black, Random), time control (presets or custom), opponent and
// strength, and a handicap editor: a preset, or click the computer's pieces
// off a small board. It edits a chess::NewGameOptions; the logic (which engine
// can play it, what the start position is) lives in app/new_game.hpp, and the
// dialog shows plan_game's verdict before you press Start.

#include <QDialog>

#include "app/new_game.hpp"

class QButtonGroup;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QPushButton;
class QSpinBox;
class BoardWidget;

class NewGameDialog : public QDialog {
    Q_OBJECT
public:
    NewGameDialog(chess::NewGameOptions options, bool stockfish_available, QWidget* parent = nullptr);

    chess::NewGameOptions options() const { return options_; }

private:
    void readControls();   // widgets -> options_
    void refresh();        // options_ -> notes, handicap board, summary
    chess::Color giver() const;

    chess::NewGameOptions options_;
    chess::HandicapDraft draft_;
    bool stockfish_available_;
    bool updating_ = false;

    QComboBox* variant_ = nullptr;
    QLabel* variant_info_ = nullptr;
    QSpinBox* chess960_ = nullptr;
    QLabel* chess960_label_ = nullptr;
    QButtonGroup* side_ = nullptr;
    QComboBox* time_ = nullptr;
    QDoubleSpinBox* minutes_ = nullptr;
    QSpinBox* increment_ = nullptr;
    QWidget* custom_time_ = nullptr;
    QLabel* speed_ = nullptr;
    QComboBox* engine_ = nullptr;
    QLabel* engine_note_ = nullptr;
    QComboBox* level_ = nullptr;
    QGroupBox* handicap_box_ = nullptr;
    QComboBox* handicap_ = nullptr;
    BoardWidget* handicap_board_ = nullptr;
    QLabel* handicap_info_ = nullptr;
    QLabel* summary_ = nullptr;
    QPushButton* start_ = nullptr;
};
