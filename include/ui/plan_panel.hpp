/**
 * @file plan_panel.hpp
 * @brief The Plan box on the Play tab: strategies in words for either side,
 *        even ones the engine would never play.
 *
 * Whoever plays that side follows it: the engine, or you, with the next step
 * shown here and as an arrow on the board.
 *
 *   White / Black   each side's plan lines, each with × to delete it
 *   the text box, For: White/Black, Speak (voice), Add
 *                   -> the line goes in that side's list, not yet in play
 *   Plan            the model turns each changed side's lines into rules,
 *                   the board checks them and they are set (the game waits
 *                   meanwhile); a side with no lines left has its plan lifted
 *   Clear all       deletes every line and lifts both plans
 *   How's it going? the model comments on the strategy so far
 *
 * The plans themselves live in the GameController (set_strategy); this box
 * keeps the lines you typed, shows the plans and their next step, and
 * announces changes with signals. The lines outlive a game: after New game
 * they wait for Plan again.
 */
#pragma once

#include <QGroupBox>
#include <QStringList>

#include <array>
#include <memory>
#include <optional>
#include <vector>

#include "app/executor.hpp"
#include "app/game_controller.hpp"
#include "engine/engine.hpp"
#include "ui/board_widget.hpp"
#include "llm/judge.hpp"
#include "llm/planner.hpp"
class OllamaModel;
class VoiceInput;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

/**
 * @brief The Plan box: keeps each side's plan lines, turns them into
 *        strategies on the GameController, and shows both sides' plans and
 *        the next step.
 * @note UI thread only. It owns the language model (OllamaModel), the
 *       planner and the judge, and installs the judge on the controller for
 *       its lifetime.
 */
class PlanPanel final : public QGroupBox {
    Q_OBJECT
public:
    /**
     * @brief Builds the box and its language model.
     * @param game The controller whose plans it shows and sets; must outlive this.
     * @param analyst Prices a plan when it is made; must outlive this.
     * @param executor Carries the analyst's answers to the UI thread.
     * @param parent The Qt parent.
     */
    PlanPanel(chess::GameController& game, chess::IEngine& analyst, chess::Executor& executor, QWidget* parent = nullptr);
    /** @brief Removes the judge from the controller; the model's answers still in flight are dropped, not delivered. */
    ~PlanPanel() override;

    /** @brief Redraws the lists, both sides' plans, where they stand, and the next step. */
    void refresh();
    /**
     * @brief Hides the panel for a game against a person: plans steer the engine.
     * @param online True while an online game is on.
     */
    void setOnline(bool online);
    /** @brief Enables the buttons for the game's state; `usable` is false while the Play tab isn't open. */
    void refreshControls(bool usable);
    /**
     * @brief The plan's arrow for the board.
     * @return The next step for the side to move, a legal move; none without one.
     */
    std::vector<BoardWidget::Arrow> arrows() const;

    // --- Also driven by the --screenshot script
    /**
     * @brief Add: puts a line in a side's list; it is in play after Plan.
     * @param side Whose list (Add uses the side picked in For:).
     * @param words The plan in words; blank adds nothing.
     */
    void addPlan(chess::Color side, const QString& words);
    /** @brief Plan: plans every side whose lines changed since its plan was set, then sets them. */
    void applyPlans();
    /** @brief Whether the model is still working on a plan (any side). */
    bool planning() const;
    /** @brief How's it going?: asks the model to comment on a side's strategy so far. */
    void askComment();
    /** @brief Whether a comment is being written. */
    bool commenting() const { return commenting_; }

signals:
    /** @brief Something for the Coach box; `html` is rich text. */
    void coachMessage(const QString& html);
    /** @brief A plan was set or lifted: redraw the board's arrows. */
    void planChanged();

private:
    /** @brief Adds the lists, the text box with For:, Speak and Add, and Plan / Clear all, to `layout`. */
    void buildPlanRows(QVBoxLayout* layout);
    /** @brief Adds How's it going? and its answer (with a × that closes it) to `layout`. */
    void buildCommentRow(QVBoxLayout* layout);
    /** @brief Rebuilds both sides' lists, with a × per line and whether the side is in play. */
    void rebuildLists();
    /** @brief The text a side's plan is made from: its lines, joined. */
    QString planWords(chess::Color side) const;
    /** @brief Whether a side's lines differ from the plan in play (so Plan has work to do). */
    bool changed(chess::Color side) const;
    /** @brief Plans the next side in to_plan_, or finishes if none is left. */
    void planNextSide();
    /**
     * @brief The planner's answer for one side: sets it, or says why it couldn't.
     * @param outcome The proposal, or why there is none.
     * @param side The side it was planned for.
     * @param words The lines it was made from.
     */
    void onPlanned(const chess::llm::PlanOutcome& outcome, chess::Color side, const QString& words);
    /** @brief Ends a Plan: resumes the game if planning paused it, and redraws. */
    void finishPlanning();
    /**
     * @brief One side's new plan as rich text.
     * @param p The proposal.
     * @param side The side it is for.
     * @return What the model understood, the plan in plain words, and what it costs now.
     */
    QString proposalText(const chess::llm::PlanProposal& p, chess::Color side) const;
    /**
     * @brief A side's strategy and where it stands, for the box.
     * @param side The side.
     * @return Rich text; "" if the side has no strategy.
     */
    QString strategyStatus(chess::Color side) const;
    /** @brief The move that follows the plan for the side to move, and its cost (rich text; "" if none). */
    QString nextStep() const;
    /** @brief Speak / Stop: starts recording, or stops and transcribes into the text box (then adds it). */
    void toggleVoice();
    /** @brief The side chosen in For:. */
    chess::Color pickedSide() const;

    chess::GameController& game_;
    OllamaModel* llm_ = nullptr;  // child QObject
    VoiceInput* voice_ = nullptr;
    std::unique_ptr<chess::llm::Planner> planner_;
    std::unique_ptr<chess::llm::LlmJudge> judge_;

    QVBoxLayout* lists_ = nullptr;  // both sides' lines, rebuilt on every change
    QLineEdit* strategy_text_ = nullptr;
    QComboBox* strategy_side_ = nullptr;
    QPushButton* mic_ = nullptr;
    QPushButton* add_ = nullptr;
    QPushButton* plan_it_ = nullptr;
    QPushButton* clear_plan_ = nullptr;
    QLabel* result_ = nullptr;     // what the last Plan made, or why it couldn't (in a note with a ×)
    QLabel* plan_info_ = nullptr;  // both plans now, and the next step
    QPushButton* how_ = nullptr;
    QLabel* commentary_ = nullptr;

    std::array<QStringList, 2> lines_;   // each side's lines, by Color
    std::array<QString, 2> applied_;     // the words each side's plan in play was made from
    std::vector<chess::Color> to_plan_;  // the sides still to plan in this Plan
    QString results_;                    // what this Plan made so far
    bool paused_for_plan_ = false;       // we paused the game while planning
    bool planning_ = false;
    bool usable_ = true;        // the last refreshControls(usable)
    bool online_ = false;
    QString shown_lists_;       // what rebuildLists() last drew
    std::size_t plan_ply_ = 0;  // the moves played when Plan was clicked
    bool commenting_ = false;
    bool transcribing_ = false;  // the recording is being turned into words
};
