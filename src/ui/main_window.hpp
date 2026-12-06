#pragma once
// The main window: board and evaluation bar on the left, tabs on the right:
// Play (against Stockfish, our own engine or someone online, with a coach
// and clocks), Lessons, Position editor, Games (the game database) and
// Practice (track 13: scenarios and the puzzle run). A New game dialog picks
// the variant, side, time control, opponent and handicap (track 13).
//
// The window holds no game rules. It *binds* to two Qt-free controllers:
//   GameController   (src/app) - the game, its state machine, clocks, undo/redo
//   LessonController (src/app) - the lessons
// Commands go down (button -> controller->play()), notifications come up
// through the GameListener / LessonListener interfaces, always on the UI
// thread: engine threads reach the controllers only through QtExecutor,
// which queues to this window's thread. No engine thread ever touches a widget.
//
// Putting it together (optional parts, each compiled in only if its library
// was built):
//   SwitchableEngine      the GameController's one opponent: Stockfish, our
//                         engine (track 9, NNUE from track 10) or online
//   OnlineGameController  (CHESSCPP_HAS_ONLINE, track 8) + OnlineDialog
//   GamesController       (CHESSCPP_HAS_GAMES_DB, track 12) + GamesPanel,
//                         GameAutosaver, and CachingEngine for the coach
//   VariantRouter         (track 13) coach, analyst and practice opponent:
//                         Stockfish where it plays the variant, else our engine
//   PracticePanel         (track 13) PracticeController + PuzzleRun

#include <QMainWindow>

#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "app/clock.hpp"
#include "app/game_controller.hpp"
#include "app/lesson.hpp"
#include "app/lesson_controller.hpp"
#include "app/new_game.hpp"
#include "app/settings.hpp"
#include "app/switchable_engine.hpp"
#include "app/variant_router.hpp"
#include "engine/engine.hpp"
#include "search/own_engine.hpp"
#include "ui/qt_executor.hpp"
#include "ui/qt_settings_store.hpp"
#ifdef CHESSCPP_HAS_GAMES_DB
#include "app/games_controller.hpp"
class GamesPanel;
#endif
#ifdef CHESSCPP_HAS_ONLINE
#include "app/online_game_controller.hpp"
class OnlineDialog;
#endif

class QAction;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListView;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QTimer;
class QTreeWidget;
class BoardWidget;
class EvalBar;
class MoveListModel;
class NewGameDialog;
class PlayerBar;
class PracticePanel;

struct Engines {
    std::unique_ptr<chess::IEngine> player;   // Stockfish against you, at the chosen level; null: no Stockfish
    std::unique_ptr<chess::IEngine> coach;    // analyses every position (full strength)
    std::unique_ptr<chess::IEngine> analyst;  // ranks all moves (MultiPV)
    QString coach_name = QStringLiteral("Stockfish");  // what coach and analyst are, for messages
};

// What --screenshot asks the window to do before saving a picture of itself.
struct Script {
    QStringList moves;     // UCI, played as your moves
    int tab = -1;
    int lesson = -1;
    bool rank = false;
    int clock = -1;        // index into chess::time_control_options()
    QString theme;
    QString opponent;          // "own", "stockfish" or "online" (opens the online dialog)
    bool resign = false;       // resign after the moves (the game is then saved)
    bool open_game = false;    // open the newest saved game for replay
    QString online_server;     // host:port: connect from the online dialog
    QString online_user;
    QString online_password;
    QString online_challenge;  // challenge this user ("*": any opponent)
    // Track 13: the New game options for this run (not saved), and the new screens.
    QString variant;           // "crazyhouse", "chess960", "koth", ...
    int chess960 = -1;         // Chess960 start position number
    QString side;              // "white", "black", "random"
    QString take_over;         // "white" or "black": after the moves, "Play from here" as that side
    QString handicap;          // "knight", "rook", "queen", "two-pieces", "pawn-and-move"
    QString time;              // "3+2", or "-" for untimed
    bool new_game_dialog = false;  // open the New game dialog
    QString practice;          // a scenario id: open it on the Practice tab (--moves are played into it)
    int puzzle_run = -1;       // minutes: start a puzzle run (--moves are played into it)
    QString screenshot;
};

class MainWindow : public QMainWindow,
                   private chess::GameListener,
                   private chess::LessonListener
#ifdef CHESSCPP_HAS_ONLINE
    ,
                   private chess::OnlineListener
