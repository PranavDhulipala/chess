/**
 * @file main_window.cpp
 * @brief MainWindow: building the window, routing board input by tab, starting
 *        and opening games, and refreshing the widgets when the
 *        GameController reports a change.
 */
#include "ui/main_window.hpp"

#include <QActionGroup>
#include <QClipboard>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QScrollArea>
#include <QScreen>
#include <QScroller>
#include <QShortcut>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>

#include "app/game_file.hpp"
#include "app/levels.hpp"
#include "core/notation.hpp"
#include "online/protocol.hpp"
#include "ui/board_widget.hpp"
#include "ui/eval_bar.hpp"
#include "ui/new_game_dialog.hpp"
#include "ui/online_dialog.hpp"
#include "ui/online_game.hpp"
#include "ui/plan_panel.hpp"
#include "ui/play_panel.hpp"
#include "ui/position_editor.hpp"
#include "ui/review_panel.hpp"
#include "ui/move_ranking.hpp"
#include "ui/script_runner.hpp"
#include "ui/style.hpp"
#include "search/nnue_evaluator.hpp"

using namespace chess;
using namespace std::chrono_literals;
using ui::colorName;
using ui::qs;

namespace {

// Score of a position from White's point of view (engines report the side to move's view).
Score whiteView(const Position& pos, Score s) { return pos.side_to_move() == Color::White ? s : s.flipped(); }

// Shows a warning without waiting: open(), not exec(), as the browser build
// can't block in a nested event loop.
void warn(QWidget* parent, const QString& title, const QString& text) {
    auto* box = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

}  // namespace

// ============================================================================
// Construction and destruction
// ============================================================================

MainWindow::MainWindow(Engines engines, QWidget* parent)
    : QMainWindow(parent), engines_(std::move(engines)), settings_(AppSettings::load(store_)), options_(NewGameOptions::load(store_)) {
    setWindowTitle(tr("Chess"));
    if (!engines_.player && options_.engine == EngineKind::Stockfish) options_.engine = EngineKind::Own;
    game_ = std::make_unique<GameController>(player_, *engines_.coach, executor_, clock_source_);
    game_->add_listener(this);

    splitter_ = new QSplitter;
    splitter_->addWidget(buildBoardColumn());
    buildMenus();  // before the tabs: refreshControls() mirrors the tabs' buttons in the menu
    buildTabs();
    splitter_->addWidget(tabs_);
    splitter_->setStretchFactor(0, 3);
    splitter_->setStretchFactor(1, 2);
    setCentralWidget(splitter_);
    resize(1220, 800);

    connect(tabs_, &QTabWidget::currentChanged, this, &MainWindow::onTabChanged);
    connect(board_, &BoardWidget::moveChosen, this, &MainWindow::onBoardMove);
    connect(board_, &BoardWidget::squareClicked, this, &MainWindow::onBoardSquare);
    connectPlayTab();
    connectOtherTabs();
    addKeyboardNavigation();

    // The clocks are read, not pushed: a timer asks the controller ten times a second.
    clock_timer_ = new QTimer(this);
    connect(clock_timer_, &QTimer::timeout, this, [this] {
        game_->tick();
        if (online_) online_->tick();
        refreshClocks();
    });
    clock_timer_->start(100);

    if (const auto geometry = store_.qsettings().value("window/geometry").toByteArray(); !geometry.isEmpty()) restoreGeometry(geometry);
    applySettings();
    applyBoardOnly();
    newGame();
}

// The left side: a clock, the evaluation bar and board, the other clock, the
// status line.
QWidget* MainWindow::buildBoardColumn() {
    board_ = new BoardWidget;
    eval_bar_ = new EvalBar;
    status_ = new QLabel;
    status_->setAlignment(Qt::AlignCenter);
    QFont sf = status_->font();
    sf.setPointSize(sf.pointSize() + 2);
    status_->setFont(sf);

    const auto makeClock = [] {
        auto* l = new QLabel;
        QFont f("Consolas");
        f.setStyleHint(QFont::Monospace);
        f.setPointSize(16);
        f.setBold(true);
        l->setFont(f);
        l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        l->setMinimumWidth(130);
        return l;
    };
    clock_top_ = makeClock();
    clock_bottom_ = makeClock();

    auto* boardRow = new QHBoxLayout;
    boardRow->addWidget(eval_bar_);
    boardRow->addWidget(board_, 1);
    auto* left = new QWidget;
    auto* leftLayout = new QVBoxLayout(left);
    // Above and below the board: the clocks, on the right.
    const auto clockRow = [](QLabel* clock) {
        auto* row = new QHBoxLayout;
        row->addStretch(1);
        row->addWidget(clock);
        return row;
    };
    leftLayout->addLayout(clockRow(clock_top_));
    leftLayout->addLayout(boardRow, 1);
    leftLayout->addLayout(clockRow(clock_bottom_));
    leftLayout->addWidget(status_);
    return left;
}

void MainWindow::buildMenus() {
    QMenu* gameMenu = menuBar()->addMenu(tr("&Game"));
    gameMenu->addAction(tr("&New game…"), QKeySequence::New, this, &MainWindow::openNewGameDialog);
    gameMenu->addAction(tr("&Rematch"), QKeySequence(Qt::CTRL | Qt::Key_R), this, &MainWindow::newGame);
    gameMenu->addAction(tr("&Open game…"), QKeySequence::Open, this, [this] {
#ifdef CHESS_WEB
        // A browser page can't read paths: the browser uploads the file's bytes.
        QFileDialog::getOpenFileContent(tr("PGN files (*.pgn)"), [this](const QString&, const QByteArray& pgn) {
            if (!pgn.isEmpty()) openPgn(pgn);
        }, this);
#else
        const QString path = QFileDialog::getOpenFileName(this, tr("Open game"), {}, tr("PGN files (*.pgn);;All files (*)"));
        if (!path.isEmpty()) openGame(path);
#endif
    });
    gameMenu->addAction(tr("&Save game…"), QKeySequence::Save, this, &MainWindow::saveGame);
    gameMenu->addSeparator();
    act_undo_ = gameMenu->addAction(tr("&Take back"), QKeySequence::Undo, this, [this] { game_->undo(); });
    act_redo_ = gameMenu->addAction(tr("&Redo"), QKeySequence::Redo, this, [this] { game_->redo(); });
    act_hint_ = gameMenu->addAction(tr("&Hint"), QKeySequence(Qt::Key_H), this, [this] {
        if (mode() == Mode::Play) rankMoves(true);
    });
    gameMenu->addAction(tr("Play a &friend online…"), this, &MainWindow::openOnlineDialog);
    act_copy_invite_ = gameMenu->addAction(tr("&Copy invite link"), this, [this] {
        if (online_) QGuiApplication::clipboard()->setText(qs(online::invite_link(online_->invite(), invite_page_.isEmpty()
                                                                                       ? online::DefaultPageUrl
                                                                                       : invite_page_.toStdString())));
    });
    act_copy_invite_->setEnabled(false);
    gameMenu->addAction(tr("&Switch sides"), QKeySequence(Qt::Key_S), this, &MainWindow::switchSides);
    gameMenu->addAction(tr("Engine plays &White (on/off)"), QKeySequence(Qt::Key_W), this, [this] { play_->toggleEnginePlays(Color::White); });
    gameMenu->addAction(tr("Engine plays &Black (on/off)"), QKeySequence(Qt::Key_B), this, [this] { play_->toggleEnginePlays(Color::Black); });
    gameMenu->addAction(tr("Show &good moves"), QKeySequence(Qt::Key_G), this, [this] {
        if (mode() == Mode::Play) rankMoves(true);
    });
    gameMenu->addSeparator();
    act_draw_ = gameMenu->addAction(tr("Offer &draw"), this, [this] { game_->offer_draw(); });
    act_resign_ = gameMenu->addAction(tr("Re&sign"), this, &MainWindow::resignGame);
    act_pause_ = gameMenu->addAction(tr("&Pause"), QKeySequence(Qt::Key_P), this, &MainWindow::togglePause);
    gameMenu->addSeparator();
    gameMenu->addAction(tr("&Flip board"), QKeySequence(Qt::Key_F), this, &MainWindow::flipBoard);
    gameMenu->addSeparator();
    gameMenu->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

    QMenu* view = menuBar()->addMenu(tr("&View"));
    board_only_ = view->addAction(tr("&Board only"));
    board_only_->setCheckable(true);
    board_only_->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F));  // F flips the board
    board_only_->setChecked(store_.qsettings().value("view/board_only", false).toBool());
    connect(board_only_, &QAction::toggled, this, [this](bool on) {
        if (!scripted_) store_.qsettings().setValue("view/board_only", on);
        applyBoardOnly();
    });
    view->addSeparator();
    QMenu* themes = view->addMenu(tr("Board &theme"));
    auto* group = new QActionGroup(this);
    for (std::string_view name : board_themes()) {
        QAction* a = themes->addAction(qs(name));
        a->setCheckable(true);
        a->setChecked(qs(name) == qs(settings_.theme));
        group->addAction(a);
        theme_actions_.push_back(a);
        connect(a, &QAction::triggered, this, [this, name] {
            settings_.theme = std::string(name);
            saveSettings();
            applySettings();
        });
    }

    QMenu* engine = menuBar()->addMenu(tr("&Engine"));
