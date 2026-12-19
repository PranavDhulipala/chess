/**
 * @file main_window.hpp
 * @brief The main window: the board (with the evaluation bar and the clocks)
 *        on the left, tabs on the right.
 *
 * The window itself is the shell: it owns the engines, the controllers and
 * the board, and wires the tab panels to them. Each tab is its own class:
 *
 *   Play             PlayPanel       game buttons, who plays each side, coach, move list
 *                      PlanPanel     the Plan box: each side's plans in words
 *                      MoveRanking   Rank all moves, and Hint's good moves
 *   Position editor  PositionEditor
 *
 * A New game dialog picks the side, time control, opponent and strength. The
 * --screenshot smoke test is ScriptRunner.
 *
 * The window holds no game rules. It *binds* to Qt-free controllers (src/app),
 * above all the GameController: the game, its state machine, clocks, undo/redo.
 * Commands go down (button -> controller->play()), notifications come up
 * through the listener interfaces (GameListener here), always on the UI
 * thread: engine threads reach the controllers only through QtExecutor,
 * which queues to this window's thread. No engine thread ever touches a widget.
 *
 * One board serves every tab, so the window decides what it shows from the
 * open tab (mode()): the game or the editor's pieces.
 *
 * Putting it together:
 *
 *   SwitchableEngine      the GameController's one opponent: Stockfish or our
 *                         engine (PeSTO or NNUE)
 *   the language model    strategies in words, in PlanPanel
 */
#pragma once

#include <QMainWindow>
#include <QUrl>

#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "app/clock.hpp"
#include "app/game_controller.hpp"
#include "app/new_game.hpp"
#include "app/settings.hpp"
#include "app/switchable_engine.hpp"
#include "engine/engine.hpp"
#include "online/session.hpp"
#include "search/own_engine.hpp"
#include "ui/qt_executor.hpp"
#include "ui/qt_settings_store.hpp"

class QAction;
class QLabel;
class QSplitter;
class QTabWidget;
class QTimer;
class BoardWidget;
class EvalBar;
class NewGameDialog;
class PlanPanel;
class ReviewPanel;
class PlayPanel;
class PositionEditor;
class MoveRanking;
class OnlineGame;
struct Script;

/**
 * @brief The engines main() starts for the window, which takes ownership.
 *        `coach` and `analyst` must not be null; `player` may be.
 */
struct Engines {
    std::unique_ptr<chess::IEngine> player;   // Stockfish against you, at the chosen level; null: no Stockfish
    std::unique_ptr<chess::IEngine> coach;    // analyses every position (full strength)
    std::unique_ptr<chess::IEngine> analyst;  // ranks all moves (MultiPV)
    QString coach_name = QStringLiteral("Stockfish");  // what coach and analyst are, for messages
};

/**
 * @brief The app's one window: owns the engines, the GameController, the
 *        board and the tabs, and keeps the widgets in step with the game.
 * @note UI thread only, like every widget.
 */
class MainWindow : public QMainWindow, private chess::GameListener {
    Q_OBJECT
public:
    /**
     * @brief Builds the window and starts a game with the saved New game options.
     * @param engines The engines from main(); the window owns them from here on.
     * @param parent The Qt parent (none for the top-level window).
     */
    explicit MainWindow(Engines engines, QWidget* parent = nullptr);
    /** @brief Saves the window geometry, then stops the engines (joining their threads) before the controllers go. */
    ~MainWindow() override;

    /**
     * @brief Hands the window to a ScriptRunner for the --screenshot smoke test.
     * @param script What to do before the picture is taken.
     * @note From here on nothing the window does is saved in the settings.
     */
    void runScript(Script script);
    /**
     * @brief Chooses the opponent for this and later games, and starts a new game.
     * @param opponent "stockfish" or "own"; anything else is ignored. Without
     *        Stockfish, "stockfish" falls back to our engine.
     */
    void setOpponent(const QString& opponent);

    /**
     * @brief Where online games meet and what invite links point at.
     * @param broker The MQTT broker's WebSocket URL; empty keeps the default (EMQX's public broker).
     * @param page The page invite links open; empty keeps the default (the GitHub Pages build).
     */
    void setOnlineEndpoints(const QUrl& broker, const QString& page);
    /**
     * @brief Hosts an online game: it starts on the board at once.
     * @param setup Colours and time control.
     * @return The invite link to send.
     */
    QString hostOnline(const chess::online::GameSetup& setup);
    /**
     * @brief Joins a friend's online game; it appears once the host answers.
     * @param invite From the link the friend sent.
     */
    void joinOnline(const chess::online::Invite& invite);
    /**
     * @brief Reopens the online game this app hosted when it last closed, if
     *        it was still on: same room, same moves, the clocks as if it had
     *        stayed open. The friend's app catches up when it hears the host.
     * @return Whether there was one to reopen.
     */
    bool resumeOnline();
    /** @brief Test hook: the online game's state as JSON ("{}" if none). */
    std::string onlineStateJson() const;
    /** @brief Test hook: drops the online game's WebSocket as a network failure would. */
    void dropOnlineForTest();
    /**
     * @brief Test hook: plays a move as if dragged on the board.
     * @param uci The move ("e2e4").
     * @return False if it isn't legal or not the player's turn.
     */
    bool playUci(const std::string& uci);

protected:
    /** @brief Lays the board and the tabs out side by side, or one above the other when the window is taller than wide (a phone). */
    void resizeEvent(QResizeEvent* event) override;

private:
    friend class ScriptRunner;  // the --screenshot test driver
    /** @brief What the board shows: the game (Play tab) or the editor's pieces. */
    enum class Mode { Play, Editor };

