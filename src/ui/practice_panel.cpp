#include "ui/practice_panel.hpp"

#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <format>

#include "app/game_mode.hpp"
#include "core/notation.hpp"
#include "ui/style.hpp"

using namespace chess;
using ui::qs;

namespace {

QLabel* wrapped(QLabel* l) {
    l->setWordWrap(true);
    l->setTextFormat(Qt::RichText);
    return l;
}

QLabel* titleLabel(int grow) {
    auto* l = new QLabel;
    QFont f = l->font();
    f.setPointSize(f.pointSize() + grow);
    f.setBold(true);
    l->setFont(f);
    return l;
}

}  // namespace

PracticePanel::PracticePanel(std::vector<Scenario> scenarios, std::vector<Lesson> puzzles, IEngine& engine, Executor& executor,
                             const ClockSource& clock, QSettings& settings, QWidget* parent)
    : QWidget(parent),
      scenarios_(std::move(scenarios)),
      puzzles_(std::move(puzzles)),
      clock_(clock),
      settings_(settings),
      controller_(std::make_unique<PracticeController>(engine, executor)) {
    controller_->set_listener(this);
    pages_ = new QStackedWidget;
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(pages_);

    // Page 0: the list.
    auto* listPage = new QWidget;
    auto* ll = new QVBoxLayout(listPage);
    auto* runBox = new QGroupBox(tr("Puzzle run"));
    auto* rl = new QVBoxLayout(runBox);
    auto* runText = new QLabel(tr("Solve as many puzzles as you can before the time runs out. A wrong move is a strike; "
                                  "three strikes and the run is over."));
    runText->setWordWrap(true);
    rl->addWidget(runText);
    auto* runRow = new QHBoxLayout;
    run_minutes_ = new QSpinBox;
    run_minutes_->setRange(1, 30);
    run_minutes_->setValue(3);
    run_minutes_->setSuffix(tr(" minutes"));
    auto* runStart = new QPushButton(tr("Start puzzle run"));
    runRow->addWidget(run_minutes_);
    runRow->addWidget(runStart, 1);
    rl->addLayout(runRow);
    run_best_ = new QLabel;
    run_best_->setStyleSheet("color: gray");
    rl->addWidget(run_best_);
    ll->addWidget(runBox);
    connect(runStart, &QPushButton::clicked, this, [this] { startPuzzleRun(run_minutes_->value()); });

    auto* intro = new QLabel(tr("<b>Practice scenarios</b>: a position, a goal and the engine as your opponent. "
                                "Pick one to play it."));
    intro->setWordWrap(true);
    ll->addWidget(intro);
    list_ = new QTreeWidget;
    list_->setHeaderHidden(true);
    ll->addWidget(list_, 1);
    connect(list_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (item->data(0, Qt::UserRole).isValid()) startScenarioAt(static_cast<std::size_t>(item->data(0, Qt::UserRole).toInt()));
    });
    pages_->addWidget(listPage);

    // Page 1: one scenario.
    auto* page = new QWidget;
    auto* sl = new QVBoxLayout(page);
    category_ = new QLabel;
    category_->setStyleSheet("color: gray");
    title_ = titleLabel(4);
    text_ = wrapped(new QLabel);
    goal_ = wrapped(new QLabel);
    progress_ = new QLabel;
    progress_->setStyleSheet("color: #2e5d8a; font-weight: bold");
    verdict_ = wrapped(new QLabel);
    verdict_->setMinimumHeight(48);
    verdict_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    for (QWidget* w : std::initializer_list<QWidget*>{category_, title_, text_, goal_, progress_, verdict_}) sl->addWidget(w);
    sl->addStretch();
    auto* buttons = new QHBoxLayout;
    auto* hintButton = new QPushButton(tr("Hint"));
    auto* retry = new QPushButton(tr("Retry"));
    next_ = new QPushButton(tr("Next scenario"));
    auto* all = new QPushButton(tr("All scenarios"));
    for (auto* b : {hintButton, retry, next_, all}) buttons->addWidget(b);
    sl->addLayout(buttons);
    connect(hintButton, &QPushButton::clicked, this, &PracticePanel::hint);
    connect(retry, &QPushButton::clicked, this, [this] {
        hints_.clear();
        verdict_->clear();
        shown_plies_ = 0;
        controller_->retry();
    });
    connect(next_, &QPushButton::clicked, this, [this] {
        if (index_ && *index_ + 1 < scenarios_.size()) startScenarioAt(*index_ + 1);
    });
    connect(all, &QPushButton::clicked, this, &PracticePanel::showList);
    pages_->addWidget(page);

    // Page 2: the puzzle run.
    auto* runPage = new QWidget;
    auto* pl = new QVBoxLayout(runPage);
    auto* runTitle = titleLabel(4);
    runTitle->setText(tr("Puzzle run"));
    run_time_ = titleLabel(14);
    run_time_->setAlignment(Qt::AlignCenter);
    run_score_ = titleLabel(6);
    run_score_->setAlignment(Qt::AlignCenter);
    run_streak_ = new QLabel;
    run_streak_->setAlignment(Qt::AlignCenter);
    run_strikes_ = titleLabel(4);
    run_strikes_->setAlignment(Qt::AlignCenter);
    run_puzzle_ = wrapped(new QLabel);
    run_message_ = wrapped(new QLabel);
    run_message_->setMinimumHeight(40);
    for (QWidget* w : std::initializer_list<QWidget*>{runTitle, run_time_, run_score_, run_streak_, run_strikes_, run_puzzle_, run_message_})
        pl->addWidget(w);
    pl->addStretch();
    auto* runButtons = new QHBoxLayout;
    auto* again = new QPushButton(tr("New run"));
    auto* back = new QPushButton(tr("Back to practice"));
    runButtons->addWidget(again);
    runButtons->addWidget(back);
    pl->addLayout(runButtons);
    connect(again, &QPushButton::clicked, this, [this] { startPuzzleRun(run_minutes_->value()); });
    connect(back, &QPushButton::clicked, this, &PracticePanel::showList);
    pages_->addWidget(runPage);

    fillList();
}