#ifndef CHESS_WEB  // a browser can't run Stockfish
    engine->addAction(tr("Choose &Stockfish…"), this, [this] {
        const QString exe = QFileDialog::getOpenFileName(this, tr("Where is Stockfish?"), qs(settings_.engine_path));
        if (exe.isEmpty()) return;
        settings_.engine_path = exe.toStdString();
        saveSettings();
        QMessageBox::information(this, tr("Engine"), tr("Chess will use this engine the next time it starts."));
    });
    engine->addSeparator();
#endif
    // Our own engine: threads (Lazy SMP) and evaluation (PeSTO or NNUE).
#ifndef CHESS_WEB  // the browser starts a small fixed pool of threads: keep the one search thread
    QMenu* threads = engine->addMenu(tr("Chess engine: &threads"));
    auto* threadGroup = new QActionGroup(this);
    for (int n : {1, 2, 4, 8}) {
        QAction* a = threads->addAction(QString::number(n));
        a->setCheckable(true);
        a->setChecked(n == settings_.own_threads);
        threadGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, n] {
            settings_.own_threads = n;
            saveSettings();
            refreshOpponentInfo();
        });
    }
#endif
    QAction* nnue = engine->addAction(tr("Chess engine: &NNUE evaluation"));
    nnue->setCheckable(true);
    nnue->setChecked(settings_.own_nnue);
    nnue->setToolTip(tr("Off: the hand-written PeSTO evaluation"));
    connect(nnue, &QAction::toggled, this, [this](bool on) {
        settings_.own_nnue = on;
        saveSettings();
        refreshOpponentInfo();
    });
}