    // --- GameListener (UI thread only)
    /** @brief The controller's state changed: redraw the board, the status and the Plan box. */
    void state_changed(chess::GameState from, chess::GameState to) override;
    /** @brief A move was played or taken back: follow it on the board, animating the engine's move. */
    void position_changed() override;
    /** @brief The coach's analysis of `fen` arrived: refresh the eval bar and the plan's cost if it is for them. */
    void analysis_ready(const std::string& fen) override;
    /** @brief The coach graded the move at `ply`: update the move list and, for the latest move, the Coach box. */
    void feedback_ready(std::size_t ply) override;
    /** @brief The engine answered a draw offer; `accepted` says how. */
    void draw_answered(bool accepted) override;
    /** @brief An engine failed; `what` is shown on the status line. */
    void engine_error(const std::string& what) override;
    /** @brief A plan was set, cleared or advanced: redraw the Plan box and the arrows. */
    void plan_changed() override;

    // --- building the window
    /** @brief Builds the left column: a clock, the eval bar and board, the other clock, the status line. */
    /** @brief Opens Play a friend. */
    void openOnlineDialog();
    /** @brief The online game is known: show it on the board, with the online rules. */
    void beginOnlineGame(chess::Color me);
    /** @brief Leaves the online game, if any (a new game against the engine replaces it), and forgets its save. */
    void leaveOnline();
    /** @brief Creates the online game and connects its signals; start() or resume() comes next. */
    void createOnline(chess::online::Role role, const chess::online::Invite& invite);
    /** @brief Host: writes the game to the settings, so a restart can reopen it. */
    void saveOnline();
    /** @brief Shows or hides the tabs and the evaluation bar, as View > Board only says. */
    void applyBoardOnly();
    QWidget* buildBoardColumn();
    /** @brief The Game, View and Engine menus. Built before the tabs, whose buttons the Game menu mirrors. */
    void buildMenus();
    /** @brief The Play and Position editor tabs, with the Plan box and the ranking. */
    void buildTabs();
    /** @brief Connects the Play tab's, the Plan box's and the ranking's signals to the window. */
    void connectPlayTab();
    /** @brief Connects the Position editor's signals to the window. */
    void connectOtherTabs();
    /** @brief The Left, Right, Home and End keys step through the game on the Play tab. */
    void addKeyboardNavigation();
    /** @brief What the board shows now, from the open tab. */
    Mode mode() const;
    /** @brief Switches the board between the game and the editor, and stops picking a goal. */
    void onTabChanged(int index);
    /** @brief A move made on the board: played in the game if the live position is shown, else ignored. */
    void onBoardMove(chess::Move m);
    /** @brief A square clicked in edit or pick mode: to the editor or the Plan box, by tab. */
    void onBoardSquare(chess::Square s, Qt::MouseButton button);
    /** @brief Turns the board (and the eval bar) around. */
    void flipBoard();

    // --- starting games
    /** @brief A new game from the start position with the current options (also the "Rematch" button). */
    void newGame();
    /** @brief Opens a fresh New game dialog; Start saves its options and starts a game. */
    void openNewGameDialog();
    /**
     * @brief A game from a position (the editor's "Play from here"), with the
     *        current options' engine, level and clock.
     * @param start The starting position.
     * @param me The side the user plays; nullopt for both sides, with no engine.
     */
    void startGame(const chess::Position& start, std::optional<chess::Color> me);
    /**
     * @brief What every new game shares: settings, opponent, a clean view, and the controller's new_game().
     * @param start The starting position.
     * @param me The side the user plays.
     */
    void beginGame(const chess::Position& start, chess::Color me);
    /**
     * @brief Resets what the board shows for a new or opened game.
     * @param start The game's starting position (numbers the move list).
     * @param me The user's side; the board is flipped for Black.
     * @param plies_shown The plies already on the board, so none of them is animated.
     */
    void resetView(const chess::Position& start, chess::Color me, std::size_t plies_shown);
    /** @brief Game > Save game…: writes the game as PGN (in the browser, downloads it). */
    void saveGame();
    /** @brief Game > Open game…: reads the PGN file at `path` and hands it to openPgn(). */
    void openGame(const QString& path);
    /**
     * @brief Opens a game from PGN text: reviews a finished game, or plays on
     *        from an unfinished one. Shows a message box if it can't be read.
     * @param pgn The file's bytes (the browser build uploads them).
     */
    void openPgn(const QByteArray& pgn);
    /** @brief Saves the New game options, unless the window is scripted. */
    void saveOptions();
    /**
     * @brief The engine the current game is against, per engine_kind_ and the settings.
     * @return Stockfish, or our engine, rebuilt first if it doesn't exist or its threads or evaluation changed.
     */
    chess::IEngine* localOpponent();
    /** @brief The opponent's name for messages: "Stockfish" or "Chess engine". */
    QString opponentName() const;
    /** @brief Updates the Play tab's line about the opponent (evaluation, threads, Stockfish found or not). */
    void refreshOpponentInfo();
    /** @brief Pushes the level and time control to the controller, and the board theme to the board and menu. */
    void applySettings();
    /** @brief Saves the app settings, unless the window is scripted. */
    void saveSettings();

