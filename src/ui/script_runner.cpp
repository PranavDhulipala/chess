/**
 * @file script_runner.cpp
 * @brief ScriptRunner: the --screenshot steps, each waiting for the engine or
 *        the language model, and the picture with any open dialog drawn over it.
 */
#include "ui/script_runner.hpp"

#include <QApplication>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QTabWidget>
#include <QTimer>

#include <algorithm>
#include <utility>

#include "core/notation.hpp"
#include "ui/main_window.hpp"
#include "ui/new_game_dialog.hpp"
#include "ui/plan_panel.hpp"
#include "ui/play_panel.hpp"
#include "ui/position_editor.hpp"
#include "ui/review_panel.hpp"
#include "ui/style.hpp"

using namespace chess;
using namespace std::chrono_literals;

ScriptRunner::ScriptRunner(MainWindow& window, Script script) : QObject(&window), w_(window), script_(std::move(script)) {
    if (!script_.theme.isEmpty()) {
        w_.settings_.theme = script_.theme.toStdString();
        w_.applySettings();
    }
    if (applyNewGameOptions()) w_.newGame();
    if (script_.new_game_dialog) w_.openNewGameDialog();
    // The language model may need to load first: give a strategy more time.
    give_up_at_ = std::chrono::steady_clock::now() + (script_.strategy.isEmpty() ? 90s : 300s);
    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &ScriptRunner::step);
    timer_->start(300);
}

// The New game options for this run (not saved: the window is scripted).
bool ScriptRunner::applyNewGameOptions() {
    NewGameOptions& options = w_.options_;
    bool changed = false;
    if (script_.opponent == "own" || script_.opponent == "stockfish") {
        options.engine = script_.opponent == "own" || !w_.engines_.player ? EngineKind::Own : EngineKind::Stockfish;
        changed = true;
    }
    if (!script_.time.isEmpty()) {
        options.time = script_.time == "-" ? std::nullopt : parse_time_control(script_.time.toStdString());
        changed = true;
    }
    if (!script_.side.isEmpty()) {
        options.side = script_.side == "black" ? Side::Black : script_.side == "random" ? Side::Random : Side::White;
        changed = true;
    }
    return changed;
}

void ScriptRunner::step() {
    const bool late = std::chrono::steady_clock::now() > give_up_at_;  // then skip the waiting: take the picture
    if (!late && playNextMove()) return;
    if (!late && w_.game_->state() == GameState::EngineThinking) return;
    if (script_.resign) resign();
    if (!late && setGoal()) return;
    if (strategyStep(late)) return;
    if (script_.rank) {
        w_.rankMoves(script_.good_moves);
        script_.rank = false;
    }
    if (script_.board_only) {
        w_.board_only_->setChecked(true);
        script_.board_only = false;
        return;  // let the layout settle before the picture
    }
    if (script_.tab >= 0) {
        w_.tabs_->setCurrentIndex(script_.tab);
        script_.tab = -1;
    }
    if (!script_.paste_image.isEmpty()) {
        w_.tabs_->setCurrentIndex(1);  // the Position editor
        w_.editor_->pasteImage(QImage(script_.paste_image));
        script_.paste_image.clear();
        return;
    }
    if (!script_.open_game.isEmpty()) {
        w_.openGame(script_.open_game);
        script_.open_game.clear();
        return;
    }
    if (script_.review) {
        if (!w_.review_->active() && w_.game_->state() == GameState::GameOver) w_.review_->start();
        if (!late && w_.review_->analysing()) return;
        script_.review = false;
        if (script_.review_at >= 0) w_.play_->goTo(script_.review_at);
        return;
    }
    if (!script_.review_link.isEmpty()) {
        if (auto* summary = w_.review_->findChild<QLabel*>()) emit summary->linkActivated(script_.review_link);
        script_.review_link.clear();
        return;
    }
    if (!late && !script_.review_moves.isEmpty()) {
        if (!w_.review_->movableColor()) return;  // the coach grades, or the engine answers
        const Position pos = w_.review_->boardPosition().value_or(w_.play_->shownPosition());
        if (const auto m = parse_uci(pos, script_.review_moves.takeFirst().toStdString())) w_.onBoardMove(*m);
        return;
    }
    // Done: wait a little for the coach to catch up, then take the picture.
    const auto now = std::chrono::steady_clock::now();
    if (!finish_at_) finish_at_ = now + 5s;
    if (now < *finish_at_) return;
    timer_->stop();
    saveScreenshot();
    QApplication::quit();
}