void MainWindow::buildTabs() {
    tabs_ = new QTabWidget;
    plan_ = new PlanPanel(*game_, *engines_.analyst, executor_);
    ranking_ = new MoveRanking(*engines_.analyst, executor_, this);
    review_ = new ReviewPanel(*game_);
    play_ = new PlayPanel(*game_, settings_.coach, plan_, review_, *ranking_);
    // Two plans and a proposal can outgrow the window, and on a phone the tabs
    // get what's left below the board: scroll (a finger drags too) rather
    // than squeeze the text.
    const auto scrolling = [](QWidget* page) {
        auto* scroll = new QScrollArea;
        scroll->setWidget(page);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        QScroller::grabGesture(scroll->viewport(), QScroller::TouchGesture);
        return scroll;
    };
    tabs_->addTab(scrolling(play_), tr("Play"));
    editor_ = new PositionEditor;
    tabs_->addTab(scrolling(editor_), tr("Position editor"));
    tabs_->setMinimumWidth(400);
}

// Board only: the board, its clocks and the status line fill the window;
// the tabs and the evaluation bar step aside until switched back (Shift+F).
void MainWindow::applyBoardOnly() {
    const bool on = board_only_->isChecked();
    tabs_->setVisible(!on);
    eval_bar_->setVisible(!on && !online_);  // no evaluation against a person
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    // The screen's shape, not the window's: side by side, the window can't be
    // narrower than both columns, so on a phone it would never get taller than wide.
    const QSize area = screen() ? screen()->availableSize() : size();
    const Qt::Orientation o = area.width() < area.height() ? Qt::Vertical : Qt::Horizontal;
    if (o == splitter_->orientation()) return;
    splitter_->setOrientation(o);
    tabs_->setMinimumWidth(o == Qt::Horizontal ? 400 : 0);  // a phone is narrower than 400
    if (o == Qt::Vertical) {
        // The board column gets a square board plus its clocks and status line; the tabs the rest.
        const int board = std::min(area.height() * 2 / 3, area.width() + 130);
        splitter_->setSizes({board, area.height() - board});
        // Side by side it was held wider than the screen; now it can fit (the browser's full screen page).
        if (isFullScreen()) QTimer::singleShot(0, this, [this] { setGeometry(screen()->geometry()); });
    } else {
        splitter_->setSizes({width() * 3 / 5, width() * 2 / 5});
    }
}

void MainWindow::connectPlayTab() {
    connect(play_, &PlayPanel::newGameDialogRequested, this, &MainWindow::openNewGameDialog);
    connect(play_, &PlayPanel::rematchRequested, this, &MainWindow::newGame);
    connect(play_, &PlayPanel::hintRequested, this, [this] { rankMoves(true); });
    connect(play_, &PlayPanel::flipRequested, this, &MainWindow::flipBoard);
    connect(play_, &PlayPanel::pauseRequested, this, &MainWindow::togglePause);
    connect(play_, &PlayPanel::resignRequested, this, &MainWindow::resignGame);
    connect(play_, &PlayPanel::switchSidesRequested, this, &MainWindow::switchSides);
    connect(play_, &PlayPanel::enginePlaysChanged, this, &MainWindow::setEnginePlays);
    connect(play_, &PlayPanel::gradeMovesChanged, this, [this](bool on) {
        settings_.coach = on;
        saveSettings();
    });
    connect(play_, &PlayPanel::shownPositionChanged, this, [this](bool stepped_forward) {
        hints_.clear();
        refreshBoard();
        if (stepped_forward) board_->animateMove(game_->game().moves()[static_cast<std::size_t>(play_->shownIndex() - 1)]);
        refreshStatus();
    });

    connect(review_, &ReviewPanel::boardChanged, this, &MainWindow::refreshBoard);
    connect(review_, &ReviewPanel::goToRequested, this, [this](int index) { play_->goTo(index); });
    connect(review_, &ReviewPanel::notesChanged, this, [this] { play_->updateNotes(review_->notes()); });
    connect(plan_, &PlanPanel::coachMessage, this, &MainWindow::setCoach);
    connect(plan_, &PlanPanel::planChanged, this, &MainWindow::refreshBoard);

    connect(ranking_, &MoveRanking::rankRequested, this, [this] { rankMoves(false); });
    connect(ranking_, &MoveRanking::hoverHints, this, [this](const std::vector<Square>& squares) {
        hints_ = squares;
        board_->setHints(hints_);
    });
    connect(ranking_, &MoveRanking::goodMovesFound, this, [this](const QString& html) {
        setCoach(html);
        refreshBoard();  // draws the arrows
    });
}

