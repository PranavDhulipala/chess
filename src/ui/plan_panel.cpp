/**
 * @file plan_panel.cpp
 * @brief PlanPanel: each side's plan lines, planning them through the
 *        planner, showing both sides' plans, the judge and the commentator.
 */
#include "ui/plan_panel.hpp"

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTextDocumentFragment>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/notation.hpp"
#include "llm/board_text.hpp"
#include "llm/commentary.hpp"
#include "ui/ollama_model.hpp"
#include "ui/style.hpp"
#include "ui/voice_input.hpp"

using namespace chess;
using ui::colorName;
using ui::gray;
using ui::qs;

namespace {


std::size_t at(Color side) { return static_cast<std::size_t>(side); }

// A box of rich text with a × in its corner that hides it; starts hidden.
QLabel* addNote(QVBoxLayout* layout, const QString& background) {
    auto* box = new QFrame;
    box->setObjectName("note");
    box->setStyleSheet(QStringLiteral("QFrame#note { background: %1; border-radius: 4px; }").arg(background));
    auto* row = new QHBoxLayout(box);
    row->setContentsMargins(6, 4, 2, 4);
    auto* text = new QLabel;
    text->setWordWrap(true);
    text->setTextFormat(Qt::RichText);
    text->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);
    row->addWidget(text, 1);
    auto* close = new QToolButton;
    close->setText(QStringLiteral("×"));
    close->setAutoRaise(true);
    close->setToolTip(QObject::tr("Close"));
    row->addWidget(close, 0, Qt::AlignTop);
    QObject::connect(close, &QToolButton::clicked, box, &QWidget::hide);
    box->hide();
    layout->addWidget(box);
    return text;
}

void showNote(QLabel* note, bool on) { note->parentWidget()->setVisible(on); }

}  // namespace

// ============================================================================
// Building the box
// ============================================================================

PlanPanel::PlanPanel(GameController& game, IEngine& analyst, Executor& executor, QWidget* parent)
    : QGroupBox(tr("Plan"), parent), game_(game) {
    // Plans in words: a local model plans (checked on the board, priced by
    // the analyst engine) and judges moves for ideas the rules can't say.
    llm_ = new OllamaModel(this);
    judge_ = std::make_unique<llm::LlmJudge>(*llm_);
    game_.set_judge(judge_.get());
    planner_ = std::make_unique<llm::Planner>(*llm_, &analyst, executor);
    voice_ = new VoiceInput(this);
    auto* layout = new QVBoxLayout(this);
    buildPlanRows(layout);
    plan_info_ = new QLabel;
    plan_info_->setWordWrap(true);
    plan_info_->setTextFormat(Qt::RichText);
    plan_info_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(plan_info_);
    buildCommentRow(layout);
    rebuildLists();
#ifdef CHESS_WEB
    hide();  // the browser build has no language model to plan with
#endif
}

PlanPanel::~PlanPanel() {
    // The language model's answers in flight are dropped, not delivered.
    game_.set_judge(nullptr);
    planner_.reset();
    delete llm_;
    llm_ = nullptr;
}

