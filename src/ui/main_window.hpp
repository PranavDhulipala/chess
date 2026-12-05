#pragma once
// The main window: board and evaluation bar on the left, three tabs on the
// right: Play (against Stockfish, with a coach and clocks), Lessons, and
// Position editor.
//
// The window holds no game rules. It *binds* to two Qt-free controllers:
//   GameController   (src/app) - the game, its state machine, clocks, undo/redo
//   LessonController (src/app) - the lessons
// Commands go down (button -> controller->play()), notifications come up
// through the GameListener / LessonListener interfaces, always on the UI
// thread: engine threads reach the controllers only through QtExecutor,
// which queues to this window's thread. No engine thread ever touches a widget.

#include <QMainWindow>

#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/clock.hpp"
#include "app/game_controller.hpp"
#include "app/lesson.hpp"
#include "app/lesson_controller.hpp"
#include "app/settings.hpp"
#include "engine/engine.hpp"
#include "ui/qt_executor.hpp"
#include "ui/qt_settings_store.hpp"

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

struct Engines {
    std::unique_ptr<chess::IEngine> player;   // plays against you, at the chosen level
    std::unique_ptr<chess::IEngine> coach;    // analyses every position (full strength)
    std::unique_ptr<chess::IEngine> analyst;  // ranks all moves (MultiPV)
};

// What --screenshot asks the window to do before saving a picture of itself.
struct Script {
    QStringList moves;     // UCI, played as your moves
    int tab = -1;
    int lesson = -1;
    bool rank = false;
    int clock = -1;        // index into chess::time_control_options()
    QString theme;
    QString screenshot;
};

class MainWindow : public QMainWindow, private chess::GameListener, private chess::LessonListener {
    Q_OBJECT
public:
    MainWindow(Engines engines, std::vector<chess::Lesson> lessons, QWidget* parent = nullptr);
    ~MainWindow() override;

    void runScript(Script script);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;  // clears hover hints when leaving the ranking

private:
    enum class Mode { Play, Lessons, Editor };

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

    // --- building the UI
    void buildMenus();
    QWidget* buildPlayTab();
    QWidget* buildLessonsTab();
    QWidget* buildEditorTab();
    void onTabChanged(int index);
    Mode mode() const;

    // --- play
    void newGame();
    void startGame(const chess::Position& start, chess::Color me);
    void onBoardMove(chess::Move m);
    void togglePause();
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
    void setCoach(const QString& html);

    // Declaration order is destruction order in reverse: the executor and
    // the controllers must outlive nothing that calls them. ~MainWindow
    // stops the engines (joining their threads) before anything else goes.
    Engines engines_;
    QtSettingsStore store_;
    chess::AppSettings settings_;
    bool scripted_ = false;          // --screenshot: don't save settings
    QtExecutor executor_{this};
    chess::SteadyClock clock_source_;
    std::unique_ptr<chess::GameController> game_;
    std::unique_ptr<chess::LessonController> lesson_;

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
    // play tab
    QComboBox* level_ = nullptr;
    QComboBox* color_ = nullptr;
    QComboBox* time_control_ = nullptr;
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