void MainWindow::connectOtherTabs() {
    connect(editor_, &PositionEditor::boardChanged, this, [this] {
        if (mode() == Mode::Editor) refreshBoard();
    });
    connect(editor_, &PositionEditor::flipRequested, this, &MainWindow::flipBoard);
    connect(editor_, &PositionEditor::playRequested, this, &MainWindow::startGame);
}

// Keyboard navigation through the game (Play tab).
void MainWindow::addKeyboardNavigation() {
    const auto navKey = [this](Qt::Key key, auto target) {
        auto* shortcut = new QShortcut(QKeySequence(key), this);
        connect(shortcut, &QShortcut::activated, this, [this, target] {
            if (mode() == Mode::Play) play_->goTo(target());
        });
    };
    navKey(Qt::Key_Left, [this] { return play_->shownIndex() - 1; });
    navKey(Qt::Key_Right, [this] { return play_->shownIndex() + 1; });
    navKey(Qt::Key_Home, [] { return 0; });
    navKey(Qt::Key_End, [this] { return static_cast<int>(game_->game().positions().size()) - 1; });
}

MainWindow::~MainWindow() {
    if (!scripted_) store_.qsettings().setValue("window/geometry", saveGeometry());
    disconnect(tabs_, nullptr, this, nullptr);  // tabs go away below: don't react to that
    delete new_game_dialog_;
    new_game_dialog_ = nullptr;
    delete plan_;  // unhooks the language model from game_ and drops its answers in flight
    plan_ = nullptr;
    // Stop the engines (joining their threads) first: after this no engine
    // thread can call into the controllers, so they can go safely.
    player_.set_target(nullptr);
    online_.reset();  // it holds the controller: before game_
    engines_.player.reset();
    engines_.coach.reset();
    engines_.analyst.reset();
    own_.reset();
    game_.reset();
}

// ============================================================================
// Tabs and the board
// ============================================================================

MainWindow::Mode MainWindow::mode() const {
    return tabs_ && tabs_->currentWidget()->isAncestorOf(editor_) ? Mode::Editor : Mode::Play;
}

void MainWindow::onTabChanged(int) {
    hints_.clear();
    switch (mode()) {
        case Mode::Play: flipped_ = game_->me() == Color::Black; break;
        case Mode::Editor: editor_->load(play_->shownPosition()); break;
    }
    refreshBoard();
    refreshStatus();
}

// A move made on the board goes to whatever the open tab is about.
void MainWindow::onBoardMove(Move m) {
    switch (mode()) {
        case Mode::Play:
            if (review_->tryMove(m)) return;  // a retry in the game review
            if (play_->showingLive() && game_->play(m) && online_) online_->localMoved();
            return;
        case Mode::Editor: return;
    }
}

// A click that isn't a move: the editor places pieces.
void MainWindow::onBoardSquare(Square s, Qt::MouseButton button) {
    if (mode() == Mode::Editor) editor_->onBoardSquare(s, button);
}

void MainWindow::flipBoard() {
    flipped_ = !flipped_;
    refreshBoard();
}

// ============================================================================
// Settings
// ============================================================================

void MainWindow::applySettings() {
    GameSettings gs = game_->settings();
    gs.level = std::clamp(options_.level - 1, 0, static_cast<int>(levels().size()) - 1);
    gs.time_control = options_.time.value_or(TimeControl{});
    gs.coach = !online_;
    gs.min_engine_delay = online_ ? Millis{0} : GameSettings{}.min_engine_delay;
    if (online_) gs.time_control = {};  // the host keeps the time (online::Session)
    game_->set_settings(gs);
    refreshOpponentInfo();
    board_->setTheme(ui::boardTheme(qs(settings_.theme)));
    for (QAction* a : theme_actions_) a->setChecked(a->text() == qs(settings_.theme));
}

void MainWindow::saveSettings() {
    if (!scripted_) settings_.save(store_);
}

void MainWindow::saveOptions() {
    if (!scripted_) options_.save(store_);
}

// ============================================================================
// Starting games: commands go to the GameController
// ============================================================================

void MainWindow::newGame() {
    const GameSetup setup = plan_game(options_, engines_.player != nullptr, rng_);
    engine_kind_ = setup.engine;
    QString text = QStringLiteral("<b>%1</b>").arg(qs(setup.description).toHtmlEscaped());
    if (!setup.engine_note.empty())
        text += QStringLiteral("<br><span style='color:#b26a00'>%1</span>").arg(qs(setup.engine_note).toHtmlEscaped());
    play_->setSummary(text);
    beginGame(Position::start(), setup.me);
}

void MainWindow::openNewGameDialog() {
    delete new_game_dialog_;  // a fresh one with the current options
    new_game_dialog_ = new NewGameDialog(options_, engines_.player != nullptr, this);
    connect(new_game_dialog_, &QDialog::accepted, this, [this] {
        options_ = new_game_dialog_->options();
        saveOptions();
        newGame();
    });
    if (scripted_) new_game_dialog_->show();  // --screenshot grabs it
    else new_game_dialog_->open();
}

