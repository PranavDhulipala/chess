/**
 * @file script_runner.hpp
 * @brief The headless smoke test: `Chess --screenshot out.png [options]`
 *        (see main.cpp for every flag).
 *
 * The ScriptRunner drives the window the way a person would (plays the
 * moves, sets a plan, opens a tab, ...), one step every 300 ms, waiting while
 * the engine or the language model is busy; then it saves a picture of the
 * window and quits the app. Nothing it does is saved in the settings. With
 * QT_QPA_PLATFORM=offscreen it needs no screen.
 *
 * It reaches into MainWindow (a friend) because it is a test driver: the
 * window has no public API for "play this move" and shouldn't need one.
 */
#pragma once

#include <QObject>
#include <QStringList>

#include <chrono>
#include <optional>

class MainWindow;
class QTimer;

/** @brief What --screenshot asks the window to do before saving a picture of itself. Empty fields do nothing. */
struct Script {
    QStringList moves;  // UCI, played as your moves
    int tab = -1;       // the tab to open last (0 Play, 1 Position editor); -1 leaves it
    bool rank = false;  // Rank all moves on the position shown
    bool good_moves = false;      // with rank: only the strong moves, as Hint (H) shows them
    QString goal;                 // a plan after the moves: piece square + target, "a1a5"
    bool plan_engine = false;     // and the engine plays that side (follows the plan)
    QString strategy;             // plan lines, "|" between them: "black: only knights" (no side: the side to move)
    bool apply_strategy = false;  // and click Plan
    bool comment = false;         // then ask "How's it going?"
    QString theme;             // a board theme name, as in the View menu
    QString opponent;          // "own" or "stockfish"
    bool resign = false;       // resign after the moves
    QString open_game;         // a PGN file to open (Game > Open game…)
    bool review = false;       // then Game review, waiting for every move to be graded
    int review_at = -1;        // and show position N of the game (0 = the start)
    QString review_link;       // then click this link in the review's summary ("c13": Black's mistakes)
    QStringList review_moves;  // then play these moves on the board, each when it is your turn
    // The New game options for this run (not saved).
    QString side;                  // "white", "black", "random"
    QString time;                  // "3+2", or "-" for untimed
    bool new_game_dialog = false;  // open the New game dialog
    bool board_only = false;       // View > Board only
    QString paste_image;           // a picture file read into the Position editor, as Paste image does
    QString screenshot;            // where to save the picture (PNG)
};

/**
 * @brief Plays a Script on the window step by step, then saves the
 *        screenshot and quits the application.
 * @note Gives up waiting after 90 s (300 s with a strategy in words, as the
 *       model may have to load) and takes the picture anyway, so a smoke test never hangs.
 */
class ScriptRunner final : public QObject {
public:
    /**
     * @brief Applies the theme and New game options and starts stepping at once.
     * @param window The window to drive; the runner is its child, so it lives as long as the window.
     * @param script What to do.
     */
    ScriptRunner(MainWindow& window, Script script);

private:
    /**
     * @brief Puts --opponent, --time and --side into the window's New game options (not saved).
     * @return True if any was given: start a game with them.
     */
    bool applyNewGameOptions();
    /** @brief Runs every 300 ms: does the next thing to do, or else (after 5 s for the coach to catch up) the screenshot. */
    void step();

    // Each returns true when it used this step (or must wait for the next one).
    /**
     * @brief Plays the next of --moves when it is the user's turn.
     * @return True while moves remain (it waits for the user's turn).
     */
    bool playNextMove();
    /**
     * @brief --goal: sets the plan, and with --plan-engine hands that side to the engine.
     * @return True if there was a goal to set, even if the controller refused it.
     */
    bool setGoal();
    /**
     * @brief --strategy, --apply, --plan-engine and --comment: adds the lines,
     *        clicks Plan, hands the planned sides to the engine, asks how it
     *        goes, each waiting for the one before.
     * @param late The time is up: stop waiting.
     * @return True if this step was used or must wait.
     */
    bool strategyStep(bool late);
    /** @brief --resign: resigns the game, once. */
    void resign();

    /** @brief Grabs the window, with the New game dialog drawn over it if open, and saves it to script_.screenshot. */
    void saveScreenshot();

    MainWindow& w_;
    Script script_;
    QTimer* timer_ = nullptr;
    std::chrono::steady_clock::time_point give_up_at_;        // never hang a smoke test
    std::optional<std::chrono::steady_clock::time_point> finish_at_;  // when to take the picture
};