    // --- playing
    /** @brief Pauses or resumes the game. */
    void togglePause();
    /** @brief Resigns after asking (a scripted window doesn't ask). */
    void resignGame();
    /** @brief Ranks the shown position's moves; with `good_only`, Hint's strong moves only. */
    void rankMoves(bool good_only);
    /** @brief The user takes over the engine's side and the engine takes theirs. */
    void switchSides();
    /** @brief Gives `side` to the engine (`engine` true) or to the user; refused outside the Play tab or by the controller. */
    void setEnginePlays(chess::Color side, bool engine);
    /** @brief Shows `html` in the Coach box. */
    void setCoach(const QString& html);

    // --- refreshing widgets from state
    /** @brief Redraws the board for the current mode: position, last move, movable side, hints, arrows; then eval, controls and clocks. */
    void refreshBoard();
    /** @brief Shows the shown position's score, asking the coach for it if it isn't known yet. */
    void refreshEval();
    /** @brief Enables the tab's buttons and the Game menu's actions for the current state. */
    void refreshControls();
    /** @brief The status line under the board. */
    void refreshStatus();
    /** @brief Shows or hides the clocks and paints them (the running one dark, red under 20 seconds). */
    void refreshClocks();

    // Declaration order is destruction order in reverse: the executor and
    // the controllers must outlive nothing that calls them. ~MainWindow
    // stops the engines (joining their threads) before anything else goes.
    Engines engines_;
    QtSettingsStore store_;
    chess::AppSettings settings_;
    chess::NewGameOptions options_;             // what the New game dialog picked
    std::mt19937 rng_{std::random_device{}()};  // random side
    chess::EngineKind engine_kind_ = chess::EngineKind::Stockfish;  // who plays the current game
    bool scripted_ = false;  // --screenshot: don't save settings
    QtExecutor executor_{this};
    chess::SteadyClock clock_source_;
    chess::SwitchableEngine player_;             // what the GameController plays against
    std::unique_ptr<chess::OwnEngine> own_;      // our engine, built on first use and when its settings change
    std::pair<int, bool> own_config_{0, false};  // threads, NNUE of own_
    std::string own_description_;
    std::unique_ptr<chess::GameController> game_;
    std::unique_ptr<OnlineGame> online_;  // a game against a friend, while one is on
    QUrl broker_;                         // empty: MqttTransport's default
    QString invite_page_;                 // empty: online::DefaultPageUrl

    // What the board shows (presentation, not game logic)
    bool flipped_ = false;
    std::vector<chess::Square> hints_;  // highlighted squares
    std::size_t shown_plies_ = 0;       // to animate only the move that was just added

    // Widgets
    BoardWidget* board_ = nullptr;
    EvalBar* eval_bar_ = nullptr;
    QLabel* clock_top_ = nullptr;
    QLabel* clock_bottom_ = nullptr;
    QLabel* status_ = nullptr;
    QTimer* clock_timer_ = nullptr;
    QSplitter* splitter_ = nullptr;  // the board column and the tabs
    QAction* board_only_ = nullptr;  // View > Board only
    QTabWidget* tabs_ = nullptr;
    PlayPanel* play_ = nullptr;
    PlanPanel* plan_ = nullptr;
    ReviewPanel* review_ = nullptr;
    MoveRanking* ranking_ = nullptr;
    PositionEditor* editor_ = nullptr;
    NewGameDialog* new_game_dialog_ = nullptr;
    // menus
    QAction* act_undo_ = nullptr;
    QAction* act_redo_ = nullptr;
    QAction* act_hint_ = nullptr;
    QAction* act_draw_ = nullptr;
    QAction* act_resign_ = nullptr;
    QAction* act_pause_ = nullptr;
    QAction* act_copy_invite_ = nullptr;
    std::vector<QAction*> theme_actions_;
};