void MainWindow::startGame(const Position& start, std::optional<Color> me) {
    const EngineChoice choice = choose_engine(options_.engine, engines_.player != nullptr);
    engine_kind_ = choice.engine;
    if (!me) {
        // The side to move is "mine" so the engine never starts; then it gets no side at all.
        play_->setSummary(tr("<b>From a position: you play both sides.</b>"));
        beginGame(start, start.side_to_move());
        flipped_ = false;  // White at the bottom, as in the editor
        setEnginePlays(~start.side_to_move(), false);
        return;
    }
    play_->setSummary(tr("<b>From a position: you play %1 against the %2 (level %3).</b>")
                          .arg(colorName(*me), qs(engine_name(engine_kind_)))
                          .arg(options_.level));
    beginGame(start, *me);
}

void MainWindow::beginGame(const Position& start, Color me) {
    leaveOnline();
    applySettings();
    player_.set_target(localOpponent());
    if (own_ && player_.target() == own_.get()) own_->new_game();
    refreshOpponentInfo();
    resetView(start, me, 0);
    setCoach(ui::gray(tr("Make a move and the coach will grade it.")));
    if (tabs_->currentIndex() != 0) tabs_->setCurrentIndex(0);
    game_->new_game(start, me);
}

void MainWindow::resetView(const Position& start, Color me, std::size_t plies_shown) {
    play_->startMoveList(start.fullmove_number(), start.side_to_move() == Color::Black);
    hints_.clear();
    flipped_ = me == Color::Black;
    ranking_->clear();
    shown_plies_ = plies_shown;
}

IEngine* MainWindow::localOpponent() {
    if (engine_kind_ == EngineKind::Stockfish && engines_.player) return engines_.player.get();
    const std::pair<int, bool> config{settings_.own_threads, settings_.own_nnue};
    if (!own_ || own_config_ != config) {
        search::EvalSetup eval = search::make_evaluator({.use_nnue = settings_.own_nnue, .eval_file = {}});
        search::Options options;
        options.threads = settings_.own_threads;
        if (own_ && player_.target() == own_.get()) player_.set_target(nullptr);  // cancels its pending search
        own_ = std::make_unique<OwnEngine>(options, std::move(eval.evaluator));
        own_config_ = config;
        own_description_ = eval.description;
    }
    return own_.get();
}

QString MainWindow::opponentName() const {
    if (online_) return tr("Your friend");
    if (own_ && player_.target() == own_.get()) return tr("Chess engine");
    return tr("Stockfish");
}

void MainWindow::refreshOpponentInfo() {
    QString text;
    if (engine_kind_ == EngineKind::Own || !engines_.player) {
        const QString eval = settings_.own_nnue ? tr("NNUE") : tr("PeSTO");
        text = tr("Chess engine: %1 evaluation, %2 thread(s).").arg(eval).arg(settings_.own_threads);
        if (own_ && own_config_ == std::pair{settings_.own_threads, settings_.own_nnue})
            text += " " + tr("Loaded: %1.").arg(qs(own_description_));
        else
            text += " " + tr("From the next game.");
    } else {
        text = tr("Stockfish, held back to the level below.");
    }
#ifndef CHESS_WEB
    if (!engines_.player) text += " " + tr("Stockfish was not found: the coach is the Chess engine too.");
#endif
    play_->setOpponentInfo(text);
}

void MainWindow::setOpponent(const QString& opponent) {
    if (opponent != "own" && opponent != "stockfish") return;
    options_.engine = opponent == "own" || !engines_.player ? EngineKind::Own : EngineKind::Stockfish;
    saveOptions();
    newGame();
}

// ============================================================================
// Playing
// ============================================================================

void MainWindow::togglePause() {
    if (game_->paused()) game_->resume();
    else game_->pause();
    refreshControls();
    refreshStatus();
}

