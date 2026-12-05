#pragma once
// The main window: board and evaluation bar on the left, three tabs on the
// right: Play (against Stockfish, with a coach), Lessons, and Position editor.
//
// Threading rule: engine callbacks arrive on engine threads. They never touch
// widgets; they post() a lambda to the UI thread, which checks a "generation"
// number so results for a game that was abandoned meanwhile are ignored.

#include <QMainWindow>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "app/coach.hpp"
#include "app/lesson.hpp"
#include "core/game.hpp"
#include "engine/engine.hpp"

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class BoardWidget;
class EvalBar;

struct Engines {
    std::unique_ptr<chess::IEngine> player;   // plays against you, at the chosen level
    std::unique_ptr<chess::IEngine> coach;    // analyses every position (full strength)
    std::unique_ptr<chess::IEngine> analyst;  // ranks all moves (MultiPV)
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(Engines engines, std::vector<chess::Lesson> lessons, QWidget* parent = nullptr);
    ~MainWindow() override;

    // Smoke-test hook (used by --screenshot): plays `moves` (UCI) as your moves,
    // optionally opens a tab or a lesson, then saves a picture of the window and quits.
    void runScript(QStringList moves, int tab, int lesson, bool rank, QString screenshot);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;  // clears hover hints when leaving the ranking

private:
    enum class Mode { Play, Lessons, Editor };

    // --- building the UI
    QWidget* buildPlayTab();
    QWidget* buildLessonsTab();
    QWidget* buildEditorTab();
    void onTabChanged(int index);
    Mode mode() const;

    // --- play
    void newGame();
    void startGame(const chess::Position& start, chess::Color me);
    void onBoardMove(chess::Move m);
    void playUserMove(chess::Move m);
    void requestEngineMove();
    void applyEngineMove(const std::string& uci);
    void takeBack();
    void hint();
    bool checkGameOver();
    bool myTurn() const;
    const chess::Position& shownPosition() const;
    void goTo(int position_index);  // index into game_.positions(); the last one means "live"
    int shownIndex() const;

    // --- coach and analysis
    void requestAnalysis(const std::string& fen, std::chrono::milliseconds time = std::chrono::milliseconds(700));
    void onAnalysis(const std::string& fen);
    void updateFeedback();
    void rankMoves();
    void clearRanking();

    // --- position editor
    void openEditor();
    void onEditorSquare(chess::Square s, Qt::MouseButton button);
    void refreshEditor();
    std::string editorFen() const;
    void playFromEditor();

    // --- lessons
    void showLessonList();
    void startLesson(int index);
    void lessonAutoPlay();
    void onLessonMove(chess::Move m);
    void lessonHint();
    void lessonComplete();
    void lessonPlayOn();

    // --- refreshing widgets from state
    void refreshBoard();
    void refreshMoveList();
    void refreshEval();
    void refreshControls();
    void setStatus(const QString& text);
    void setCoach(const QString& html);

    template <typename F>
    void post(F f);  // run f on the UI thread (callable from any thread)

    Engines engines_;
    std::vector<chess::Lesson> lessons_;

    // Play state
    struct PlyNote {
        std::string san;
        std::optional<chess::Feedback> feedback;  // set once both analyses are in (your moves only)
        std::string best_san;
    };
    chess::Game game_;
    std::vector<PlyNote> notes_;   // one per move in game_
    chess::Color me_ = chess::Color::White;
    bool over_ = false;
    bool engine_thinking_ = false;
    std::uint64_t generation_ = 0;  // bumped whenever pending engine moves become stale
    int view_ = -1;                 // -1: live position; otherwise the position index being reviewed
    int hint_step_ = 0;
    bool flipped_ = false;
    std::vector<chess::Square> hints_;

    // Analysis cache, keyed by FEN.
    std::unordered_map<std::string, chess::SearchResult> analysis_;
    std::unordered_set<std::string> analysis_requested_;
    std::string rank_fen_;

    // Editor state
    std::array<chess::Piece, 64> editor_board_{};
    std::optional<chess::Piece> editor_tool_;  // nullopt: eraser

    // Lesson state
    struct LessonState {
        int index = 0;
        chess::Game game;
        std::size_t step = 0;  // next move of the lesson line
        bool done = false;
        bool busy = false;
        int hint = 0;
    };
    std::optional<LessonState> lesson_;
    std::uint64_t lesson_generation_ = 0;

    // Widgets
    BoardWidget* board_ = nullptr;
    EvalBar* eval_bar_ = nullptr;
    QLabel* status_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    // play tab
    QComboBox* level_ = nullptr;
    QComboBox* color_ = nullptr;
    QCheckBox* coach_on_ = nullptr;
    QLabel* coach_ = nullptr;
    QTableWidget* moves_ = nullptr;
    QPushButton* take_back_ = nullptr;
    QPushButton* hint_ = nullptr;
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