PracticePanel::~PracticePanel() { controller_->set_listener(nullptr); }

// ---------------------------------------------------------------------------
// What the board shows
// ---------------------------------------------------------------------------

const Position& PracticePanel::position() const {
    if (pages_->currentIndex() == 2 && run_) return run_->position();  // after the run: where it ended
    if (pages_->currentIndex() == 1 && controller_->active()) return controller_->game().position();
    return idle_position_;
}

std::optional<Move> PracticePanel::lastMove() const {
    if (pages_->currentIndex() == 1 && controller_->active() && !controller_->game().moves().empty())
        return controller_->game().moves().back();
    return std::nullopt;
}

std::optional<Color> PracticePanel::movableColor() const {
    if (pages_->currentIndex() == 2 && run_ && run_->current()) return run_->current()->learner;
    if (pages_->currentIndex() == 1 && controller_->can_move()) return controller_->scenario().learner;
    return std::nullopt;
}

Color PracticePanel::orientation() const {
    if (pages_->currentIndex() == 2 && run_ && run_->current()) return run_->current()->learner;
    if (pages_->currentIndex() == 1 && controller_->active()) return controller_->scenario().learner;
    return Color::White;
}

QString PracticePanel::status() const {
    switch (pages_->currentIndex()) {
        case 1:
            if (!controller_->active()) return tr("Pick a scenario.");
            if (controller_->status() == GoalStatus::Achieved) return tr("Goal reached!");
            if (controller_->status() == GoalStatus::Failed) return tr("Not this time. Press Retry.");
            if (controller_->busy()) return tr("The opponent is thinking…");
            return tr("Your move: %1").arg(qs(controller_->scenario().goal.describe()));
        case 2:
            if (!run_ || !run_->started()) return tr("Start a puzzle run.");
            if (run_->finished()) return tr("Run over: %1 solved.").arg(run_->solved());
            return tr("%1 to move: find the best move.").arg(run_->position().side_to_move() == Color::White ? tr("White") : tr("Black"));
        default: return tr("Pick a scenario, or start a puzzle run.");
    }
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

void PracticePanel::play(const Move& m) {
    hints_.clear();
    if (pages_->currentIndex() == 2 && run_) {
        const PuzzleVerdict v = run_->play(m);
        score_.record(v);
        switch (v) {
            case PuzzleVerdict::Correct: run_message_->setText(tr("<span style='color:#1b8a3a'>✓ Right. Keep going.</span>")); break;
            case PuzzleVerdict::Solved: run_message_->setText(tr("<span style='color:#1b8a3a'><b>✓ Solved!</b> Next puzzle.</span>")); break;
            case PuzzleVerdict::Wrong:
                run_message_->setText(tr("<span style='color:#d32f2f'><b>✗ Wrong move</b>: a strike. Next puzzle.</span>"));
                break;
            case PuzzleVerdict::Illegal:
            case PuzzleVerdict::Ignored: break;
        }
        refreshRun();
        emit boardChanged(false);
        return;
    }
    if (pages_->currentIndex() != 1 || !controller_->active()) return;
    const std::size_t before = controller_->game().moves().size();
    shown_plies_ = before + 1;  // our own move is not animated (it is already where it was dropped)
    const PracticeMoveResult r = controller_->play(m);
    shown_plies_ = controller_->active() ? controller_->game().moves().size() : 0;
    if (r.verdict == PracticeVerdict::WrongMove) {
        verdict_->setText(tr("<span style='color:#e0782a'>%1 isn’t the move of this line. Try again, or press Hint.</span>").arg(qs(r.san)));
    } else if (r.verdict == PracticeVerdict::Accepted) {
        verdict_->clear();
    }
    refreshScenario();
    emit boardChanged(false);
}

void PracticePanel::hint() {
    if (pages_->currentIndex() != 1) return;
    const auto h = controller_->hint();
    if (!h) {
        verdict_->setText(tr("<span style='color:gray'>No hint here: think about the goal.</span>"));
        return;
    }
    hints_ = {h->from};
    if (h->to) hints_.push_back(*h->to);
    verdict_->setText(h->step == 1 ? tr("Hint: use the highlighted piece. Press <b>Hint</b> again to see where it goes.")
                                   : tr("Hint: play <b>%1</b>.").arg(qs(h->san)));
    emit boardChanged(false);
}

bool PracticePanel::startScenario(const QString& id) {
    for (std::size_t i = 0; i < scenarios_.size(); ++i) {
        if (qs(scenarios_[i].id) == id) {
            startScenarioAt(i);
            return true;
        }
    }
    return false;
}

void PracticePanel::startScenarioAt(std::size_t index) {
    if (index >= scenarios_.size()) return;
    run_.reset();
    const Scenario& s = scenarios_[index];
    index_ = index;
    hints_.clear();
    shown_plies_ = 0;
    category_->setText(tr("%1 · %2").arg(qs(s.category), s.variant == Variant::Standard ? tr("standard chess") : qs(variant_name(s.variant))));
    title_->setText(qs(s.name));
    text_->setText(qs(s.text));
    goal_->setText(tr("<b>Goal:</b> %1. You play %2%3.")
                       .arg(qs(s.goal.describe()), s.learner == Color::White ? tr("White") : tr("Black"),
                            s.uses_engine() ? tr(" against the engine") : tr("; the opponent follows the line")));
    verdict_->clear();
    next_->setVisible(index + 1 < scenarios_.size());
    pages_->setCurrentIndex(1);
    if (auto ok = controller_->start(s); !ok) {
        verdict_->setText(QStringLiteral("<span style='color:#d32f2f'>✗ %1</span>").arg(qs(ok.error())));
    }
    refreshScenario();
    emit boardChanged(false);
}

void PracticePanel::showList() {
    controller_->stop();
    run_.reset();
    index_.reset();
    hints_.clear();
    fillList();
    pages_->setCurrentIndex(0);
    emit boardChanged(false);
}

void PracticePanel::startPuzzleRun(int minutes) {
    controller_->stop();
    index_.reset();
    hints_.clear();
    run_ = std::make_unique<PuzzleRun>(puzzles_, std::chrono::minutes(minutes), clock_);
    run_->start();
    score_.reset();
    run_over_shown_ = false;
    run_message_->setText(tr("<span style='color:gray'>Find the best move. Lines go on until the puzzle is solved.</span>"));
    pages_->setCurrentIndex(2);
    refreshRun();
    emit boardChanged(false);
}

void PracticePanel::tick() {
    if (pages_->currentIndex() == 2 && run_ && run_->started() && !run_over_shown_) {
        const bool was_current = run_->current() != nullptr;
        refreshRun();
        if (was_current && run_->finished()) emit boardChanged(false);  // the time ran out
    }
}

// ---------------------------------------------------------------------------
// PracticeListener
// ---------------------------------------------------------------------------

void PracticePanel::practice_changed() {
    if (!controller_->active()) return;
    const std::size_t plies = controller_->game().moves().size();
    const bool reply = plies == shown_plies_ + 1;  // the opponent just moved
    shown_plies_ = plies;
    refreshScenario();
    emit boardChanged(reply);
}

void PracticePanel::practice_finished(GoalStatus s, const std::string& reason) {
    if (!index_) return;
    const Scenario& sc = scenarios_[*index_];
    if (s == GoalStatus::Achieved) {
        verdict_->setText(tr("<span style='color:#1b8a3a'><b>✓ Goal reached!</b></span> %1<br>%2").arg(qs(reason), qs(sc.done)));
        if (!scripted_) {
            QStringList done = settings_.value("practice/done").toStringList();
            if (!done.contains(qs(sc.id))) {
                done << qs(sc.id);
                settings_.setValue("practice/done", done);
            }
        }
    } else {
        verdict_->setText(tr("<span style='color:#d32f2f'><b>✗ Not reached:</b> %1.</span> Press <b>Retry</b> to try again.").arg(qs(reason)));
    }
}

void PracticePanel::practice_error(const std::string& message) {
    verdict_->setText(tr("<span style='color:#d32f2f'>Engine problem: %1</span>").arg(qs(message)));
}

// ---------------------------------------------------------------------------
// Refreshing
// ---------------------------------------------------------------------------

void PracticePanel::fillList() {
    const QStringList done = settings_.value("practice/done").toStringList();
    list_->clear();
    for (const ScenarioGroup& g : group_scenarios(scenarios_)) {
        auto* category = new QTreeWidgetItem(list_, {qs(g.category)});
        QFont f = category->font(0);
        f.setBold(true);
        category->setFont(0, f);
        category->setFlags(Qt::ItemIsEnabled);
        category->setExpanded(true);
        for (const std::size_t i : g.indices) {
            const Scenario& s = scenarios_[i];
            const bool solved = done.contains(qs(s.id));
            QString name = (solved ? QStringLiteral("✓ ") : QStringLiteral("    ")) + qs(s.name);
            if (s.variant != Variant::Standard) name += QStringLiteral("  (%1)").arg(qs(variant_name(s.variant)));
            auto* item = new QTreeWidgetItem(category, {name});
            item->setData(0, Qt::UserRole, static_cast<int>(i));
            item->setToolTip(0, tr("Goal: %1").arg(qs(s.goal.describe())));
            if (solved) item->setForeground(0, QColor("#1b8a3a"));
        }
    }
    const int best = settings_.value("practice/puzzle_run_best", 0).toInt();
    run_best_->setText(best > 0 ? tr("Your best run: %1 solved.").arg(best) : QString());
}

void PracticePanel::refreshScenario() {
    if (!controller_->active() || !index_) {
        progress_->clear();
        return;
    }
    const PracticeProgress p = practice_progress(controller_->scenario(), controller_->game());
    progress_->setText(qs(p.text));
}

void PracticePanel::refreshRun() {
    if (!run_) return;
    const auto left = std::max(Millis::zero(), run_->time_left());
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(left).count();
    run_time_->setText(QStringLiteral("%1:%2").arg(secs / 60).arg(secs % 60, 2, 10, QLatin1Char('0')));
    run_time_->setStyleSheet(left < std::chrono::seconds(20) && !run_->finished() ? "color: #c62828" : "");
    run_score_->setText(tr("Solved: %1").arg(run_->solved()));
    run_streak_->setText(tr("Streak: %1   ·   best streak: %2").arg(score_.streak()).arg(score_.best_streak()));
    QString strikes;
    for (int i = 0; i < run_->strikes_allowed(); ++i) strikes += i < run_->strikes() ? QStringLiteral("✗ ") : QStringLiteral("○ ");
    run_strikes_->setText(tr("Strikes: %1").arg(strikes.trimmed()));
    run_strikes_->setStyleSheet(run_->strikes() > 0 ? "color: #d32f2f" : "color: gray");
    if (const Lesson* l = run_->current()) {
        run_puzzle_->setText(tr("<b>%1</b> · %2<br>%3 to move.%4")
                                 .arg(qs(l->category), qs(l->name), l->learner == Color::White ? tr("White") : tr("Black"),
                                      l->goal_mate ? tr(" Checkmate in one.") : QString()));
    } else if (run_->finished() && !run_over_shown_) {
        run_over_shown_ = true;
        run_puzzle_->setText(tr("<b>Run over</b> (%1): %2 solved, best streak %3.")
                                 .arg(qs(puzzle_run_end_reason(*run_)))
                                 .arg(run_->solved())
                                 .arg(score_.best_streak()));
        if (!scripted_ && run_->solved() > settings_.value("practice/puzzle_run_best", 0).toInt())
            settings_.setValue("practice/puzzle_run_best", run_->solved());
    }
}