void MainWindow::resignGame() {
    if (scripted_) {
        if (online_) online_->resign();
        else game_->resign();
        return;
    }
    // open(), not exec(): the browser build can't block in a nested event loop.
    auto* box = new QMessageBox(QMessageBox::Question, tr("Resign"), tr("Resign this game?"), QMessageBox::Yes | QMessageBox::No, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    connect(box, &QMessageBox::finished, this, [this](int answer) {
        if (answer != QMessageBox::Yes) return;
        if (online_) online_->resign();
        else game_->resign();
    });
    box->open();
}

void MainWindow::rankMoves(bool good_only) {
    if (online_) return;  // no help against a person
    const Position& pos = play_->shownPosition();
    ranking_->rank(pos, good_only, engines_.coach_name);
}

void MainWindow::switchSides() {
    if (mode() != Mode::Play || !game_->switch_sides()) return;
    flipped_ = game_->me() == Color::Black;
    hints_.clear();
    ranking_->clear();
    setCoach(tr("You switched sides: you now play <b>%1</b>, and %2 plays your old position.")
                 .arg(colorName(game_->me()), opponentName()));
    refreshBoard();
    refreshStatus();
}

void MainWindow::setEnginePlays(Color side, bool engine) {
    if (mode() != Mode::Play || !game_->set_engine_plays(side, engine)) {
        refreshControls();  // put the box back
        return;
    }
    const bool white = game_->engine_plays(Color::White);
    const bool black = game_->engine_plays(Color::Black);
    hints_.clear();
    if (!white && !black) setCoach(tr("You play <b>both sides</b>. Tick a side under <i>Engine plays</i> to hand it to the engine."));
    else if (white && black) setCoach(tr("The engine plays <b>both sides</b>: watch where it goes. Untick a side to take it back."));
    else setCoach(tr("The engine plays <b>%1</b>, you play <b>%2</b>.").arg(colorName(white ? Color::White : Color::Black),
                                                                             colorName(white ? Color::Black : Color::White)));
    refreshBoard();
    refreshStatus();
}

void MainWindow::setCoach(const QString& html) { play_->setCoach(html); }

// ============================================================================
// GameListener: the controller tells us what changed (UI thread)
// ============================================================================

void MainWindow::state_changed(GameState, GameState) {
    review_->refresh();
    refreshBoard();
    refreshStatus();
    plan_->refresh();
}

void MainWindow::position_changed() {
    play_->followGame();
    hints_.clear();
    refreshBoard();
    const Game& g = game_->game();
    const std::size_t plies = g.moves().size();
    // Slide the engine's move in (the player's own move is already where they dropped it).
    if (plies == shown_plies_ + 1 && game_->engine_plays(~g.position().side_to_move())) board_->animateMove(g.moves().back());
    if (plies < shown_plies_) setCoach(ui::gray(tr("Move taken back. Try to find a better one!")));
    shown_plies_ = plies;
    if (!ranking_->fen().empty() && ranking_->fen() != play_->shownPosition().fen()) ranking_->clear();
    plan_->refresh();
}

void MainWindow::analysis_ready(const std::string& fen) {
    review_->analysisReady();
    if (fen == play_->shownPosition().fen()) refreshEval();
    if (fen == game_->game().position().fen()) plan_changed();  // the plan's cost needs this analysis too
}

void MainWindow::feedback_ready(std::size_t ply) {
    play_->updateNotes(review_->notes());
    if (ply + 2 >= game_->notes().size()) play_->showFeedback(ply);  // the player's latest move
}

void MainWindow::draw_answered(bool accepted) {
    setCoach(accepted ? tr("%1 <b>accepts</b> your draw offer.").arg(opponentName())
                      : tr("%1 <b>declines</b> the draw: it thinks it is better. Play on!").arg(opponentName()));
}

void MainWindow::engine_error(const std::string& what) {
    status_->setText(tr("Engine problem: %1").arg(qs(what)));
}

void MainWindow::plan_changed() {
    plan_->refresh();
    refreshBoard();
}

// ============================================================================
// Refreshing widgets from state
// ============================================================================

void MainWindow::refreshBoard() {
    board_->setFlipped(flipped_);
    eval_bar_->setFlipped(flipped_);
    board_->setEditMode(mode() == Mode::Editor);
    switch (mode()) {
        case Mode::Play: {
            review_->showPly(play_->shownIndex());  // the review explains the move shown (and leaves a line or retry when it changes)
            const Position& shown = play_->shownPosition();
            board_->setPosition(shown);
            const int idx = play_->shownIndex();
            board_->setLastMove(idx > 0 ? std::optional(game_->game().moves()[static_cast<std::size_t>(idx - 1)]) : std::nullopt);
            const auto movable = game_->my_turn() && play_->showingLive() ? std::optional(game_->game().position().side_to_move()) : std::nullopt;
            board_->setMovableColor(movable);
            if (const auto own = review_->boardPosition()) {  // the review shows a line or a retry
                board_->setPosition(*own);
                board_->setLastMove(review_->boardLastMove());
                board_->setMovableColor(review_->movableColor());
            } else if (review_->active()) {
                board_->setMovableColor(review_->movableColor());  // reviewing: move a piece to play on from the position shown
            }
            break;
        }
        case Mode::Editor:
            board_->setPieces(editor_->pieces());
            board_->setLastMove(std::nullopt);
            board_->setMovableColor(std::nullopt);
            break;
    }
    board_->setHints(hints_);
    // Arrows (Play tab): the good moves Hint found, then the plans' arrows.
    std::vector<BoardWidget::Arrow> arrows;
    if (mode() == Mode::Play) arrows = ranking_->arrowsFor(play_->shownPosition().fen());
    if (mode() == Mode::Play && play_->showingLive())
        for (const auto& a : plan_->arrows()) arrows.push_back(a);
    if (mode() == Mode::Play)
        for (const auto& a : review_->arrows()) arrows.push_back(a);
    board_->setArrows(std::move(arrows));
    refreshEval();
    refreshControls();
    refreshClocks();
}

void MainWindow::refreshEval() {
    if (online_) return;  // hidden: no evaluation against a person
    if (mode() == Mode::Editor) {
        eval_bar_->setScore(std::nullopt);
        return;
    }
    const Position& pos = play_->shownPosition();
    if (pos.legal_moves().empty()) {
        if (pos.in_check()) eval_bar_->setMated(pos.side_to_move());
        else eval_bar_->setScore(Score::cp(0));
        return;
    }
    const SearchResult* a = game_->analysis(pos.fen());
    if (!a) {
        game_->request_analysis(pos.fen(), 400ms);
        return;  // keep showing the previous value until the new one arrives
    }
    if (const auto s = a->score()) eval_bar_->setScore(whiteView(pos, *s));
}

void MainWindow::refreshControls() {
    const bool play = mode() == Mode::Play;
    play_->refreshControls(play);
    plan_->refreshControls(play);
    // The Game menu mirrors the Play tab's buttons.
    act_hint_->setEnabled(play_->canHint());
    act_undo_->setEnabled(play_->canTakeBack());
    act_redo_->setEnabled(play_->canRedo());
    act_draw_->setEnabled(play_->canOfferDraw());
    act_resign_->setEnabled(play_->canResign());
    act_pause_->setEnabled(play_->canPause());
    act_pause_->setText(game_->paused() ? tr("Resume") : tr("Pause"));
}

void MainWindow::refreshStatus() {
    switch (mode()) {
        case Mode::Editor: status_->setText(tr("Editing a position.")); break;
        case Mode::Play: status_->setText(play_->status(opponentName())); break;
    }
    if (mode() == Mode::Play && online_) {
        const online::Session& s = online_->session();
        if (!s.setup()) status_->setText(tr("Joining your friend's game…"));
        else if (!s.joined()) status_->setText(tr("Waiting for your friend to open the invite link…"));
        else if (s.connection() == online::Connection::Reconnecting) status_->setText(status_->text() + tr(" (reconnecting…)"));
        else if (s.connection() == online::Connection::Connecting) status_->setText(status_->text() + tr(" (connecting…)"));
        else if (s.peer_silent()) status_->setText(tr("Waiting for your friend to reconnect…"));
    }
    // The result is the one line that says why nothing moves any more: make it stand out.
    const bool over = mode() == Mode::Play && game_->state() == GameState::GameOver && !game_->reviewing();
    status_->setStyleSheet(over ? "QLabel { background: #8e44ad; color: white; font-weight: bold; border-radius: 4px; padding: 4px; }"
                                : QString());
}

void MainWindow::refreshClocks() {
    // Online, the host keeps the time (the session); otherwise the controller's clock.
    const ChessClock& c = game_->clock();
    const std::optional<online::GameSetup> setup = online_ ? online_->session().setup() : std::nullopt;
    const online::ClockState oc = online_ ? online_->session().clocks() : online::ClockState{};
    const bool show = mode() == Mode::Play && (online_ ? setup && setup->time_control.enabled() : c.enabled());
    clock_top_->setVisible(show);
    clock_bottom_->setVisible(show);
    if (!show) return;
    const auto remaining = [&](Color side) { return online_ ? (side == Color::White ? oc.white : oc.black) : c.remaining(side); };
    const auto running = [&](Color side) { return online_ ? oc.running && oc.active == side : c.running() && c.active() == side; };
    const Color bottom = flipped_ ? Color::Black : Color::White;
    const auto paint = [&](QLabel* label, Color side) {
        const bool active = running(side);
        const bool low = remaining(side) < std::chrono::seconds(20);
        label->setText(QStringLiteral("%1  %2").arg(side == Color::White ? QStringLiteral("♔") : QStringLiteral("♚"), qs(format_clock(remaining(side)))));
        const QString background = active ? (low ? QStringLiteral("#c62828") : QStringLiteral("#2e3b2e")) : QStringLiteral("#e8e8e8");
        const QString foreground = active ? QStringLiteral("white") : QStringLiteral("#333");
        label->setStyleSheet(QStringLiteral("padding: 2px 10px; border-radius: 4px; background: %1; color: %2;").arg(background, foreground));
    };
    paint(clock_bottom_, bottom);
    paint(clock_top_, ~bottom);
}

// ============================================================================
// Online: a game against a friend (OnlineGame keeps the session)
// ============================================================================

void MainWindow::setOnlineEndpoints(const QUrl& broker, const QString& page) {
    broker_ = broker;
    invite_page_ = page;
}

void MainWindow::openOnlineDialog() {
    auto* dialog = new OnlineDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setMaximumWidth(std::max(width(), 320));  // a phone's browser window: never wider than the screen
    connect(dialog, &OnlineDialog::hostRequested, this, [this, dialog](online::GameSetup setup) {
        dialog->showInvite(hostOnline(setup));
    });
    connect(dialog, &OnlineDialog::joinRequested, this, &MainWindow::joinOnline);
    dialog->open();
}

void MainWindow::createOnline(online::Role role, const online::Invite& invite) {
    leaveOnline();
    online_ = std::make_unique<OnlineGame>(role, invite, broker_.isEmpty() ? QUrl(net::MqttTransport::kDefaultBroker) : broker_,
                                           *game_, this);
    connect(online_.get(), &OnlineGame::ready, this, &MainWindow::beginOnlineGame);
    connect(online_.get(), &OnlineGame::changed, this, [this] {
        saveOnline();
        refreshClocks();
        refreshStatus();
        refreshControls();
    });
}

QString MainWindow::hostOnline(const online::GameSetup& setup) {
    const online::Invite invite = online::make_invite();
    createOnline(online::Role::Host, invite);
    online_->start(setup);
    saveOnline();  // the friend may open the link after a restart
    return qs(online::invite_link(invite, invite_page_.isEmpty() ? online::DefaultPageUrl : invite_page_.toStdString()));
}

bool MainWindow::resumeOnline() {
    QSettings& settings = store_.qsettings();
    const auto save = online::decode_save(settings.value("online/host").toString().toStdString());
    if (!save || save->result.outcome != Outcome::Ongoing) {
        settings.remove("online/host");  // nothing to go back to
        return false;
    }
    createOnline(online::Role::Host, save->invite);
    if (online_->resume(*save)) return true;
    leaveOnline();
    return false;
}

void MainWindow::saveOnline() {
    if (!online_ || online_->role() != online::Role::Host || scripted_) return;
    QSettings& settings = store_.qsettings();
    settings.setValue("online/host", QString::fromStdString(online_->saveText()));
    settings.sync();  // now: a closing browser tab doesn't wait for later
}

void MainWindow::joinOnline(const online::Invite& invite) {
    createOnline(online::Role::Guest, invite);
    play_->setSummary(tr("<b>Joining your friend's game…</b>"));
    online_->start();
    refreshStatus();
}

void MainWindow::beginOnlineGame(Color me) {
    applySettings();  // online rules: no coach, no engine delay, the host's clocks
    player_.set_target(&online_->opponent());
    play_->setOnline(true);
    plan_->setOnline(true);
    applyBoardOnly();
    const online::GameSetup setup = online_->session().setup().value_or(online::GameSetup{});
    const QString time = setup.time_control.enabled() ? qs(format_time_control(setup.time_control)) : tr("untimed");
    play_->setSummary(tr("<b>Online: you play %1 against your friend (%2)</b>").arg(colorName(me), time));
    play_->setOpponentInfo(online_->role() == online::Role::Host ? tr("You invited them: Game > Copy invite link to send it again.")
                                                                 : tr("You joined their game."));
    act_copy_invite_->setEnabled(online_->role() == online::Role::Host);
    resetView(Position::start(), me, 0);
    setCoach(QString());
    if (tabs_->currentIndex() != 0) tabs_->setCurrentIndex(0);
    game_->new_game(Position::start(), me);
}

void MainWindow::leaveOnline() {
    if (!online_) return;
    if (online_->role() == online::Role::Host && !scripted_) store_.qsettings().remove("online/host");
    player_.set_target(nullptr);  // cancels the controller's wait for the friend
    online_.reset();
    play_->setOnline(false);
    plan_->setOnline(false);
    act_copy_invite_->setEnabled(false);
    applyBoardOnly();
}

std::string MainWindow::onlineStateJson() const { return online_ ? online_->stateJson() : "{}"; }

void MainWindow::dropOnlineForTest() {
    if (online_) online_->dropConnectionForTest();
}

bool MainWindow::playUci(const std::string& uci) {
    const auto m = parse_uci(game_->game().position(), uci);
    if (!m || mode() != Mode::Play || !game_->play(*m)) return false;
    if (online_) online_->localMoved();
    return true;
}

// ============================================================================
// Saving and opening games (PGN files)
// ============================================================================

void MainWindow::saveGame() {
    const auto player = [this](Color side) { return game_->engine_plays(side) ? opponentName().toStdString() : std::string("You"); };
    const std::string pgn = save_pgn(*game_, player(Color::White), player(Color::Black));
#ifdef CHESS_WEB
    // A browser page can't write files: the browser downloads it.
    QFileDialog::saveFileContent(QByteArray::fromStdString(pgn), QStringLiteral("game.pgn"), this);
#else
    const QString path = QFileDialog::getSaveFileName(this, tr("Save game"), {}, tr("PGN files (*.pgn)"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text) || file.write(pgn.data(), static_cast<qint64>(pgn.size())) < 0)
        warn(this, tr("Save game"), tr("Could not write %1: %2").arg(path, file.errorString()));
#endif
}

void MainWindow::openGame(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        warn(this, tr("Open game"), tr("Could not read %1: %2").arg(path, file.errorString()));
        return;
    }
    openPgn(file.readAll());
}

