#pragma once
// The Practice tab (track 13): practice scenarios against the engine
// (chess::PracticeController) and the timed puzzle run (chess::PuzzleRun).
//
// Like the rest of the window it holds no rules: it binds the two Qt-free
// models to widgets. The board belongs to the main window, so the panel
// says what the board should show (position(), movableColor(), ...) and
// emits boardChanged(); the window routes board moves back with play().
//
//   pages:  0 list (scenarios by category, puzzle run start)
//           1 one scenario: goal, progress, verdict, Hint / Retry / Next
//           2 puzzle run: time, score, streak, strikes

#include <QWidget>

#include <memory>
#include <optional>
#include <vector>

#include "app/clock.hpp"
#include "app/lesson.hpp"
#include "app/practice.hpp"
#include "app/practice_view.hpp"
#include "app/puzzle_run.hpp"

class QLabel;
class QPushButton;
class QSettings;
class QSpinBox;
class QStackedWidget;
class QTreeWidget;

class PracticePanel : public QWidget, private chess::PracticeListener {
    Q_OBJECT
public:
    PracticePanel(std::vector<chess::Scenario> scenarios, std::vector<chess::Lesson> puzzles, chess::IEngine& engine,
                  chess::Executor& executor, const chess::ClockSource& clock, QSettings& settings, QWidget* parent = nullptr);
    ~PracticePanel() override;

    void setScripted(bool on) { scripted_ = on; }  // --screenshot: don't record progress

    // --- what the board shows while this tab is open
    const chess::Position& position() const;
    std::optional<chess::Move> lastMove() const;
    std::optional<chess::Color> movableColor() const;
    chess::Color orientation() const;
    const std::vector<chess::Square>& hints() const { return hints_; }
    QString status() const;

    // --- commands
    void play(const chess::Move& m);  // a move made on the board
    void hint();
    bool startScenario(const QString& id);
    void startPuzzleRun(int minutes);
    void showList();
    void tick();  // called often: the puzzle run's clock
    bool scenarioActive() const { return controller_->active(); }
    bool runActive() const { return run_ && run_->started(); }
    bool busy() const { return controller_->busy(); }  // the scenario's opponent is thinking

signals:
    void boardChanged(bool animate_last_move);

private:
    // --- PracticeListener (UI thread)
    void practice_changed() override;
    void practice_finished(chess::GoalStatus s, const std::string& reason) override;
    void practice_error(const std::string& message) override;

    void startScenarioAt(std::size_t index);
    void fillList();
    void refreshScenario();
    void refreshRun();

    std::vector<chess::Scenario> scenarios_;
    std::vector<chess::Lesson> puzzles_;
    const chess::ClockSource& clock_;
    QSettings& settings_;
    bool scripted_ = false;
    std::unique_ptr<chess::PracticeController> controller_;
    std::optional<std::size_t> index_;  // the scenario being played
    std::size_t shown_plies_ = 0;       // to animate the opponent's reply
    std::vector<chess::Square> hints_;

    std::unique_ptr<chess::PuzzleRun> run_;
    chess::PuzzleRunScore score_;
    bool run_over_shown_ = false;
    chess::Position idle_position_;

    // widgets
    QStackedWidget* pages_ = nullptr;
    QTreeWidget* list_ = nullptr;
    QSpinBox* run_minutes_ = nullptr;
    QLabel* run_best_ = nullptr;
    QLabel* category_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* text_ = nullptr;
    QLabel* goal_ = nullptr;
    QLabel* progress_ = nullptr;
    QLabel* verdict_ = nullptr;
    QPushButton* next_ = nullptr;
    QLabel* run_time_ = nullptr;
    QLabel* run_score_ = nullptr;
    QLabel* run_streak_ = nullptr;
    QLabel* run_strikes_ = nullptr;
    QLabel* run_puzzle_ = nullptr;
    QLabel* run_message_ = nullptr;
};