#endif
{
    Q_OBJECT
public:
    MainWindow(Engines engines, std::vector<chess::Lesson> lessons, QWidget* parent = nullptr);
    ~MainWindow() override;

    void runScript(Script script);
    // "stockfish" or "own": the opponent from the next game (and starts one); "online": the online dialog.
    void setOpponent(const QString& opponent);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;  // clears hover hints when leaving the ranking

private:
    enum class Mode { Play, Lessons, Editor, Practice };

    // --- GameListener (UI thread only)
    void state_changed(chess::GameState from, chess::GameState to) override;
    void position_changed() override;
    void analysis_ready(const std::string& fen) override;
    void feedback_ready(std::size_t ply) override;
    void hint_ready(const chess::Hint& h) override;
    void draw_answered(bool accepted) override;
    void engine_error(const std::string& what) override;
    // --- LessonListener
    void lesson_changed() override;
    void lesson_completed(const chess::Lesson& l) override;
#ifdef CHESSCPP_HAS_ONLINE
    // --- OnlineListener
    void online_state_changed(chess::OnlineState s) override;
    void online_game_starting() override;
    void online_game_over(const std::string& result, const std::string& reason) override;
    void openOnline();
#endif
#ifdef CHESSCPP_HAS_GAMES_DB
    void openStoredGame(qint64 id);
    void openGamesDatabase();
#endif

    // --- building the UI
    void buildMenus();
    QWidget* buildPlayTab();
    QWidget* buildLessonsTab();
    QWidget* buildEditorTab();
    void onTabChanged(int index);
    Mode mode() const;

    // --- play
    void newGame();                    // a new game with the current options (the "Rematch" button)
    void openNewGameDialog();
    void startSetup(const chess::GameSetup& setup);  // a game planned by chess::plan_game
    // A game from a position (a lesson, the editor): the current options' engine, level and clock.
    void startGame(const chess::Position& start, chess::Color me);
    // `history`: continue that game (its start and moves) instead of starting from `start`.
    void beginGame(const chess::Position& start, chess::Color me, const chess::Game* history = nullptr);
    void playFromHere();  // continue the shown position of this game, as the side picked in play_as_
    void saveOptions();
    void onBoardMove(chess::Move m);
    void togglePause();
    void resignGame();
    chess::IEngine* localOpponent();  // per settings_; builds our engine if needed
    QString opponentName() const;
    void refreshOpponentInfo();
    bool leaveOnlineGame();           // false: the user wants to stay in it
    const chess::Position& shownPosition() const;
    void goTo(int position_index);  // index into game().positions(); the last one means "live"
    int shownIndex() const;
    void applySettings();           // AppSettings -> controller settings, theme
    void saveSettings();

    // --- coach and analysis
    void rankMoves();
    void clearRanking();
    void showFeedback(std::size_t ply);

    // --- position editor
    void openEditor();
    void onEditorSquare(chess::Square s, Qt::MouseButton button);
    void refreshEditor();
    std::string editorFen() const;
    void playFromEditor();

    // --- lessons
    void showLessonList();
    void startLesson(int index);
    void onLessonMove(chess::Move m);
    void lessonHint();
    void lessonPlayOn();

    // --- refreshing widgets from state
    void refreshBoard();
    void refreshEval();
    void refreshControls();
    void refreshStatus();
    void refreshClocks();
    void refreshPlayerBars(const chess::Position* pos, std::optional<chess::Color> movable);
    void setCoach(const QString& html);

    // Declaration order is destruction order in reverse: the executor and
    // the controllers must outlive nothing that calls them. ~MainWindow
    // stops the engines (joining their threads) before anything else goes.
    Engines engines_;
    QtSettingsStore store_;
    chess::AppSettings settings_;
    chess::NewGameOptions options_;                 // what the New game dialog picked (track 13)
    std::mt19937 rng_{std::random_device{}()};      // random side, random Chess960 position
    chess::EngineKind engine_kind_ = chess::EngineKind::Stockfish;  // who plays the current game
    // Track 13: our engine where Stockfish can't play the variant (coach and
    // analyst share one; the practice opponent has its own), behind routers.
    std::unique_ptr<chess::OwnEngine> variant_coach_;
    std::unique_ptr<chess::OwnEngine> practice_own_;
    std::unique_ptr<chess::VariantRouter> coach_router_;
    std::unique_ptr<chess::VariantRouter> analyst_router_;
    std::unique_ptr<chess::VariantRouter> practice_router_;
    bool scripted_ = false;          // --screenshot: don't save settings
    QtExecutor executor_{this};
    chess::SteadyClock clock_source_;
    chess::SwitchableEngine player_;             // what the GameController plays against
    std::unique_ptr<chess::OwnEngine> own_;      // our engine, built on first use and when its settings change
    std::pair<int, bool> own_config_{0, false};  // threads, NNUE of own_
    std::string own_description_;
    bool online_game_ = false;                   // the current game is an online one
#ifdef CHESSCPP_HAS_GAMES_DB
    std::unique_ptr<chess::GamesController> games_db_;
    std::unique_ptr<chess::GameAutosaver> autosaver_;
    std::unique_ptr<chess::storage::GameRepository> cache_repo_;  // its own connection: used from engine threads
    std::unique_ptr<chess::storage::AnalysisCache> cache_;
    std::unique_ptr<chess::CachingEngine> caching_coach_;
    GamesPanel* games_panel_ = nullptr;
    QString games_path_;
#endif
    std::unique_ptr<chess::GameController> game_;
    std::unique_ptr<chess::LessonController> lesson_;
#ifdef CHESSCPP_HAS_ONLINE
    std::unique_ptr<chess::OnlineGameController> online_;
    OnlineDialog* online_dialog_ = nullptr;
#endif

    // Presentation state (not game logic)
    int view_ = -1;                  // -1: live position; otherwise the position index being reviewed
    bool flipped_ = false;
    std::vector<chess::Square> hints_;
    std::string rank_fen_;
    std::size_t shown_plies_ = 0;    // to animate only the move that was just added
    std::size_t lesson_plies_ = 0;

    // Editor state
    std::array<chess::Piece, 64> editor_board_{};
    std::optional<chess::Piece> editor_tool_;  // nullopt: eraser

    // Widgets
    BoardWidget* board_ = nullptr;
    EvalBar* eval_bar_ = nullptr;
    PlayerBar* bar_top_ = nullptr;     // pockets, check counters (track 13)
    PlayerBar* bar_bottom_ = nullptr;
    PracticePanel* practice_ = nullptr;
    QWidget* editor_tab_ = nullptr;
    NewGameDialog* new_game_dialog_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* clock_top_ = nullptr;
    QLabel* clock_bottom_ = nullptr;
    QTimer* clock_timer_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    // menus
    QAction* act_undo_ = nullptr;
    QAction* act_redo_ = nullptr;
    QAction* act_hint_ = nullptr;
    QAction* act_draw_ = nullptr;
    QAction* act_resign_ = nullptr;
    QAction* act_pause_ = nullptr;
    std::vector<QAction*> theme_actions_;
    std::vector<QAction*> thread_actions_;
    QAction* act_nnue_ = nullptr;
    // play tab
    QLabel* game_summary_ = nullptr;   // what the current game is (track 13)
    QLabel* opponent_info_ = nullptr;
    QCheckBox* coach_on_ = nullptr;
    QLabel* coach_ = nullptr;
    MoveListModel* move_model_ = nullptr;
    QListView* moves_ = nullptr;
    QPushButton* take_back_ = nullptr;
    QPushButton* redo_ = nullptr;
    QPushButton* hint_ = nullptr;
    QPushButton* draw_ = nullptr;
    QPushButton* resign_ = nullptr;
    QPushButton* pause_ = nullptr;
    QPushButton* rank_button_ = nullptr;
    QLabel* rank_info_ = nullptr;
    QTreeWidget* rank_ = nullptr;
    QPushButton* nav_first_ = nullptr;
    QPushButton* nav_prev_ = nullptr;
    QPushButton* nav_next_ = nullptr;
    QPushButton* nav_last_ = nullptr;
    QComboBox* play_as_ = nullptr;
    QPushButton* play_here_ = nullptr;
    // lessons tab
    QStackedWidget* lesson_pages_ = nullptr;
    QTreeWidget* lesson_list_ = nullptr;
    QLabel* lesson_category_ = nullptr;
    QLabel* lesson_title_ = nullptr;
    QLabel* lesson_text_ = nullptr;
    QLabel* lesson_message_ = nullptr;
    QPushButton* lesson_next_ = nullptr;
    QPushButton* lesson_play_on_ = nullptr;
    // editor tab
    QButtonGroup* palette_ = nullptr;
    QComboBox* editor_side_ = nullptr;
    std::array<QCheckBox*, 4> editor_castling_{};
    QLineEdit* editor_fen_ = nullptr;
    QLabel* editor_status_ = nullptr;
    QComboBox* editor_me_ = nullptr;
    QPushButton* editor_play_ = nullptr;
};