void MainWindow::openPgn(const QByteArray& pgn) {
    const auto opened = open_pgn(pgn.toStdString());
    if (!opened) {
        warn(this, tr("Open game"), qs(opened.error()));
        return;
    }
    // "You" at the bottom; White unless you played Black only.
    const Color me = opened->black == "You" && opened->white != "You" ? Color::Black : Color::White;
    player_.set_target(localOpponent());
    resetView(opened->game.start_position(), me, opened->game.moves().size());  // nothing to animate
    play_->setSummary(tr("<b>%1 vs %2</b>").arg(qs(opened->white).toHtmlEscaped(), qs(opened->black).toHtmlEscaped()));
    tabs_->setCurrentIndex(0);
    if (opened->outcome == Outcome::Ongoing) {
        setCoach(tr("An unfinished game: play on from here against the %1.").arg(qs(engine_name(engine_kind_))));
        game_->resume_game(opened->game, me);
        return;
    }
    setCoach(ui::gray(tr("%1. Step through it with the arrows; the coach grades every move.").arg(qs(result_string(opened->outcome)))));
    game_->review(opened->game, me, {opened->outcome, Ending::None});
    play_->goTo(0);
}

// ============================================================================
// The --screenshot smoke test (ScriptRunner)
// ============================================================================

void MainWindow::runScript(Script script) {
    scripted_ = true;  // nothing it does is saved
    new ScriptRunner(*this, std::move(script));  // a child of the window
}