// The lists; the text box with For:, Speak and Add; Plan and Clear all; what Plan made.
void PlanPanel::buildPlanRows(QVBoxLayout* layout) {
    lists_ = new QVBoxLayout;
    lists_->setSpacing(2);
    layout->addLayout(lists_);

    strategy_text_ = new QLineEdit;
    strategy_text_->setPlaceholderText(tr("A plan in words: only rooks and bishops; hunt their queen…"));
    strategy_text_->setClearButtonEnabled(true);
    strategy_text_->setToolTip(tr("Describe any plan, even one the engine would never play, and Add it to a side's list. "
                                  "Plan turns the lists into rules the board checks."));
    layout->addWidget(strategy_text_);

    auto* words = new QHBoxLayout;
    strategy_side_ = new QComboBox;
    strategy_side_->addItems({tr("White"), tr("Black")});
    strategy_side_->setToolTip(tr("Whose list the line goes in"));
    mic_ = new QPushButton(tr("Speak"));
    mic_->setToolTip(voice_->available() ? tr("Click, say your plan, click again") : tr("Voice needs %1").arg(voice_->missing()));
    add_ = new QPushButton(tr("Add"));
    add_->setToolTip(tr("Put the words in that side's list. Nothing changes on the board until you click Plan."));
    words->addWidget(new QLabel(tr("For:")));
    words->addWidget(strategy_side_, 1);
    words->addWidget(mic_, 1);
    words->addWidget(add_, 1);
    layout->addLayout(words);

    auto* buttons = new QHBoxLayout;
    plan_it_ = new QPushButton(tr("Plan"));
    plan_it_->setToolTip(tr("The AI turns each changed side's lines into rules and the board checks them; then they're in "
                            "play. The game waits meanwhile."));
    clear_plan_ = new QPushButton(tr("Clear all"));
    clear_plan_->setToolTip(tr("Delete every line and lift both plans: the engine plays freely again"));
    buttons->addWidget(plan_it_, 1);
    buttons->addWidget(clear_plan_, 1);
    layout->addLayout(buttons);

    result_ = addNote(layout, QStringLiteral("rgba(142, 68, 173, 25)"));

    connect(add_, &QPushButton::clicked, this, [this] { addPlan(pickedSide(), strategy_text_->text()); });
    connect(strategy_text_, &QLineEdit::returnPressed, this, [this] { addPlan(pickedSide(), strategy_text_->text()); });
    connect(plan_it_, &QPushButton::clicked, this, [this] {
        if (!planning_) {
            applyPlans();
            return;
        }
        planner_->cancel();  // Stop
        to_plan_.clear();
        results_ += gray(tr("Stopped."));
        finishPlanning();
    });
    connect(clear_plan_, &QPushButton::clicked, this, [this] {
        if (planning_) {
            planner_->cancel();
            to_plan_.clear();
            finishPlanning();
        }
        for (const Color side : {Color::White, Color::Black}) {
            lines_[at(side)].clear();
            applied_[at(side)].clear();
            game_.clear_strategy(side);
        }
        showNote(result_, false);
        showNote(commentary_, false);
        refresh();
        emit planChanged();
    });
    connect(mic_, &QPushButton::clicked, this, &PlanPanel::toggleVoice);
    connect(voice_, &VoiceInput::heard, this, [this](const QString& text) {
        transcribing_ = false;
        mic_->setText(tr("Speak"));
        mic_->setEnabled(true);
        addPlan(pickedSide(), text);
    });
    connect(voice_, &VoiceInput::failed, this, [this](const QString& why) {
        transcribing_ = false;
        mic_->setText(tr("Speak"));
        mic_->setEnabled(true);
        emit coachMessage(gray(tr("Voice: %1.").arg(why.toHtmlEscaped())));
    });
}

void PlanPanel::buildCommentRow(QVBoxLayout* layout) {
    how_ = new QPushButton(tr("How's it going?"));
    how_->setToolTip(tr("The AI explains how the strategy is going so far, from Stockfish's evaluations"));
    auto* row = new QHBoxLayout;
    row->addWidget(how_);
    row->addStretch(1);
    layout->addLayout(row);
    commentary_ = addNote(layout, QStringLiteral("rgba(127, 127, 127, 25)"));
    connect(how_, &QPushButton::clicked, this, &PlanPanel::askComment);
}

void PlanPanel::refreshControls(bool usable) {
    usable_ = usable;
    const bool live = game_.started() && game_.state() != GameState::GameOver && !game_.reviewing();
    const bool has_plan = game_.strategy(Color::White) || game_.strategy(Color::Black);
    const bool has_lines = !lines_[0].isEmpty() || !lines_[1].isEmpty();
    plan_it_->setText(planning_ ? tr("Stop") : tr("Plan"));
    plan_it_->setEnabled(planning_ || (usable && live && (changed(Color::White) || changed(Color::Black))));
    clear_plan_->setEnabled(usable && (has_plan || has_lines));
    add_->setEnabled(usable);
    strategy_text_->setEnabled(usable);
    mic_->setEnabled(usable && !transcribing_);  // while recording it's the Stop button
    how_->setEnabled(usable && !commenting_ && has_plan);
}

// ============================================================================
// The lists
// ============================================================================

QString PlanPanel::planWords(Color side) const { return lines_[at(side)].join("; "); }

bool PlanPanel::changed(Color side) const { return planWords(side) != applied_[at(side)]; }