// The next of --moves, into the game when it is your turn.
bool ScriptRunner::playNextMove() {
    if (script_.moves.isEmpty()) return false;
    if (!w_.game_->my_turn()) return true;
    if (const auto m = parse_uci(w_.game_->game().position(), script_.moves.takeFirst().toStdString())) w_.game_->play(*m);
    return true;
}

void ScriptRunner::resign() {
    script_.resign = false;
    w_.game_->resign();
}

// --goal a1a5: the piece on a1 should reach a5; with --plan-engine the engine plays that side.
bool ScriptRunner::setGoal() {
    if (script_.goal.size() != 4) return false;
    const auto from = parse_square(script_.goal.left(2).toStdString());
    const auto to = parse_square(script_.goal.mid(2).toStdString());
    script_.goal.clear();
    if (from && to && w_.game_->set_goal(*from, *to)) {
        w_.plan_->refresh();
        if (script_.plan_engine) w_.setEnginePlays(w_.game_->game().position().at(*from).color, true);
    }
    return true;
}

// --strategy "white: line|black: line" [--apply [--plan-engine]] [--comment]: add the lines,
// click Plan, wait for it, hand the planned sides to the engine, ask how it
// goes, each waiting for the one before.
bool ScriptRunner::strategyStep(bool late) {
    PlanPanel& plan = *w_.plan_;
    if (!late && !script_.strategy.isEmpty()) {
        for (QString line : script_.strategy.split(QLatin1Char('|'))) {
            // "black: ..." goes in Black's list; a line without a side, in the side to move's.
            Color side = w_.game_->game().position().side_to_move();
            for (const Color c : {Color::White, Color::Black})
                if (const QString prefix = ui::colorName(c) + ':'; line.trimmed().startsWith(prefix, Qt::CaseInsensitive)) {
                    side = c;
                    line = line.trimmed().mid(prefix.size());
                }
            plan.addPlan(side, line);
        }
        script_.strategy.clear();
        if (std::exchange(script_.apply_strategy, false)) plan.applyPlans();
        else script_.plan_engine = false;
        return true;
    }
    if (!late && plan.planning()) return true;
    if (std::exchange(script_.plan_engine, false)) {
        for (const Color side : {Color::White, Color::Black})
            if (w_.game_->strategy(side)) w_.setEnginePlays(side, true);
        return true;
    }
    if (!late && w_.game_->state() == GameState::EngineThinking) return true;
    if (!late && script_.comment) {
        script_.comment = false;
        plan.askComment();
        return true;
    }
    return !late && plan.commenting();
}

void ScriptRunner::saveScreenshot() {
    QPixmap shot = w_.grab();
    // A dialog is its own window: draw it over the picture, centred.
    const auto overlay = [&shot](QWidget* window) {
        if (!window || !window->isVisible()) return;
        const QPixmap dialog = window->grab();
        QPainter painter(&shot);
        const QPoint at(std::max(0, (shot.width() - dialog.width()) / 2), std::max(0, (shot.height() - dialog.height()) / 2));
        painter.fillRect(QRect(at + QPoint(4, 4), dialog.size()), QColor(0, 0, 0, 60));  // a shadow
        painter.drawPixmap(at, dialog);
        painter.setPen(QColor(90, 90, 90));
        painter.drawRect(QRect(at, dialog.size()).adjusted(0, 0, -1, -1));
    };
    overlay(w_.new_game_dialog_);
    shot.save(script_.screenshot);
}