void PlanPanel::rebuildLists() {
    // Only when the lists or what's in play changed: refresh() runs on every move.
    const QString key = lines_[0].join('\n') + '\x1f' + applied_[0] + '\x1f' + lines_[1].join('\n') + '\x1f' + applied_[1];
    if (key == shown_lists_ && lists_->count() > 0) return;
    shown_lists_ = key;
    // Widgets go later: a × that deletes its own line is still in its click.
    while (QLayoutItem* item = lists_->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    const auto label = [](const QString& html) {
        auto* l = new QLabel(html);
        l->setWordWrap(true);
        l->setTextFormat(Qt::RichText);
        return l;
    };
    bool any = false;
    for (const Color side : {Color::White, Color::Black}) {
        const QStringList& lines = lines_[at(side)];
        const bool in_play = !applied_[at(side)].isEmpty();
        if (lines.isEmpty() && !in_play) continue;
        any = true;
        const QString state = !changed(side) ? tr("<span style='color:#3a9a44'>in play</span>")
                              : lines.isEmpty() ? tr("<span style='color:#c87f0a'>click Plan to lift it</span>")
                              : in_play         ? tr("<span style='color:#c87f0a'>changed: click Plan</span>")
                                                : tr("<span style='color:#c87f0a'>not in play yet: click Plan</span>");
        lists_->addWidget(label(tr("<b>%1</b> %2").arg(colorName(side), state)));
        for (int i = 0; i < lines.size(); ++i) {
            auto* row = new QWidget;
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(8, 0, 0, 0);
            h->addWidget(label("• " + lines[i].toHtmlEscaped()), 1);
            auto* remove = new QToolButton;
            remove->setText(QStringLiteral("×"));
            remove->setAutoRaise(true);
            remove->setToolTip(tr("Delete this line (click Plan to update the plan)"));
            connect(remove, &QToolButton::clicked, this, [this, side, i] {
                if (i < lines_[at(side)].size()) lines_[at(side)].removeAt(i);
                refresh();
            });
            h->addWidget(remove);
            lists_->addWidget(row);
        }
    }
    if (!any) lists_->addWidget(label(gray(tr("No plans yet. Type one below and click <b>Add</b>, then <b>Plan</b>."))));
}

void PlanPanel::addPlan(Color side, const QString& words) {
    const QString line = words.trimmed();
    if (line.isEmpty()) {
        strategy_text_->setFocus();
        return;
    }
    lines_[at(side)].append(line);
    strategy_text_->clear();
    refresh();
}

// ============================================================================
// Plan: the lines become strategies (the language model)
// ============================================================================

Color PlanPanel::pickedSide() const { return strategy_side_->currentIndex() == 0 ? Color::White : Color::Black; }

bool PlanPanel::planning() const { return planning_; }

void PlanPanel::applyPlans() {
    if (planning_) return;
    if (!game_.started() || game_.reviewing() || game_.state() == GameState::GameOver) {
        emit coachMessage(gray(tr("Start a game first: a plan is for a game in progress.")));
        return;
    }
    to_plan_.clear();
    for (const Color side : {Color::White, Color::Black})
        if (changed(side)) to_plan_.push_back(side);
    if (to_plan_.empty()) return;
    results_.clear();
    planning_ = true;
    plan_ply_ = game_.game().moves().size();
    // The game waits while the model thinks, so the plan fits the board it was made for.
    if (!game_.paused()) {
        game_.pause();
        paused_for_plan_ = game_.paused();
    }
    refreshControls(usable_);
    planNextSide();
}

void PlanPanel::planNextSide() {
    if (to_plan_.empty()) {
        finishPlanning();
        return;
    }
    const Color side = to_plan_.front();
    to_plan_.erase(to_plan_.begin());
    const QString words = planWords(side);
    const QString sep = results_.isEmpty() ? QString() : QStringLiteral("<br><br>");
    if (words.isEmpty()) {  // every line deleted: lift the plan
        game_.clear_strategy(side);
        applied_[at(side)].clear();
        results_ += sep + tr("<b>%1's plan is lifted.</b>").arg(colorName(side));
        planNextSide();
        return;
    }
    result_->setText(results_ + sep +
                     tr("<i>Planning “%1” for %2…</i><br><span style='color:gray'>The game waits meanwhile. The first time "
                        "takes longer: the model has to load.</span>")
                         .arg(words.toHtmlEscaped(), colorName(side)));
    showNote(result_, true);
    planner_->plan(game_.game().position(), side, words.toStdString(),
                   [this, side, words](llm::PlanOutcome outcome) { onPlanned(outcome, side, words); });
}

void PlanPanel::onPlanned(const llm::PlanOutcome& outcome, Color side, const QString& words) {
    if (!results_.isEmpty()) results_ += "<br><br>";
    if (game_.game().moves().size() != plan_ply_) {
        to_plan_.clear();
        results_ += gray(tr("The position changed while I was thinking: click <b>Plan</b> again."));
        finishPlanning();
        return;
    }
    if (!outcome) {
        results_ += tr("<b>Couldn't plan that for %1.</b> %2").arg(colorName(side), qs(outcome.error()).toHtmlEscaped().replace("\n", "<br>"));
    } else if (const auto errors = game_.set_strategy(outcome->strategy); !errors.empty()) {
        results_ += tr("<b>%1's plan doesn't fit the board:</b> %2").arg(colorName(side), qs(errors.front()).toHtmlEscaped());
    } else {
        applied_[at(side)] = words;
        results_ += proposalText(*outcome, side);
    }
    planNextSide();
}

void PlanPanel::finishPlanning() {
    planning_ = false;
    showNote(commentary_, false);  // it was about the plans before
    result_->setText(results_);
    showNote(result_, !results_.isEmpty());
    if (std::exchange(paused_for_plan_, false) && game_.paused()) game_.resume();
    refresh();
    emit planChanged();
}

// ============================================================================
// Showing the plans
// ============================================================================

void PlanPanel::refresh() {
    // A new game or a take-back past the plan forgets it on the controller: its lines wait for Plan again.
    if (!planning_)
        for (const Color side : {Color::White, Color::Black})
            if (!game_.strategy(side)) applied_[at(side)].clear();
    if (!game_.strategy(Color::White) && !game_.strategy(Color::Black) && !commenting_) showNote(commentary_, false);  // nothing left to talk about
    rebuildLists();
    QStringList lines;
    for (const Color side : {Color::White, Color::Black})
        if (const QString st = strategyStatus(side); !st.isEmpty()) lines << st;
    if (const QString next = nextStep(); !next.isEmpty()) lines << next;
    plan_info_->setText(lines.join("<br>"));
    plan_info_->setVisible(!lines.isEmpty());
    refreshControls(usable_);
#ifndef CHESS_WEB
    setVisible(!online_ && game_.state() != GameState::GameOver);  // a plan is for a game in progress: the review takes over
#endif
}

void PlanPanel::setOnline(bool online) {
    online_ = online;
    refresh();
}

// Only the next step, a legal move. A goal is a square the AI picked, not a
// move: drawn as an arrow it looked like advice ("knight g8 to f3" straight
// across the board), so goals stay as text in the box.
std::vector<BoardWidget::Arrow> PlanPanel::arrows() const {
    if (!game_.started()) return {};
    if (const auto advice = game_.plan_advice()) return {{advice->move.from, advice->move.to, QColor(142, 68, 173, 220)}};
    return {};
}

QString PlanPanel::strategyStatus(Color side) const {
    const auto& s = game_.strategy(side);
    const auto state = game_.strategy_state(side);
    const auto positions = game_.game().positions();
    if (!s || !state || s->ply >= positions.size()) return {};
    const Position& made = positions[s->ply];  // pieces are named as they stood then
    const auto words = [](const std::string& t) { return qs(t).toHtmlEscaped(); };
    QString out = tr("<b>%1</b>").arg(colorName(side));
    const QString indent = QStringLiteral("<br>&nbsp;&nbsp;&nbsp;");
    if (state->finished(*s) && s->always.empty()) return out + tr(" <span style='color:#3a9a44'>done ✓</span> playing freely again");
    for (const Rule& r : s->always) out += indent + tr("◦ throughout: %1").arg(words(describe(r, made)));
    if (state->finished(*s))
        return out + indent + (s->steps.empty() ? tr("(until you clear the plan)")
                                                : tr("<span style='color:#3a9a44'>steps done ✓</span> (delete its lines and click Plan to lift the rest)"));
    const Step& step = s->steps[state->step];
    QString head = s->steps.size() > 1 ? tr("Step %1 of %2").arg(state->step + 1).arg(s->steps.size()) : QString();
    if (!step.label.empty()) head += (head.isEmpty() ? "" : ": ") + words(step.label);
    if (step.moves > 0) head += tr(" (move %1 of %2)").arg(std::min(state->step_moves + 1, step.moves)).arg(step.moves);
    if (!head.isEmpty()) out += indent + "<i>" + head + "</i>";
    for (std::size_t i = 0; i < step.rules.size(); ++i) {
        const Rule& r = step.rules[i];
        const RuleStatus st = i < state->status.size() ? state->status[i] : RuleStatus::Active;
        const QString mark = !is_goal(r.kind)           ? QStringLiteral("◦")
                             : st == RuleStatus::Done   ? QStringLiteral("<span style='color:#3a9a44'>✓</span>")
                             : st == RuleStatus::Failed ? QStringLiteral("<span style='color:#c0392b'>✗</span>")
                                                        : QStringLiteral("•");
        QString line = mark + " " + words(describe(r, made));
        const Square now = i < state->squares.size() ? state->squares[i] : NoSquare;
        if (r.kind == RuleKind::Reach && st == RuleStatus::Active && now != NoSquare && now != r.piece)
            line += tr(" (now on %1)").arg(qs(square_name(now)));
        if (r.kind == RuleKind::Reach && st == RuleStatus::Failed) line += tr(" <span style='color:#c0392b'>it was captured</span>");
        out += indent + line;
    }
    if (game_.game().position().side_to_move() == side && game_.state() != GameState::GameOver) {
        switch (game_.strategy_moves().mode) {
            case StrategyMode::Stuck:
                out += indent + tr("<span style='color:#c87f0a'>stuck: no move helps right now, so it only keeps the rules</span>");
                break;
            case StrategyMode::Broken:
                out += indent + tr("<span style='color:#c0392b'>the rules leave no legal move: any move for now</span>");
                break;
            case StrategyMode::Judging: out += indent + gray(tr("asking the AI which moves fit…")); break;
            default: break;
        }
    }
    return out;
}

// For the side to move, if its plan is still running: the move that follows
// it, and what it costs compared with the best move.
QString PlanPanel::nextStep() const {
    const Position& pos = game_.game().position();
    const auto& s = game_.strategy(pos.side_to_move());
    const auto state = game_.strategy_state(pos.side_to_move());
    if (!s || !state || game_.state() == GameState::GameOver || game_.plan_moves().empty()) return {};
    const auto advice = game_.plan_advice();
    if (!advice) return gray(tr("Working out the best way to follow the plan…"));
    const QString san = qs(to_san(pos, advice->move));
    if (advice->grade <= Grade::Best) return tr("Next step: <b>%1</b>, which is also the best move here.").arg(san);
    QString text = tr("Next step: <b>%1</b> %2, costing about %3% of your winning chances.")
                       .arg(san, ui::gradeTag(advice->grade))
                       .arg(std::max(1, static_cast<int>(std::lround(advice->cost * 50))));
    const SearchResult* full = game_.analysis(pos.fen());
    if (const auto best = full ? parse_uci(pos, full->bestmove) : std::nullopt)
        text += "<br>" + gray(tr("Best move without the plan: <b>%1</b>.").arg(qs(to_san(pos, *best))));
    return text;
}

QString PlanPanel::proposalText(const llm::PlanProposal& p, Color side) const {
    QString text;
    if (!p.understood.empty()) text += tr("<b>Understood:</b> %1<br>").arg(qs(p.understood).toHtmlEscaped());
    text += tr("<b>The plan for %1:</b><br>%2").arg(colorName(side), qs(p.plain).toHtmlEscaped().trimmed().replace("\n", "<br>"));
    if (p.cost) {
        const int percent = static_cast<int>(std::lround(*p.cost * 50));
        text += "<br>" + (p.plan_move == p.best_move || percent == 0
                              ? tr("Right now it costs nothing: its best move, <b>%1</b>, is also Stockfish's.").arg(qs(p.plan_move))
                              : tr("Right now it costs about <b>%1%</b> of the winning chances: <b>%2</b> instead of Stockfish's <b>%3</b>.")
                                    .arg(percent)
                                    .arg(qs(p.plan_move), qs(p.best_move)));
    } else if (p.mode_now == StrategyMode::Stuck) {
        text += "<br>" + tr("<span style='color:#c87f0a'>Nothing helps it right now: it will wait for a chance.</span>");
    } else if (p.mode_now == StrategyMode::Judging) {
        text += "<br>" + gray(tr("This one is fuzzy: the AI will judge each move, so it's slower and less exact."));
    }
    if (p.dropped > 0)
        text += "<br>" + gray(tr("(The board left out %n rule(s) the AI kept getting wrong.)", "", p.dropped));
    if (p.attempts > 1)
        text += "<br>" + gray(tr("(The board sent back %1 answer%2 to be fixed.)").arg(p.attempts - 1).arg(p.attempts > 2 ? "s" : ""));
    return text;
}


void PlanPanel::askComment() {
    if (commenting_) return;
    // Whose strategy: the one there is; with two, the side picked in For:.
    Color side = pickedSide();
    if (!game_.strategy(side)) side = ~side;
    const auto& s = game_.strategy(side);
    if (!s) {
        commentary_->setText(gray(tr("There's no strategy yet to talk about.")));
        showNote(commentary_, true);
        return;
    }
    const Position& pos = game_.game().position();
    const auto positions = game_.game().positions();
    const auto moves = game_.game().moves();
    const auto eval = [&](const Position& p) -> std::optional<int> {  // Stockfish, from `side`'s view
        const SearchResult* a = game_.analysis(p.fen());
        const auto score = a ? a->score() : std::nullopt;
        if (!score) return std::nullopt;
        const int cp = to_centipawns(*score);
        return p.side_to_move() == side ? cp : -cp;
    };
    // The facts the model may talk about: it is told not to invent any.
    llm::CommentaryFacts f;
    f.side = colorName(side).toStdString();
    f.words = s->text.empty() ? "(set on the board, no words)" : s->text;
    f.plan = describe(*s, positions[s->ply]);
    f.status = QTextDocumentFragment::fromHtml(strategyStatus(side)).toPlainText().toStdString();
    f.eval_before = eval(positions[s->ply]);
    f.first_move = positions[s->ply].fullmove_number();
    f.first_by_black = positions[s->ply].side_to_move() == Color::Black;
    for (std::size_t i = s->ply; i < moves.size() && i + 1 < positions.size(); ++i)
        f.moves.push_back({to_san(positions[i], moves[i]), eval(positions[i + 1])});
    f.board = llm::board_text(pos, side);
    if (game_.state() == GameState::GameOver) {
        const GameEnd& end = game_.end();
        f.result = end.outcome == Outcome::Draw        ? "over: a draw"
                   : end.outcome == Outcome::WhiteWins ? "over: White wins"
                                                       : "over: Black wins";
        if (end.ending == Ending::Checkmate) f.result += " by checkmate";
    }
    if (pos.side_to_move() == side) {
        if (const SearchResult* a = game_.analysis(pos.fen()))
            if (const auto m = parse_uci(pos, a->bestmove)) f.best_now = to_san(pos, *m);
        if (const auto advice = game_.plan_advice()) {
            f.plan_now = to_san(pos, advice->move);
            f.cost_now = advice->cost;
        }
    }
    commenting_ = true;
    how_->setEnabled(false);
    commentary_->setText(tr("<i>Looking at how it's going…</i>"));
    showNote(commentary_, true);
    llm_->chat_async(llm::commentary_request(f), [this](llm::ChatResult answer) {
        commenting_ = false;
        how_->setEnabled(true);
        commentary_->setText(answer ? qs(*answer).toHtmlEscaped().trimmed().replace("\n", "<br>")
                                    : gray(tr("The AI didn't answer: %1").arg(qs(answer.error()).toHtmlEscaped())));
    });
}

void PlanPanel::toggleVoice() {
    if (!voice_->available()) {
        emit coachMessage(gray(tr("Voice needs %1.").arg(voice_->missing().toHtmlEscaped())));
        return;
    }
    if (voice_->recording()) {
        voice_->stop();
        transcribing_ = true;
        mic_->setText(tr("…"));
        mic_->setEnabled(false);  // until the words come back
        return;
    }
    voice_->start();
    if (voice_->recording()) {
        mic_->setText(tr("Stop"));
        emit coachMessage(tr("<b>Listening…</b> say your strategy, then click <b>Stop</b>."));
    }
}
