#include "ui/main_window.hpp"

#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QPainter>
#include <QShortcut>
#include <QStandardPaths>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <format>

#include "app/levels.hpp"
#include "app/practice.hpp"
#include "app/puzzle_run.hpp"
#include "app/ranking.hpp"
#include "core/notation.hpp"
#include "ui/board_widget.hpp"
#include "ui/eval_bar.hpp"
#include "ui/move_list_model.hpp"
#include "ui/move_list_view.hpp"
#include "ui/new_game_dialog.hpp"
#include "ui/player_bar.hpp"
#include "ui/practice_panel.hpp"
#include "ui/style.hpp"
#include "search/nnue_evaluator.hpp"
#ifdef CHESSCPP_HAS_GAMES_DB
#include <QDir>
#include "storage/sqlite_repository.hpp"
#include "ui/games_panel.hpp"
#endif
#ifdef CHESSCPP_HAS_ONLINE
#include "ui/online_dialog.hpp"
#endif

using namespace chess;
using namespace std::chrono_literals;
using ui::qs;

namespace {

QString gradeTag(Grade g, const QString& prefix = {}) {
    return QStringLiteral("<span style='color:%1;font-weight:bold'>%2 %3%4</span>")
        .arg(ui::gradeColor(g), qs(grade_symbol(g)), prefix, qs(grade_name(g)));
}

QString colorName(Color c) { return c == Color::White ? QObject::tr("White") : QObject::tr("Black"); }

QString pieceGlyph(Piece p) {
    static const char16_t white[] = u"♔♕♖♗♘♙";  // K Q R B N P
    static const char16_t black[] = u"♚♛♜♝♞♟";
    int i = 0;
    switch (p.type) {
        case PieceType::King: i = 0; break;
        case PieceType::Queen: i = 1; break;
        case PieceType::Rook: i = 2; break;
        case PieceType::Bishop: i = 3; break;
        case PieceType::Knight: i = 4; break;
        case PieceType::Pawn: i = 5; break;
        case PieceType::None: return {};
    }
    return QString(QChar(p.color == Color::White ? white[i] : black[i]));
}

// Score of a position from White's point of view (engines report the side to move's view).
Score whiteView(const Position& pos, Score s) { return pos.side_to_move() == Color::White ? s : s.flipped(); }

// `them`: the opponent's name ("Stockfish", "ChessCpp engine", an online user).
QString endMessage(const GameEnd& e, Color me, const QString& them) {
    const bool i_won = (e.outcome == Outcome::WhiteWins) == (me == Color::White);
    switch (e.ending) {
        case Ending::Checkmate: return i_won ? QObject::tr("Checkmate — you win! \U0001F389") : QObject::tr("Checkmate — %1 wins.").arg(them);
        case Ending::Stalemate: return QObject::tr("Stalemate — draw.");
        case Ending::FiftyMoveRule: return QObject::tr("Draw by the 50-move rule.");
        case Ending::ThreefoldRepetition: return QObject::tr("Draw by threefold repetition.");
        case Ending::InsufficientMaterial: return QObject::tr("Draw — insufficient material.");
        case Ending::Resignation: return i_won ? QObject::tr("%1 resigned — you win!").arg(them) : QObject::tr("You resigned. %1 wins.").arg(them);
        case Ending::DrawAgreed: return QObject::tr("Draw agreed.");
        case Ending::Timeout:
            if (e.outcome == Outcome::Draw) return QObject::tr("Time is up, but nobody can mate: draw.");
            return i_won ? QObject::tr("%1 ran out of time — you win!").arg(them) : QObject::tr("Your time is up — %1 wins.").arg(them);
        case Ending::VariantWin:  // track 13
            switch (e.variant) {
                case VariantEnd::KingOfTheHill:
                    return i_won ? QObject::tr("Your king reached the centre — you win! \U0001F389")
                                 : QObject::tr("%1's king reached the centre — %1 wins.").arg(them);
                case VariantEnd::ThreeChecks:
                    return i_won ? QObject::tr("Third check — you win! \U0001F389") : QObject::tr("%1 gave the third check — %1 wins.").arg(them);
                case VariantEnd::KingExploded:
                    return i_won ? QObject::tr("%1's king exploded — you win! \U0001F389").arg(them)
                                 : QObject::tr("Your king exploded — %1 wins.").arg(them);
                case VariantEnd::None: break;
            }
            break;
        case Ending::None: break;
    }
    // A stored game (or a result decided elsewhere) without a known reason.
    switch (e.outcome) {
        case Outcome::WhiteWins: return QObject::tr("White won (1-0).");
        case Outcome::BlackWins: return QObject::tr("Black won (0-1).");
        case Outcome::Draw: return QObject::tr("Draw (½-½).");
        case Outcome::Ongoing: break;
    }
    return QObject::tr("Game over.");
}

// Track 13: the practice scenarios, built into the app as a resource.
std::vector<Scenario> loadScenarios() {
    QFile file(":/data/scenarios.json");
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QByteArray json = file.readAll();
    auto scenarios = parse_scenarios(std::string_view(json.constData(), static_cast<std::size_t>(json.size())));
    if (!scenarios) {
        qWarning("ChessCpp: scenarios.json: %s", scenarios.error().c_str());
        return {};
    }
    return std::move(*scenarios);
}

}  // namespace

// ============================================================================
// Construction
// ============================================================================

MainWindow::MainWindow(Engines engines, std::vector<Lesson> lessons, QWidget* parent)
    : QMainWindow(parent), engines_(std::move(engines)), settings_(AppSettings::load(store_)), options_(NewGameOptions::load(store_)) {
    setWindowTitle(tr("ChessCpp"));
    if (!engines_.player && options_.engine == EngineKind::Stockfish) options_.engine = EngineKind::Own;
    IEngine* coach = engines_.coach.get();
#ifdef CHESSCPP_HAS_GAMES_DB
    openGamesDatabase();
    if (caching_coach_) coach = caching_coach_.get();
#endif
    // Track 13: Stockfish coaches standard chess and Chess960; our engine the other variants.
    if (!coach->supports(Variant::Crazyhouse) || !engines_.analyst->supports(Variant::Crazyhouse)) {
        search::Options options;
        options.threads = 2;
        variant_coach_ = std::make_unique<OwnEngine>(options);
    }
    if (!engines_.analyst->supports(Variant::Crazyhouse)) practice_own_ = std::make_unique<OwnEngine>();
    coach_router_ = std::make_unique<VariantRouter>(*coach, variant_coach_.get());
    analyst_router_ = std::make_unique<VariantRouter>(*engines_.analyst, variant_coach_.get());
    practice_router_ = std::make_unique<VariantRouter>(*engines_.analyst, practice_own_.get());
    game_ = std::make_unique<GameController>(player_, *coach_router_, executor_, clock_source_);
    game_->add_listener(this);
#ifdef CHESSCPP_HAS_GAMES_DB
    if (games_db_) {
        autosaver_ = std::make_unique<GameAutosaver>(*game_, *games_db_);
        autosaver_->on_saved = [this](storage::GameId) {
            if (games_panel_) games_panel_->refresh();
        };
        autosaver_->on_error = [this](const std::string& e) { status_->setText(tr("Could not save the game: %1").arg(qs(e))); };
    }
#endif
#ifdef CHESSCPP_HAS_ONLINE
    online_ = std::make_unique<OnlineGameController>(*game_, executor_);
    online_->add_listener(this);
#endif
    lesson_ = std::make_unique<LessonController>(std::move(lessons), executor_);
    lesson_->set_listener(this);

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
    bar_top_ = new PlayerBar;
    bar_bottom_ = new PlayerBar;
    auto* left = new QWidget;
    auto* leftLayout = new QVBoxLayout(left);
    // Above and below the board: the variant strip (pockets, checks) and the clock.
    const auto edgeRow = [](PlayerBar* bar, QLabel* clock) {
        auto* row = new QHBoxLayout;
        row->addWidget(bar, 1);
        row->addStretch(0);
        row->addWidget(clock);
        return row;
    };
    leftLayout->addLayout(edgeRow(bar_top_, clock_top_));
    leftLayout->addLayout(boardRow, 1);
    leftLayout->addLayout(edgeRow(bar_bottom_, clock_bottom_));
    leftLayout->addWidget(status_);

    buildMenus();  // before the tabs: their controls mirror the menu actions
    tabs_ = new QTabWidget;
    tabs_->addTab(buildPlayTab(), tr("Play"));
    tabs_->addTab(buildLessonsTab(), tr("Lessons"));
    editor_tab_ = buildEditorTab();
    tabs_->addTab(editor_tab_, tr("Position editor"));
#ifdef CHESSCPP_HAS_GAMES_DB
    if (games_db_) {
        games_panel_ = new GamesPanel(*games_db_, QDir::toNativeSeparators(games_path_));
        connect(games_panel_, &GamesPanel::openRequested, this, &MainWindow::openStoredGame);
        tabs_->addTab(games_panel_, tr("Games"));
    }
#endif
    // Track 13: practice scenarios and the puzzle run (the last tab, so the
    // older tabs keep their --tab numbers).
    practice_ = new PracticePanel(loadScenarios(), puzzles_from(lesson_->lessons()), *practice_router_, executor_, clock_source_,
                                  store_.qsettings());
    tabs_->addTab(practice_, tr("Practice"));
    connect(practice_, &PracticePanel::boardChanged, this, [this](bool animate) {
        if (mode() != Mode::Practice) return;
        hints_ = practice_->hints();
        flipped_ = practice_->orientation() == Color::Black;
        refreshBoard();
        if (animate)
            if (const auto m = practice_->lastMove()) board_->animateMove(*m);
        refreshStatus();
    });
    tabs_->setMinimumWidth(400);

    auto* splitter = new QSplitter;
    splitter->addWidget(left);
    splitter->addWidget(tabs_);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    setCentralWidget(splitter);
    resize(1220, 800);

    connect(tabs_, &QTabWidget::currentChanged, this, &MainWindow::onTabChanged);
    connect(board_, &BoardWidget::moveChosen, this, &MainWindow::onBoardMove);
    connect(board_, &BoardWidget::squareClicked, this, &MainWindow::onEditorSquare);
    for (PlayerBar* bar : {bar_top_, bar_bottom_}) {
        connect(bar, &PlayerBar::pocketPieceClicked, board_, &BoardWidget::setDropPiece);
        connect(board_, &BoardWidget::dropPieceChanged, bar, &PlayerBar::setSelected);
    }

    // Keyboard navigation through the game (Play tab).
    const auto navKey = [this](QKeySequence key, auto target) {
        auto* sc = new QShortcut(key, this);
        connect(sc, &QShortcut::activated, this, [this, target] {
            if (mode() == Mode::Play) goTo(target(this));
        });
    };
    navKey(QKeySequence(Qt::Key_Left), [](MainWindow* w) { return w->shownIndex() - 1; });
    navKey(QKeySequence(Qt::Key_Right), [](MainWindow* w) { return w->shownIndex() + 1; });
    navKey(QKeySequence(Qt::Key_Home), [](MainWindow*) { return 0; });
    navKey(QKeySequence(Qt::Key_End), [](MainWindow* w) { return static_cast<int>(w->game_->game().positions().size()) - 1; });

    // The clocks are read, not pushed: a timer asks the controller ten times a second.
    clock_timer_ = new QTimer(this);
    connect(clock_timer_, &QTimer::timeout, this, [this] {
        game_->tick();
        refreshClocks();
        practice_->tick();
    });
    clock_timer_->start(100);

    if (const auto geometry = store_.qsettings().value("window/geometry").toByteArray(); !geometry.isEmpty()) restoreGeometry(geometry);
    applySettings();
    newGame();
}

MainWindow::~MainWindow() {
    if (!scripted_) store_.qsettings().setValue("window/geometry", saveGeometry());
    delete new_game_dialog_;
    new_game_dialog_ = nullptr;
    delete practice_;  // its controller uses practice_router_ and clock_source_, which go first
    practice_ = nullptr;
#ifdef CHESSCPP_HAS_ONLINE
    // The dialog listens to the online controller; the controller listens to
    // the GameController and owns the net thread (joined here).
    delete online_dialog_;
    online_dialog_ = nullptr;
    online_.reset();
#endif
#ifdef CHESSCPP_HAS_GAMES_DB
    autosaver_.reset();
#endif
    // Stop the engines (joining their threads) first: after this no engine
    // thread can call into the controllers, so they can go safely.
    player_.set_target(nullptr);
    engines_.player.reset();
    engines_.coach.reset();
    engines_.analyst.reset();
    own_.reset();
    variant_coach_.reset();
    practice_own_.reset();
    game_.reset();
    lesson_.reset();
}

void MainWindow::buildMenus() {
    QMenu* gameMenu = menuBar()->addMenu(tr("&Game"));
    gameMenu->addAction(tr("&New game…"), QKeySequence::New, this, &MainWindow::openNewGameDialog);
    gameMenu->addAction(tr("&Rematch"), QKeySequence(Qt::CTRL | Qt::Key_R), this, &MainWindow::newGame);
#ifdef CHESSCPP_HAS_ONLINE
    gameMenu->addAction(tr("Play &online…"), QKeySequence(Qt::CTRL | Qt::Key_O), this, &MainWindow::openOnline);
#endif
    act_undo_ = gameMenu->addAction(tr("&Take back"), QKeySequence::Undo, this, [this] { game_->undo(); });
    act_redo_ = gameMenu->addAction(tr("&Redo"), QKeySequence::Redo, this, [this] { game_->redo(); });
    act_hint_ = gameMenu->addAction(tr("&Hint"), QKeySequence(Qt::Key_H), this, [this] {
        if (mode() == Mode::Lessons) lessonHint();
        else if (mode() == Mode::Practice) practice_->hint();
        else game_->hint();
    });
    gameMenu->addSeparator();
    act_draw_ = gameMenu->addAction(tr("Offer &draw"), this, [this] { game_->offer_draw(); });
    act_resign_ = gameMenu->addAction(tr("Re&sign"), this, &MainWindow::resignGame);
    act_pause_ = gameMenu->addAction(tr("&Pause"), QKeySequence(Qt::Key_P), this, &MainWindow::togglePause);
    gameMenu->addSeparator();
    gameMenu->addAction(tr("&Flip board"), QKeySequence(Qt::Key_F), this, [this] {
        flipped_ = !flipped_;
        refreshBoard();
    });
    gameMenu->addSeparator();
    gameMenu->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

    QMenu* view = menuBar()->addMenu(tr("&View"));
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
    engine->addAction(tr("Choose &Stockfish…"), this, [this] {
        const QString exe = QFileDialog::getOpenFileName(this, tr("Where is Stockfish?"), qs(settings_.engine_path));
        if (exe.isEmpty()) return;
        settings_.engine_path = exe.toStdString();
        saveSettings();
        QMessageBox::information(this, tr("Engine"), tr("ChessCpp will use this engine the next time it starts."));
    });
    engine->addSeparator();
    // Our own engine (track 9): threads (Lazy SMP) and evaluation (NNUE, track 10).
    QMenu* threads = engine->addMenu(tr("ChessCpp engine: &threads"));
    auto* threadGroup = new QActionGroup(this);
    for (int n : {1, 2, 4, 8}) {
        QAction* a = threads->addAction(QString::number(n));
        a->setCheckable(true);
        a->setChecked(n == settings_.own_threads);
        threadGroup->addAction(a);
        thread_actions_.push_back(a);
        connect(a, &QAction::triggered, this, [this, n] {
            settings_.own_threads = n;
            saveSettings();
            refreshOpponentInfo();
        });
    }
    act_nnue_ = engine->addAction(tr("ChessCpp engine: &NNUE evaluation"));
    act_nnue_->setCheckable(true);
    act_nnue_->setChecked(settings_.own_nnue);
    act_nnue_->setToolTip(tr("Off: the hand-written PeSTO evaluation"));
    connect(act_nnue_, &QAction::toggled, this, [this](bool on) {
        settings_.own_nnue = on;
        saveSettings();
        refreshOpponentInfo();
    });
}

QWidget* MainWindow::buildPlayTab() {
    auto* tab = new QWidget;
    auto* layout = new QVBoxLayout(tab);

    // Track 13: the game is set up in the New game dialog; the tab says what it is.
    game_summary_ = new QLabel;
    game_summary_->setWordWrap(true);
    game_summary_->setTextFormat(Qt::RichText);
    opponent_info_ = new QLabel;
    opponent_info_->setStyleSheet("color: gray");
    opponent_info_->setWordWrap(true);
    auto* setupRow = new QHBoxLayout;
    auto* new_game_dialog = new QPushButton(tr("New game…"));
    new_game_dialog->setToolTip(tr("Variant, side, time control, opponent, strength, handicap (Ctrl+N)"));
    connect(new_game_dialog, &QPushButton::clicked, this, &MainWindow::openNewGameDialog);
    setupRow->addWidget(new_game_dialog, 1);
#ifdef CHESSCPP_HAS_ONLINE
    auto* online = new QPushButton(tr("Play online…"));
    connect(online, &QPushButton::clicked, this, &MainWindow::openOnline);
    setupRow->addWidget(online);
#endif
    layout->addWidget(game_summary_);
    layout->addWidget(opponent_info_);
    layout->addLayout(setupRow);

    auto* buttons = new QGridLayout;
    auto* new_game = new QPushButton(tr("Rematch"));
    new_game->setToolTip(tr("A new game with the same settings (Ctrl+R)"));
    take_back_ = new QPushButton(tr("Take back"));
    redo_ = new QPushButton(tr("Redo"));
    hint_ = new QPushButton(tr("Hint"));
    auto* flip = new QPushButton(tr("Flip board"));
    pause_ = new QPushButton(tr("Pause"));
    draw_ = new QPushButton(tr("Offer draw"));
    resign_ = new QPushButton(tr("Resign"));
    buttons->addWidget(new_game, 0, 0);
    buttons->addWidget(take_back_, 0, 1);
    buttons->addWidget(redo_, 0, 2);
    buttons->addWidget(hint_, 0, 3);
    buttons->addWidget(flip, 1, 0);
    buttons->addWidget(pause_, 1, 1);
    buttons->addWidget(draw_, 1, 2);
    buttons->addWidget(resign_, 1, 3);
    layout->addLayout(buttons);
    take_back_->setToolTip(tr("Take back your last move (Ctrl+Z)"));
    redo_->setToolTip(tr("Replay a move you took back (Ctrl+Y)"));
    hint_->setToolTip(tr("H"));
    pause_->setToolTip(tr("Pause or resume the game and the clocks (P)"));
    connect(new_game, &QPushButton::clicked, this, &MainWindow::newGame);
    connect(take_back_, &QPushButton::clicked, this, [this] { game_->undo(); });
    connect(redo_, &QPushButton::clicked, this, [this] { game_->redo(); });
    connect(hint_, &QPushButton::clicked, this, [this] { game_->hint(); });
    connect(pause_, &QPushButton::clicked, this, &MainWindow::togglePause);
    connect(draw_, &QPushButton::clicked, this, [this] { game_->offer_draw(); });
    connect(resign_, &QPushButton::clicked, this, &MainWindow::resignGame);
    connect(flip, &QPushButton::clicked, this, [this] {
        flipped_ = !flipped_;
        refreshBoard();
    });

    auto* coachBox = new QGroupBox(tr("Coach"));
    auto* coachLayout = new QVBoxLayout(coachBox);
    coach_on_ = new QCheckBox(tr("Grade my moves"));
    coach_on_->setChecked(settings_.coach);
    connect(coach_on_, &QCheckBox::toggled, this, [this](bool on) {
        settings_.coach = on;
        saveSettings();
        move_model_->setShowGrades(on);
    });
    coach_ = new QLabel;
    coach_->setWordWrap(true);
    coach_->setTextFormat(Qt::RichText);
    coach_->setMinimumHeight(64);
    coach_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    coachLayout->addWidget(coach_on_);
    coachLayout->addWidget(coach_);
    layout->addWidget(coachBox);

    move_model_ = new MoveListModel(this);
    move_model_->setShowGrades(settings_.coach);
    moves_ = new MoveListView;
    moves_->setModel(move_model_);
    moves_->setMinimumHeight(130);
    connect(moves_, &QListView::clicked, this, [this](const QModelIndex& index) {
        goTo(index.data(MoveListModel::PlyRole).toInt() + 1);
    });
    layout->addWidget(moves_, 2);

    auto* nav = new QHBoxLayout;
    nav_first_ = new QPushButton(QStringLiteral("|◀"));
    nav_prev_ = new QPushButton(QStringLiteral("◀"));
    nav_next_ = new QPushButton(QStringLiteral("▶"));
    nav_last_ = new QPushButton(QStringLiteral("▶|"));
    for (auto* b : {nav_first_, nav_prev_, nav_next_, nav_last_}) nav->addWidget(b);
    nav_first_->setToolTip(tr("Start of the game (Home)"));
    nav_prev_->setToolTip(tr("Previous move (Left arrow)"));
    nav_next_->setToolTip(tr("Next move (Right arrow)"));
    nav_last_->setToolTip(tr("Back to the game (End)"));
    connect(nav_first_, &QPushButton::clicked, this, [this] { goTo(0); });
    connect(nav_prev_, &QPushButton::clicked, this, [this] { goTo(shownIndex() - 1); });
    connect(nav_next_, &QPushButton::clicked, this, [this] { goTo(shownIndex() + 1); });
    connect(nav_last_, &QPushButton::clicked, this, [this] { goTo(static_cast<int>(game_->game().positions().size()) - 1); });
    layout->addLayout(nav);

    // Take over: continue from the position on the board (live, or one you stepped back to), as either side.
    auto* takeOver = new QHBoxLayout;
    play_as_ = new QComboBox;
    play_as_->addItems({tr("I play White"), tr("I play Black")});
    play_here_ = new QPushButton(tr("Play from here"));
    play_here_->setToolTip(tr("Continue this game from the position shown, as the side you pick. "
                              "The moves before it stay, so you can still take back and review them."));
    takeOver->addWidget(play_as_);
    takeOver->addWidget(play_here_, 1);
    layout->addLayout(takeOver);
    connect(play_here_, &QPushButton::clicked, this, &MainWindow::playFromHere);

    rank_button_ = new QPushButton(tr("Rank all moves (best to worst)"));
    connect(rank_button_, &QPushButton::clicked, this, &MainWindow::rankMoves);
    layout->addWidget(rank_button_);
    rank_info_ = new QLabel;
    rank_info_->setWordWrap(true);
    layout->addWidget(rank_info_);
    rank_ = new QTreeWidget;
    rank_->setHeaderLabels({"#", tr("Move"), tr("Verdict"), tr("Eval")});
    rank_->setRootIsDecorated(false);
    rank_->setMouseTracking(true);
    rank_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    rank_->viewport()->installEventFilter(this);
    connect(rank_, &QTreeWidget::itemEntered, this, [this](QTreeWidgetItem* item) {
        const auto uci = item->data(0, Qt::UserRole).toString().toStdString();
        const auto m = parse_uci(shownPosition(), uci);
        hints_ = m ? std::vector<Square>{m->from, m->to} : std::vector<Square>{};
        board_->setHints(hints_);
    });
    layout->addWidget(rank_, 3);
    return tab;
}

QWidget* MainWindow::buildLessonsTab() {
    lesson_pages_ = new QStackedWidget;

    // Page 0: the list of lessons.
    auto* listPage = new QWidget;
    auto* listLayout = new QVBoxLayout(listPage);
    auto* intro = new QLabel(tr("Each lesson sets up a position and asks you to find a named move or idea."));
    intro->setWordWrap(true);
    listLayout->addWidget(intro);
    lesson_list_ = new QTreeWidget;
    lesson_list_->setHeaderHidden(true);
    listLayout->addWidget(lesson_list_);
    connect(lesson_list_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (item->data(0, Qt::UserRole).isValid()) startLesson(item->data(0, Qt::UserRole).toInt());
    });
    lesson_pages_->addWidget(listPage);

    // Page 1: one lesson.
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    lesson_category_ = new QLabel;
    lesson_category_->setStyleSheet("color: gray");
    lesson_title_ = new QLabel;
    QFont tf = lesson_title_->font();
    tf.setPointSize(tf.pointSize() + 4);
    tf.setBold(true);
    lesson_title_->setFont(tf);
    lesson_text_ = new QLabel;
    lesson_text_->setWordWrap(true);
    lesson_text_->setTextFormat(Qt::RichText);
    lesson_message_ = new QLabel;
    lesson_message_->setWordWrap(true);
    lesson_message_->setTextFormat(Qt::RichText);
    layout->addWidget(lesson_category_);
    layout->addWidget(lesson_title_);
    layout->addWidget(lesson_text_);
    layout->addWidget(lesson_message_);
    layout->addStretch();
    auto* row1 = new QHBoxLayout;
    auto* hint = new QPushButton(tr("Hint"));
    auto* retry = new QPushButton(tr("Restart"));
    lesson_next_ = new QPushButton(tr("Next lesson"));
    row1->addWidget(hint);
    row1->addWidget(retry);
    row1->addWidget(lesson_next_);
    auto* row2 = new QHBoxLayout;
    lesson_play_on_ = new QPushButton(tr("Play on vs Stockfish"));
    auto* all = new QPushButton(tr("All lessons"));
    row2->addWidget(lesson_play_on_);
    row2->addWidget(all);
    layout->addLayout(row1);
    layout->addLayout(row2);
    connect(hint, &QPushButton::clicked, this, &MainWindow::lessonHint);
    connect(retry, &QPushButton::clicked, this, [this] { if (lesson_->active()) startLesson(lesson_->index()); });
    connect(lesson_next_, &QPushButton::clicked, this, [this] { if (lesson_->active()) startLesson(lesson_->index() + 1); });
    connect(lesson_play_on_, &QPushButton::clicked, this, &MainWindow::lessonPlayOn);
    connect(all, &QPushButton::clicked, this, &MainWindow::showLessonList);
    lesson_pages_->addWidget(page);
    return lesson_pages_;
}

QWidget* MainWindow::buildEditorTab() {
    auto* tab = new QWidget;
    auto* layout = new QVBoxLayout(tab);
    auto* help = new QLabel(tr("Pick a piece, then click squares to place it. Right-click a square to empty it."));
    help->setWordWrap(true);
    layout->addWidget(help);

    palette_ = new QButtonGroup(this);
    palette_->setExclusive(true);
    auto* grid = new QGridLayout;
    const PieceType types[] = {PieceType::King, PieceType::Queen, PieceType::Rook, PieceType::Bishop, PieceType::Knight, PieceType::Pawn};
    int id = 0;
    for (int row = 0; row < 2; ++row) {
        const Color c = row == 0 ? Color::White : Color::Black;
        for (int col = 0; col < 6; ++col) {
            auto* b = new QToolButton;
            b->setText(pieceGlyph(Piece{types[col], c}));
            QFont f = b->font();
            f.setPointSize(22);
            b->setFont(f);
            b->setCheckable(true);
            b->setMinimumSize(44, 44);
            palette_->addButton(b, id++);
            grid->addWidget(b, row, col);
        }
    }
    auto* eraser = new QToolButton;
    eraser->setText(tr("Erase"));
    eraser->setCheckable(true);
    eraser->setMinimumHeight(44);
    palette_->addButton(eraser, 12);
    grid->addWidget(eraser, 0, 6, 2, 1);
    layout->addLayout(grid);
    connect(palette_, &QButtonGroup::idClicked, this, [this, types](int clicked) {
        if (clicked == 12) editor_tool_.reset();
        else editor_tool_ = Piece{types[clicked % 6], clicked < 6 ? Color::White : Color::Black};
    });
    palette_->button(0)->setChecked(true);
    editor_tool_ = Piece{PieceType::King, Color::White};

    auto* form = new QFormLayout;
    editor_side_ = new QComboBox;
    editor_side_->addItems({tr("White"), tr("Black")});
    connect(editor_side_, &QComboBox::currentIndexChanged, this, [this] { refreshEditor(); });
    form->addRow(tr("Side to move:"), editor_side_);
    auto* castling = new QGridLayout;
    const char* names[] = {"White O-O", "White O-O-O", "Black O-O", "Black O-O-O"};
    for (int i = 0; i < 4; ++i) {
        editor_castling_[static_cast<std::size_t>(i)] = new QCheckBox(tr(names[i]));
        castling->addWidget(editor_castling_[static_cast<std::size_t>(i)], i / 2, i % 2);
        connect(editor_castling_[static_cast<std::size_t>(i)], &QCheckBox::toggled, this, [this] { refreshEditor(); });
    }
    form->addRow(tr("Castling:"), castling);
    layout->addLayout(form);

    auto* setup = new QHBoxLayout;
    auto* start = new QPushButton(tr("Start position"));
    auto* clear = new QPushButton(tr("Clear board"));
    auto* flip = new QPushButton(tr("Flip board"));
    setup->addWidget(start);
    setup->addWidget(clear);
    setup->addWidget(flip);
    layout->addLayout(setup);
    connect(start, &QPushButton::clicked, this, [this] {
        const Position p = Position::start();
        for (Square s = 0; s < 64; ++s) editor_board_[static_cast<std::size_t>(s)] = p.at(s);
        editor_side_->setCurrentIndex(0);
        for (auto* c : editor_castling_) c->setChecked(true);
        refreshEditor();
    });
    connect(clear, &QPushButton::clicked, this, [this] {
        editor_board_.fill(NoPiece);
        refreshEditor();
    });
    connect(flip, &QPushButton::clicked, this, [this] {
        flipped_ = !flipped_;
        refreshBoard();
    });

    auto* fenRow = new QHBoxLayout;
    editor_fen_ = new QLineEdit;
    editor_fen_->setPlaceholderText(tr("FEN"));
    auto* load = new QPushButton(tr("Load FEN"));
    fenRow->addWidget(editor_fen_, 1);
    fenRow->addWidget(load);
    layout->addLayout(fenRow);
    connect(load, &QPushButton::clicked, this, [this] {
        auto p = Position::from_fen(editor_fen_->text().trimmed().toStdString());
        if (!p) {
            editor_status_->setText(QStringLiteral("<span style='color:#d32f2f'>✗ %1</span>").arg(qs(p.error())));
            return;
        }
        for (Square s = 0; s < 64; ++s) editor_board_[static_cast<std::size_t>(s)] = p->at(s);
        editor_side_->setCurrentIndex(p->side_to_move() == Color::White ? 0 : 1);
        const std::uint8_t r = p->castling_rights();
        editor_castling_[0]->setChecked(r & WhiteKingSide);
        editor_castling_[1]->setChecked(r & WhiteQueenSide);
        editor_castling_[2]->setChecked(r & BlackKingSide);
        editor_castling_[3]->setChecked(r & BlackQueenSide);
        refreshEditor();
    });

    editor_status_ = new QLabel;
    editor_status_->setWordWrap(true);
    editor_status_->setTextFormat(Qt::RichText);
    layout->addWidget(editor_status_);

    auto* playRow = new QHBoxLayout;
    editor_me_ = new QComboBox;
    editor_me_->addItems({tr("I play White"), tr("I play Black")});
    editor_play_ = new QPushButton(tr("Play from here"));
    playRow->addWidget(editor_me_);
    playRow->addWidget(editor_play_, 1);
    layout->addLayout(playRow);
    connect(editor_play_, &QPushButton::clicked, this, &MainWindow::playFromEditor);
    layout->addStretch();
    return tab;
}

MainWindow::Mode MainWindow::mode() const {
    if (!tabs_) return Mode::Play;
    const QWidget* page = tabs_->currentWidget();
    if (page && page == practice_) return Mode::Practice;
    if (page && page == editor_tab_) return Mode::Editor;
    return tabs_->currentIndex() == 1 ? Mode::Lessons : Mode::Play;  // the Games tab shows the game too
}

void MainWindow::onTabChanged(int) {
    hints_.clear();
    switch (mode()) {
        case Mode::Play: flipped_ = game_->me() == Color::Black; break;
        case Mode::Lessons:
            if (!lesson_->active()) showLessonList();
            else flipped_ = lesson_->lesson().learner == Color::Black;
            break;
        case Mode::Editor: openEditor(); break;
        case Mode::Practice:
            flipped_ = practice_->orientation() == Color::Black;
            hints_ = practice_->hints();
            break;
    }
    refreshBoard();
    refreshStatus();
}

// ============================================================================
// Settings
// ============================================================================

void MainWindow::applySettings() {
    GameSettings gs = game_->settings();
    gs.level = std::clamp(options_.level - 1, 0, static_cast<int>(levels().size()) - 1);
    gs.time_control = options_.time.value_or(TimeControl{});
    if (!online_game_) gs.min_engine_delay = GameSettings{}.min_engine_delay;  // online play sets 0
    game_->set_settings(gs);
    refreshOpponentInfo();
    board_->setTheme(ui::boardTheme(qs(settings_.theme)));
    for (QAction* a : theme_actions_) a->setChecked(a->text() == qs(settings_.theme));
}

void MainWindow::saveSettings() {
    if (!scripted_) settings_.save(store_);
}

// ============================================================================
// Play: commands go to the GameController
// ============================================================================

void MainWindow::newGame() {
    auto setup = plan_game(options_, engines_.player != nullptr, rng_);
    if (!setup) {
        status_->setText(tr("Can't start that game: %1").arg(qs(setup.error())));
        return;
    }
    startSetup(*setup);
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

void MainWindow::startSetup(const GameSetup& setup) {
    engine_kind_ = setup.engine;
    QString text = QStringLiteral("<b>%1</b>").arg(qs(setup.description).toHtmlEscaped());
    if (!setup.engine_note.empty())
        text += QStringLiteral("<br><span style='color:#b26a00'>%1</span>").arg(qs(setup.engine_note).toHtmlEscaped());
    game_summary_->setText(text);
    beginGame(setup.start, setup.me);
}

void MainWindow::startGame(const Position& start, Color me) {
    const EngineChoice choice = choose_engine(start.variant(), options_.engine, engines_.player != nullptr);
    engine_kind_ = choice.engine;
    game_summary_->setText(tr("<b>From a position: you play %1 against the %2 (level %3).</b>")
                               .arg(colorName(me), qs(engine_name(engine_kind_)))
                               .arg(options_.level));
    beginGame(start, me);
}

void MainWindow::saveOptions() {
    if (!scripted_) options_.save(store_);
}

void MainWindow::playFromHere() {
    const Game& current = game_->game();
    Game history(current.start_position());
    for (int i = 0; i < shownIndex(); ++i) history.play(current.moves()[static_cast<std::size_t>(i)]);
    const Color me = play_as_->currentIndex() == 0 ? Color::White : Color::Black;
    game_summary_->setText(tr("<b>Taken over at move %1: you play %2 against the %3 (level %4).</b>")
                               .arg(history.position().fullmove_number())
                               .arg(colorName(me), qs(engine_name(engine_kind_)))
                               .arg(options_.level));
    beginGame(history.start_position(), me, &history);
}

void MainWindow::beginGame(const Position& start, Color me, const Game* history) {
    if (!leaveOnlineGame()) return;
    online_game_ = false;
    applySettings();
    player_.set_target(localOpponent());
    if (own_ && player_.target() == own_.get()) own_->new_game();
    refreshOpponentInfo();
#ifdef CHESSCPP_HAS_GAMES_DB
    if (autosaver_) {
        const std::string them = opponentName().toStdString();
        const std::string event = start.variant() == Variant::Standard ? "Casual game" : std::string(variant_name(start.variant())) + " game";
        autosaver_->set_players(me == Color::White ? "You" : them, me == Color::White ? them : "You", event);
        autosaver_->set_enabled(start.variant() == Variant::Standard);  // the database stores standard games only
    }
#endif
    view_ = -1;
    hints_.clear();
    flipped_ = me == Color::Black;
    clearRanking();
    shown_plies_ = 0;
    move_model_->setStart(start.fullmove_number(), start.side_to_move() == Color::Black);
    setCoach(tr("<span style='color:gray'>Make a move and the coach will grade it.</span>"));
    if (tabs_->currentIndex() != 0) tabs_->setCurrentIndex(0);
    play_as_->setCurrentIndex(me == Color::White ? 0 : 1);
    if (history) game_->resume_game(*history, me);
    else game_->new_game(start, me);
}

void MainWindow::onBoardMove(Move m) {
    if (mode() == Mode::Lessons) return onLessonMove(m);
    if (mode() == Mode::Practice) return practice_->play(m);
    if (mode() == Mode::Play && view_ < 0) game_->play(m);
}

void MainWindow::resignGame() {
    if (!scripted_ && QMessageBox::question(this, tr("Resign"), tr("Resign this game?")) != QMessageBox::Yes) return;
#ifdef CHESSCPP_HAS_ONLINE
    if (online_game_ && online_->in_game()) {
        online_->resign();
        return;
    }
#endif
    game_->resign();
}

bool MainWindow::leaveOnlineGame() {
#ifdef CHESSCPP_HAS_ONLINE
    if (online_ && online_->in_game()) {
        if (scripted_ || QMessageBox::question(this, tr("Online game"), tr("Leave the online game? This resigns it.")) != QMessageBox::Yes)
            return false;
        online_->resign();
    }
#endif
    return true;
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
#ifdef CHESSCPP_HAS_ONLINE
    if (online_game_ && online_) return qs(online_->opponent_name());
#endif
    if (own_ && player_.target() == own_.get()) return tr("ChessCpp engine");
    return tr("Stockfish");
}

void MainWindow::refreshOpponentInfo() {
    if (!opponent_info_) return;
    QString text;
    if (engine_kind_ == EngineKind::Own || !engines_.player) {
        const QString eval = settings_.own_nnue ? tr("NNUE") : tr("PeSTO");
        text = tr("Our engine (track 9): %1 evaluation, %2 thread(s).").arg(eval).arg(settings_.own_threads);
        if (own_ && own_config_ == std::pair{settings_.own_threads, settings_.own_nnue})
            text += " " + tr("Loaded: %1.").arg(qs(own_description_));
        else
            text += " " + tr("From the next game.");
    } else {
        text = tr("Stockfish, held back to the level below.");
    }
    if (!engines_.player) text += " " + tr("Stockfish was not found: the coach is our engine too.");
    opponent_info_->setText(text);
}

void MainWindow::setOpponent(const QString& opponent) {
#ifdef CHESSCPP_HAS_ONLINE
    if (opponent == "online") {
        openOnline();
        return;
    }
#endif
    if (opponent != "own" && opponent != "stockfish") return;
    options_.engine = opponent == "own" || !engines_.player ? EngineKind::Own : EngineKind::Stockfish;
    saveOptions();
    newGame();
}

void MainWindow::togglePause() {
    if (game_->paused()) game_->resume();
    else game_->pause();
    refreshControls();
    refreshStatus();
}

const Position& MainWindow::shownPosition() const {
    const auto positions = game_->game().positions();
    if (view_ < 0 || view_ >= static_cast<int>(positions.size())) return positions.back();
    return positions[static_cast<std::size_t>(view_)];
}

int MainWindow::shownIndex() const {
    return view_ < 0 ? static_cast<int>(game_->game().positions().size()) - 1 : view_;
}

void MainWindow::goTo(int index) {
    const int last = static_cast<int>(game_->game().positions().size()) - 1;
    index = std::clamp(index, 0, last);
    const int before = shownIndex();
    view_ = index == last ? -1 : index;
    hints_.clear();
    refreshBoard();
    if (index == before + 1) board_->animateMove(game_->game().moves()[static_cast<std::size_t>(index - 1)]);
    move_model_->setCurrentPly(index - 1);
    if (index > 0) moves_->scrollTo(move_model_->index(index - 1));
    refreshStatus();
    game_->request_analysis(shownPosition().fen(), 400ms);
}

// ============================================================================
// GameListener: the controller tells us what changed (UI thread)
// ============================================================================

void MainWindow::state_changed(GameState, GameState) {
    refreshBoard();
    refreshStatus();
}

void MainWindow::position_changed() {
    const Game& g = game_->game();
    const std::size_t plies = g.moves().size();
    move_model_->setNotes(game_->notes());
    move_model_->setCurrentPly(static_cast<int>(plies) - 1);
    if (plies > 0) moves_->scrollTo(move_model_->index(static_cast<int>(plies) - 1));
    view_ = -1;
    hints_.clear();
    refreshBoard();
    // Slide the engine's move in (the player's own move is already where they dropped it).
    if (plies == shown_plies_ + 1 && g.position().side_to_move() == game_->me()) board_->animateMove(g.moves().back());
    if (plies < shown_plies_) setCoach(tr("<span style='color:gray'>Move taken back. Try to find a better one!</span>"));
    shown_plies_ = plies;
    if (!rank_fen_.empty() && rank_fen_ != shownPosition().fen()) clearRanking();
}

void MainWindow::analysis_ready(const std::string& fen) {
    const Position& shown = mode() == Mode::Lessons && lesson_->active() ? lesson_->game().position() : shownPosition();
    if (fen == shown.fen()) refreshEval();
}

void MainWindow::feedback_ready(std::size_t ply) {
    if (online_game_ && game_->state() != GameState::GameOver) return;  // no coaching during an online game
    move_model_->setNotes(game_->notes());
    if (ply + 2 >= game_->notes().size()) showFeedback(ply);  // the player's latest move
}

void MainWindow::showFeedback(std::size_t ply) {
    if (!coach_on_->isChecked()) return;
    const PlyNote& note = game_->notes()[ply];
    if (!note.feedback) return;
    const Feedback& fb = *note.feedback;
    QString html = gradeTag(fb.grade, qs(note.san) + ": ");
    if (!fb.note.empty()) html += "<br>" + qs(fb.note);
    if (fb.grade != Grade::Best) {
        html += tr("<br>Best was <b>%1</b>.").arg(qs(note.best_san));
        if (fb.grade == Grade::Mistake || fb.grade == Grade::Blunder)
            html += tr(" <span style='color:gray'>Tip: press <b>Take back</b> and look for it.</span>");
    }
    const auto positions = game_->game().positions();
    if (const SearchResult* after = game_->analysis(positions[ply + 1].fen()); after && after->score())
        html += tr("<br><span style='color:gray'>Position: %1.</span>").arg(qs(describe_position(*after->score())));
    setCoach(html);
}

void MainWindow::hint_ready(const Hint& h) {
    hints_ = {h.from};
    if (h.to) hints_.push_back(*h.to);
    board_->setHints(hints_);
    if (h.step == 1) setCoach(tr("Hint: move the highlighted piece. Press <b>Hint</b> again to see where."));
    else setCoach(tr("Hint: the best move is <b>%1</b>.").arg(qs(h.san)));
}

void MainWindow::draw_answered(bool accepted) {
    setCoach(accepted ? tr("%1 <b>accepts</b> your draw offer.").arg(opponentName())
                      : tr("%1 <b>declines</b> the draw: it thinks it is better. Play on!").arg(opponentName()));
}

void MainWindow::engine_error(const std::string& what) {
    status_->setText(tr("Engine problem: %1").arg(qs(what)));
}

// ============================================================================
// Coach and analysis
// ============================================================================

void MainWindow::clearRanking() {
    rank_fen_.clear();
    rank_->clear();
    rank_info_->clear();
}

void MainWindow::rankMoves() {
    const Position pos = shownPosition();
    const std::string fen = pos.fen();
    const auto legal = pos.legal_moves();
    clearRanking();
    if (legal.empty()) {
        rank_info_->setText(tr("No legal moves here: the game is over."));
        return;
    }
    rank_fen_ = fen;
    const Variant variant = pos.variant();
    const QString analyst = engines_.analyst->supports(variant) ? engines_.coach_name : tr("The ChessCpp engine");
    rank_info_->setText(tr("%1 is checking all %2 moves…").arg(analyst).arg(legal.size()));
    const int n = static_cast<int>(legal.size());
    const auto time = std::chrono::milliseconds(std::min(4000, 1200 + 60 * n));
    // Engine thread: only post. UI thread: check the request is still current, then fill the widget.
    analyst_router_->search_async({.fen = fen, .movetime = time, .multipv = n, .strength = Strength::full(), .variant = variant},
                                   [this, fen, variant](SearchOutcome outcome) {
                                       executor_.post([this, fen, variant, outcome] {
                                           if (fen != rank_fen_) return;  // a newer ranking was requested
                                           if (!outcome) {
                                               rank_info_->setText(tr("Error: %1").arg(qs(outcome.error())));
                                               return;
                                           }
                                           const auto p = Position::from_fen(fen, variant);
                                           if (!p) return;
                                           rank_info_->setText(tr("%1 to move. Scores are from %1's side: + is good for %1. "
                                                                  "Hover a move to see it on the board.")
                                                                   .arg(colorName(p->side_to_move())));
                                           int rankNo = 1;
                                           for (const RankedMove& r : rank_moves(*p, *outcome)) {
                                               auto* item = r.score ? new QTreeWidgetItem({QString::number(rankNo++), qs(to_san(*p, r.move)),
                                                                                           qs(grade_symbol(r.grade)) + " " + qs(grade_name(r.grade)),
                                                                                           qs(to_string(*r.score))})
                                                                    : new QTreeWidgetItem({"", qs(to_san(*p, r.move)), tr("not scored"), ""});
                                               if (r.score) item->setForeground(2, QColor(ui::gradeColor(r.grade)));
                                               item->setData(0, Qt::UserRole, qs(to_uci(r.move)));
                                               rank_->addTopLevelItem(item);
                                           }
                                       });
                                   });
}

// ============================================================================
// Position editor (presentation only: it produces a FEN)
// ============================================================================

void MainWindow::openEditor() {
    const Position& p = lesson_->active() ? lesson_->game().position() : shownPosition();
    for (Square s = 0; s < 64; ++s) editor_board_[static_cast<std::size_t>(s)] = p.at(s);
    editor_side_->setCurrentIndex(p.side_to_move() == Color::White ? 0 : 1);
    const std::uint8_t r = p.castling_rights();
    editor_castling_[0]->setChecked(r & WhiteKingSide);
    editor_castling_[1]->setChecked(r & WhiteQueenSide);
    editor_castling_[2]->setChecked(r & BlackKingSide);
    editor_castling_[3]->setChecked(r & BlackQueenSide);
    refreshEditor();
}

void MainWindow::onEditorSquare(Square s, Qt::MouseButton button) {
    if (mode() != Mode::Editor) return;
    auto& cell = editor_board_[static_cast<std::size_t>(s)];
    if (button == Qt::RightButton || !editor_tool_) {
        cell = NoPiece;
    } else if (cell == *editor_tool_) {
        cell = NoPiece;  // clicking the same piece again removes it
    } else {
        if (editor_tool_->type == PieceType::King) {  // only one king per side
            for (auto& other : editor_board_)
                if (other == *editor_tool_) other = NoPiece;
        }
        cell = *editor_tool_;
    }
    refreshEditor();
}

std::string MainWindow::editorFen() const {
    std::string placement;
    for (int rank = 7; rank >= 0; --rank) {
        int empty = 0;
        for (int file = 0; file < 8; ++file) {
            const Piece p = editor_board_[static_cast<std::size_t>(make_square(file, rank))];
            if (p.empty()) {
                ++empty;
                continue;
            }
            if (empty) placement += std::to_string(std::exchange(empty, 0));
            placement += to_char(p);
        }
        if (empty) placement += std::to_string(empty);
        if (rank) placement += '/';
    }
    // Castling is only possible with the king and rook on their home squares.
    const auto at = [&](std::string_view sq) { return editor_board_[static_cast<std::size_t>(*parse_square(sq))]; };
    const Piece WK{PieceType::King, Color::White}, WR{PieceType::Rook, Color::White};
    const Piece BK{PieceType::King, Color::Black}, BR{PieceType::Rook, Color::Black};
    std::string castling;
    if (editor_castling_[0]->isChecked() && at("e1") == WK && at("h1") == WR) castling += 'K';
    if (editor_castling_[1]->isChecked() && at("e1") == WK && at("a1") == WR) castling += 'Q';
    if (editor_castling_[2]->isChecked() && at("e8") == BK && at("h8") == BR) castling += 'k';
    if (editor_castling_[3]->isChecked() && at("e8") == BK && at("a8") == BR) castling += 'q';
    if (castling.empty()) castling = "-";
    return std::format("{} {} {} - 0 1", placement, editor_side_->currentIndex() == 0 ? 'w' : 'b', castling);
}

void MainWindow::refreshEditor() {
    const std::string fen = editorFen();
    editor_fen_->setText(qs(fen));
    const auto p = Position::from_fen(fen);
    if (!p) {
        editor_status_->setText(QStringLiteral("<span style='color:#d32f2f'>✗ %1</span>").arg(qs(p.error())));
    } else if (p->legal_moves().empty()) {
        editor_status_->setText(p->in_check() ? tr("<span style='color:#b8960b'>Legal, but it is already checkmate.</span>")
                                              : tr("<span style='color:#b8960b'>Legal, but it is already stalemate.</span>"));
    } else {
        editor_status_->setText(tr("<span style='color:#1b8a3a'>✓ Legal position.</span>"));
    }
    editor_play_->setEnabled(p.has_value() && !p->legal_moves().empty());
    if (mode() == Mode::Editor) refreshBoard();
}

void MainWindow::playFromEditor() {
    const auto p = Position::from_fen(editorFen());
    if (!p) return;
    startGame(*p, editor_me_->currentIndex() == 0 ? Color::White : Color::Black);
}

// ============================================================================
// Lessons: commands go to the LessonController
// ============================================================================

void MainWindow::showLessonList() {
    lesson_->stop();
    const QStringList done = store_.qsettings().value("lessons/done").toStringList();
    lesson_list_->clear();
    QTreeWidgetItem* category = nullptr;
    const auto& lessons = lesson_->lessons();
    for (std::size_t i = 0; i < lessons.size(); ++i) {
        const Lesson& l = lessons[i];
        if (!category || category->text(0) != qs(l.category)) {
            category = new QTreeWidgetItem(lesson_list_, {qs(l.category)});
            QFont f = category->font(0);
            f.setBold(true);
            category->setFont(0, f);
            category->setFlags(Qt::ItemIsEnabled);
            category->setExpanded(true);
        }
        const bool solved = done.contains(qs(l.name));
        auto* item = new QTreeWidgetItem(category, {(solved ? QStringLiteral("✓ ") : QStringLiteral("    ")) + qs(l.name)});
        item->setData(0, Qt::UserRole, static_cast<int>(i));
        if (solved) item->setForeground(0, QColor("#1b8a3a"));
    }
    lesson_pages_->setCurrentIndex(0);
    refreshStatus();
    refreshBoard();
}

void MainWindow::startLesson(int index) {
    if (index < 0 || index >= static_cast<int>(lesson_->lessons().size())) return;
    const Lesson& l = lesson_->lessons()[static_cast<std::size_t>(index)];
    lesson_category_->setText(tr("%1 · lesson %2 of %3").arg(qs(l.category)).arg(index + 1).arg(lesson_->lessons().size()));
    lesson_title_->setText(qs(l.name));
    lesson_text_->setText(qs(l.text));
    lesson_message_->clear();
    lesson_next_->hide();
    lesson_play_on_->hide();
    lesson_pages_->setCurrentIndex(1);
    flipped_ = l.learner == Color::Black;
    hints_.clear();
    lesson_plies_ = 0;
    if (!lesson_->start(index)) status_->setText(tr("Broken lesson position."));
}

void MainWindow::onLessonMove(Move m) {
    hints_.clear();
    const LessonMoveResult r = lesson_->play(m);
    switch (r.verdict) {
        case LessonVerdict::Ignored: break;
        case LessonVerdict::Correct: lesson_message_->clear(); break;
        case LessonVerdict::Solved: break;  // lesson_completed() writes the message
        case LessonVerdict::NotMate:
            lesson_message_->setText(tr("<span style='color:#e0782a'>%1 is not checkmate%2. Try again!</span>")
                                         .arg(qs(r.san), r.gives_check ? tr(": the king can still escape, or the check can be stopped") : QString()));
            break;
        case LessonVerdict::WrongMove:
            lesson_message_->setText(tr("<span style='color:#e0782a'>%1 isn’t the move we’re looking for. Try again, or press Hint.</span>").arg(qs(r.san)));
            break;
    }
    refreshBoard();
}

void MainWindow::lessonHint() {
    const auto h = lesson_->hint();
    if (!h) return;
    hints_ = {h->from};
    if (h->to) hints_.push_back(*h->to);
    lesson_message_->setText(h->step == 1 ? tr("Hint: use the highlighted piece. Press <b>Hint</b> again to see where it goes.")
                                          : tr("Hint: play <b>%1</b>.").arg(qs(h->san)));
    board_->setHints(hints_);
}

void MainWindow::lessonPlayOn() {
    if (!lesson_->active()) return;
    startGame(lesson_->game().position(), lesson_->lesson().learner);
}

void MainWindow::lesson_changed() {
    if (mode() != Mode::Lessons) return;
    if (lesson_->active()) {
        const Game& g = lesson_->game();
        refreshBoard();
        if (g.moves().size() == lesson_plies_ + 1 && g.position().side_to_move() == lesson_->lesson().learner)
            board_->animateMove(g.moves().back());  // the opponent's reply
        lesson_plies_ = g.moves().size();
        if (lesson_->done()) {
            lesson_next_->setVisible(lesson_->index() + 1 < static_cast<int>(lesson_->lessons().size()));
            lesson_play_on_->setVisible(!g.position().legal_moves().empty());
        }
    }
    refreshStatus();
}

void MainWindow::lesson_completed(const Lesson& l) {
    if (!scripted_) {
        QStringList done = store_.qsettings().value("lessons/done").toStringList();
        if (!done.contains(qs(l.name))) {
            done << qs(l.name);
            store_.qsettings().setValue("lessons/done", done);
        }
    }
    lesson_message_->setText(tr("<span style='color:#1b8a3a'><b>✓ Correct!</b></span> ") + qs(l.done));
}

// ============================================================================
// Refreshing widgets from state
// ============================================================================

void MainWindow::refreshBoard() {
    board_->setFlipped(flipped_);
    eval_bar_->setFlipped(flipped_);
    switch (mode()) {
        case Mode::Play: {
            board_->setEditMode(false);
            board_->setPosition(shownPosition());
            const int idx = shownIndex();
            board_->setLastMove(idx > 0 ? std::optional(game_->game().moves()[static_cast<std::size_t>(idx - 1)]) : std::nullopt);
            const auto movable = game_->my_turn() && view_ < 0 ? std::optional(game_->me()) : std::nullopt;
            board_->setMovableColor(movable);
            refreshPlayerBars(&shownPosition(), movable);
            break;
        }
        case Mode::Lessons: {
            board_->setEditMode(false);
            if (lesson_->active()) {
                const Game& g = lesson_->game();
                board_->setPosition(g.position());
                board_->setLastMove(g.moves().empty() ? std::nullopt : std::optional(g.moves().back()));
                board_->setMovableColor(lesson_->can_move() ? std::optional(lesson_->lesson().learner) : std::nullopt);
            } else {
                board_->setPosition(shownPosition());
                board_->setLastMove(std::nullopt);
                board_->setMovableColor(std::nullopt);
            }
            refreshPlayerBars(nullptr, std::nullopt);
            break;
        }
        case Mode::Editor:
            board_->setEditMode(true);
            board_->setPieces(editor_board_);
            board_->setLastMove(std::nullopt);
            board_->setMovableColor(std::nullopt);
            refreshPlayerBars(nullptr, std::nullopt);
            break;
        case Mode::Practice:
            board_->setEditMode(false);
            board_->setPosition(practice_->position());
            board_->setLastMove(practice_->lastMove());
            board_->setMovableColor(practice_->movableColor());
            refreshPlayerBars(&practice_->position(), practice_->movableColor());
            break;
    }
    board_->setHints(hints_);
    refreshEval();
    refreshControls();
    refreshClocks();
}

void MainWindow::refreshEval() {
    // No engine help during an online game.
    // Practice: finding the move is the exercise.
    if (mode() == Mode::Editor || mode() == Mode::Practice || (online_game_ && game_->state() != GameState::GameOver)) {
        eval_bar_->setScore(std::nullopt);
        return;
    }
    const Position& pos = mode() == Mode::Lessons && lesson_->active() ? lesson_->game().position() : shownPosition();
    if (pos.legal_moves().empty()) {
        if (pos.in_check()) eval_bar_->setMated(pos.side_to_move());
        else eval_bar_->setScore(Score::cp(0));
        return;
    }
    const SearchResult* a = game_->analysis(pos.fen(), pos.variant());
    if (!a) {
        game_->request_analysis(pos.fen(), 400ms, pos.variant());
        return;  // keep showing the previous value until the new one arrives
    }
    if (const auto s = a->score()) eval_bar_->setScore(whiteView(pos, *s));
}

void MainWindow::refreshControls() {
    const bool play = mode() == Mode::Play;
    const bool live = game_->started() && game_->state() != GameState::GameOver;
    const bool local = !online_game_;  // online: no take-backs, hints, draw offers to an engine, or pauses
    take_back_->setEnabled(play && local && game_->can_undo());
    redo_->setEnabled(play && local && game_->can_redo() && game_->state() != GameState::GameOver);
    hint_->setEnabled(play && local && game_->my_turn() && view_ < 0);
    draw_->setEnabled(play && local && game_->my_turn());
    resign_->setEnabled(play && live);
    pause_->setEnabled(play && local && live);
    play_here_->setEnabled(play && local && game_->started());
    play_as_->setEnabled(play_here_->isEnabled());
    act_hint_->setEnabled(hint_->isEnabled() || mode() == Mode::Lessons || mode() == Mode::Practice);
    pause_->setText(game_->paused() ? tr("Resume") : tr("Pause"));
    act_undo_->setEnabled(take_back_->isEnabled());
    act_redo_->setEnabled(redo_->isEnabled());
    act_draw_->setEnabled(draw_->isEnabled());
    act_resign_->setEnabled(resign_->isEnabled());
    act_pause_->setEnabled(pause_->isEnabled());
    act_pause_->setText(pause_->text());
    const int idx = shownIndex();
    const int last = static_cast<int>(game_->game().positions().size()) - 1;
    nav_first_->setEnabled(idx > 0);
    nav_prev_->setEnabled(idx > 0);
    nav_next_->setEnabled(idx < last);
    nav_last_->setEnabled(idx < last);
}

void MainWindow::refreshStatus() {
    QString text;
    if (mode() == Mode::Editor) {
        text = tr("Editing a position.");
    } else if (mode() == Mode::Practice) {
        text = practice_->status();
    } else if (mode() == Mode::Lessons) {
        if (!lesson_->active()) text = tr("Pick a lesson.");
        else if (lesson_->done()) text = tr("Lesson complete!");
        else if (lesson_->busy()) text = tr("Opponent is moving…");
        else text = tr("%1 to move: your turn.").arg(colorName(lesson_->game().position().side_to_move()));
    } else if (view_ >= 0) {
        const int last = static_cast<int>(game_->game().positions().size()) - 1;
        text = tr("Reviewing move %1 of %2. Press End to go back to the game.").arg(view_).arg(last);
    } else {
        const bool check = game_->game().position().in_check();
        switch (game_->state()) {
            case GameState::Idle:
                text = !game_->last_error().empty() ? tr("Engine problem: %1. Press Resume to try again.").arg(qs(game_->last_error()))
                       : game_->paused()            ? tr("Paused. Press Resume (P) to continue.")
                                                    : tr("Press New game to start.");
                break;
            case GameState::PlayerToMove: text = check ? tr("Check! Your move.") : tr("Your move."); break;
            case GameState::EngineThinking:
                text = online_game_ ? tr("Waiting for %1's move…").arg(opponentName()) : tr("%1 is thinking…").arg(opponentName());
                break;
            case GameState::CoachAnalysing: text = tr("The coach is looking at the position…"); break;
            case GameState::GameOver:
                text = endMessage(game_->end(), game_->me(), opponentName());
                if (game_->reviewing()) text = tr("Saved game: %1 Replay it with the arrows.").arg(text);
                break;
        }
    }
    status_->setText(text);
}

void MainWindow::refreshClocks() {
    const ChessClock& c = game_->clock();
    const bool show = mode() == Mode::Play && c.enabled();
    clock_top_->setVisible(show);
    clock_bottom_->setVisible(show);
    if (!show) return;
    const Color bottom = flipped_ ? Color::Black : Color::White;
    const auto paint = [&](QLabel* label, Color side) {
        const bool active = c.running() && c.active() == side;
        const bool low = c.remaining(side) < std::chrono::seconds(20);
        label->setText(QStringLiteral("%1  %2").arg(side == Color::White ? QStringLiteral("♔") : QStringLiteral("♚"), qs(format_clock(c.remaining(side)))));
        const QString background = active ? (low ? QStringLiteral("#c62828") : QStringLiteral("#2e3b2e")) : QStringLiteral("#e8e8e8");
        const QString foreground = active ? QStringLiteral("white") : QStringLiteral("#333");
        label->setStyleSheet(QStringLiteral("padding: 2px 10px; border-radius: 4px; background: %1; color: %2;").arg(background, foreground));
    };
    paint(clock_bottom_, bottom);
    paint(clock_top_, ~bottom);
}

void MainWindow::refreshPlayerBars(const Position* pos, std::optional<Color> movable) {
    if (!pos) {
        bar_top_->hide();
        bar_bottom_->hide();
        return;
    }
    const Color bottom = flipped_ ? Color::Black : Color::White;
    const auto interactive = [&](Color side) { return movable == side && pos->side_to_move() == side; };
    bar_bottom_->setPosition(*pos, bottom, interactive(bottom));
    bar_top_->setPosition(*pos, ~bottom, interactive(~bottom));
    bar_bottom_->setSelected(board_->dropPiece());
    bar_top_->setSelected(board_->dropPiece());
}

void MainWindow::setCoach(const QString& html) { coach_->setText(html); }

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == rank_->viewport() && event->type() == QEvent::Leave) {
        hints_.clear();
        board_->setHints(hints_);
    }
    return QMainWindow::eventFilter(watched, event);
}

// ============================================================================
// The game database (track 12): Games tab, autosave, the coach's cache
// ============================================================================

#ifdef CHESSCPP_HAS_GAMES_DB
void MainWindow::openGamesDatabase() {
    // CHESSCPP_GAMES_DB: another file (tests, screenshots); else the app's data folder.
    games_path_ = qEnvironmentVariable("CHESSCPP_GAMES_DB");
    if (games_path_.isEmpty()) {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (dir.isEmpty() || !QDir().mkpath(dir)) return;
        games_path_ = QDir(dir).filePath("games.db");
    }
    auto games = GamesController::open(games_path_.toStdString());
    if (!games) {
        qWarning("ChessCpp: no game database (%s): %s", qPrintable(games_path_), games.error().c_str());
        return;  // the app works without it: no Games tab, nothing saved
    }
    games_db_ = std::move(*games);
    // The coach's analyses, cached in the same file through a second
    // connection (engine threads write to it; SQLite's WAL allows that).
    auto repo = storage::SqliteRepository::open(games_path_.toStdString());
    if (!repo) return;
    cache_repo_ = std::move(*repo);
    cache_ = std::make_unique<storage::AnalysisCache>(*cache_repo_, 4096);
    caching_coach_ = std::make_unique<CachingEngine>(*engines_.coach, *cache_);
}

void MainWindow::openStoredGame(qint64 id) {
    if (!leaveOnlineGame()) return;
    auto loaded = games_db_->load(id);
    if (!loaded) {
        QMessageBox::warning(this, tr("Games"), qs(loaded.error()));
        return;
    }
    online_game_ = false;
    // Replay as White unless "You" played Black.
    const Color me = loaded->record.black == "You" ? Color::Black : Color::White;
    const Position& start = loaded->game.start_position();
    view_ = -1;
    hints_.clear();
    flipped_ = me == Color::Black;
    clearRanking();
    shown_plies_ = loaded->game.moves().size();  // nothing to animate
    move_model_->setStart(start.fullmove_number(), start.side_to_move() == Color::Black);
    setCoach(tr("<span style='color:gray'>%1 vs %2, %3. Step through it with the arrows; the coach grades every move.</span>")
                 .arg(qs(loaded->record.white), qs(loaded->record.black), qs(loaded->record.result)));
    tabs_->setCurrentIndex(0);
    game_->review(loaded->game, me, loaded->end);
    goTo(0);
}
#endif

// ============================================================================
// Online play (track 8)
// ============================================================================

#ifdef CHESSCPP_HAS_ONLINE
void MainWindow::openOnline() {
    if (!online_dialog_) {
        online_dialog_ = new OnlineDialog(*online_, settings_, this);
        connect(online_dialog_, &OnlineDialog::settingsChanged, this, &MainWindow::saveSettings);
    }
    online_dialog_->show();
    online_dialog_->raise();
    online_dialog_->activateWindow();
}

void MainWindow::online_state_changed(OnlineState) {
    refreshControls();
    refreshStatus();
}

void MainWindow::online_game_starting() {
    // The GameController gets the game right after this: point its opponent
    // at the server, and reset the view as startGame() does.
    online_game_ = true;
    player_.set_target(&online_->opponent());
    const Color me = online_->color();
#ifdef CHESSCPP_HAS_GAMES_DB
    if (autosaver_) {
        const std::string them = online_->opponent_name();
        autosaver_->set_players(me == Color::White ? online_->user() : them, me == Color::White ? them : online_->user(),
                                "Online game");
    }
#endif
    view_ = -1;
    hints_.clear();
    flipped_ = me == Color::Black;
    clearRanking();
    shown_plies_ = 0;
    move_model_->setStart(1, false);
    setCoach(tr("Online game against <b>%1</b>. The coach and the evaluation bar are off until it ends.")
                 .arg(qs(online_->opponent_name())));
    if (tabs_->currentIndex() != 0) tabs_->setCurrentIndex(0);
    if (online_dialog_ && !scripted_) online_dialog_->hide();
}

void MainWindow::online_game_over(const std::string& result, const std::string& reason) {
    setCoach(tr("Online game over: <b>%1</b>%2. The coach is back: step through the game to see its grades.")
                 .arg(qs(result), reason.empty() ? QString() : QStringLiteral(" (%1)").arg(qs(reason))));
    refreshBoard();
    refreshStatus();
}
#endif

// ============================================================================
// Smoke-test script
// ============================================================================

void MainWindow::runScript(Script script) {
    scripted_ = true;
    if (!script.theme.isEmpty()) {
        settings_.theme = script.theme.toStdString();
        applySettings();
    }
    practice_->setScripted(true);
    // The New game options for this run (not saved: scripted_), then one new game.
    bool fresh_game = false;
    if (script.opponent == "own" || script.opponent == "stockfish") {
        options_.engine = script.opponent == "own" || !engines_.player ? EngineKind::Own : EngineKind::Stockfish;
        fresh_game = true;
    }
    if (script.clock >= 0 && script.clock < static_cast<int>(time_control_options().size())) {
        const TimeControl tc = time_control_options()[static_cast<std::size_t>(script.clock)].tc;
        options_.time = tc.enabled() ? std::optional(tc) : std::nullopt;
        fresh_game = true;
    }
    if (!script.time.isEmpty()) {
        options_.time = script.time == "-" ? std::nullopt : parse_time_control(script.time.toStdString());
        fresh_game = true;
    }
    if (!script.variant.isEmpty()) {
        if (const auto v = parse_variant(script.variant.toStdString())) {
            options_.variant = *v;
            options_.handicap = Handicap::None;
            options_.handicap_squares.clear();
        }
        fresh_game = true;
    }
    if (script.chess960 >= 0) {
        options_.variant = Variant::Chess960;
        options_.chess960_position = script.chess960;
        fresh_game = true;
    }
    if (!script.side.isEmpty()) {
        options_.side = script.side == "black" ? Side::Black : script.side == "random" ? Side::Random : Side::White;
        fresh_game = true;
    }
    if (!script.handicap.isEmpty()) {
        if (const auto h = parse_handicap(script.handicap.toStdString())) {
            options_.variant = Variant::Standard;
            options_.handicap = *h;
            options_.handicap_squares.clear();
        }
        fresh_game = true;
    }
    if (fresh_game) newGame();
    if (script.new_game_dialog) openNewGameDialog();
    if (!script.practice.isEmpty()) {
        tabs_->setCurrentWidget(practice_);
        if (!practice_->startScenario(script.practice)) qWarning("ChessCpp: no practice scenario '%s'", qPrintable(script.practice));
    } else if (script.puzzle_run > 0) {
        tabs_->setCurrentWidget(practice_);
        practice_->startPuzzleRun(script.puzzle_run);
    }
    bool wait_online = false;  // moves go into the online game: wait for it
#ifdef CHESSCPP_HAS_ONLINE
    if (script.opponent == "online" || !script.online_server.isEmpty()) {
        openOnline();
        if (!script.online_server.isEmpty()) {
            const QStringList hp = script.online_server.split(QLatin1Char(':'));
            online_dialog_->connectAs(hp.value(0), hp.value(1, "7878"), script.online_user,
                                      script.online_password.isEmpty() ? "password-" + script.online_user : script.online_password, true);
            wait_online = !script.online_challenge.isEmpty();
        }
    }
#endif
    auto* timer = new QTimer(this);
    auto finish_at = std::make_shared<std::optional<std::chrono::steady_clock::time_point>>();
    const auto give_up_at = std::chrono::steady_clock::now() + 90s;  // never hang a smoke test
    connect(timer, &QTimer::timeout, this, [=, this]() mutable {
        const bool late = std::chrono::steady_clock::now() > give_up_at;
#ifdef CHESSCPP_HAS_ONLINE
        if (wait_online && !late) {
            if (online_->state() == OnlineState::LoggedIn && !script.online_challenge.isEmpty()) {
                online_dialog_->challenge(script.online_challenge == "*" ? QString() : script.online_challenge);
                script.online_challenge.clear();
            }
            if (!online_->in_game()) return;
            wait_online = false;
        }
#endif
        if (mode() == Mode::Practice) {  // moves go to the scenario or the puzzle run
            if (practice_->busy() && !late) return;
            if (!script.moves.isEmpty() && !late) {
                if (!practice_->movableColor()) {
                    script.moves.clear();  // finished: nothing more to play
                    return;
                }
                const auto m = parse_uci(practice_->position(), script.moves.takeFirst().toStdString());
                if (m) practice_->play(*m);
                return;
            }
        }
        if (!script.moves.isEmpty() && !late) {
            if (!game_->my_turn()) return;
            const auto m = parse_uci(game_->game().position(), script.moves.takeFirst().toStdString());
            if (m) game_->play(*m);
            return;
        }
        if (game_->state() == GameState::EngineThinking && !late && !online_game_) return;
        if (!script.take_over.isEmpty()) {
            play_as_->setCurrentIndex(script.take_over == "black" ? 1 : 0);
            playFromHere();
            script.take_over.clear();
            return;  // the engine may move first now
        }
        if (script.resign) {
            if (online_game_) {
#ifdef CHESSCPP_HAS_ONLINE
                online_->resign();
#endif
            } else {
                game_->resign();  // GameOver: the autosaver stores it
            }
            script.resign = false;
        }
        if (script.rank) {
            rankMoves();
            script.rank = false;
        }
        if (script.tab >= 0) {
            tabs_->setCurrentIndex(script.tab);
            if (script.lesson >= 0) startLesson(script.lesson);
            script.tab = -1;
        }
#ifdef CHESSCPP_HAS_GAMES_DB
        if (script.open_game && games_db_) {
            if (auto list = games_db_->list(1); list && !list->empty()) openStoredGame(static_cast<qint64>(list->front().id));
            script.open_game = false;
        }
#endif
        if (!*finish_at) *finish_at = std::chrono::steady_clock::now() + 5s;  // let the coach catch up
        if (std::chrono::steady_clock::now() < **finish_at) return;
        timer->stop();
        QPixmap shot = grab();
        // A dialog is its own window: draw it over the picture, centred.
        const auto overlay = [&shot](QWidget* window) {
            if (!window || !window->isVisible()) return;
            const QPixmap dialog = window->grab();
            QPainter painter(&shot);
            const QPoint at(std::max(0, (shot.width() - dialog.width()) / 2), std::max(0, (shot.height() - dialog.height()) / 2));
            painter.fillRect(QRect(at + QPoint(4, 4), dialog.size()), QColor(0, 0, 0, 60));  // a shadow
            painter.drawPixmap(at, dialog);
            painter.setPen(QColor(90, 90, 90));
            painter.drawRect(QRect(at, dialog.size()).adjusted(0, 0, -1, -1));
        };
#ifdef CHESSCPP_HAS_ONLINE
        overlay(online_dialog_);
#endif
        overlay(new_game_dialog_);
        shot.save(script.screenshot);
        QApplication::quit();
    });
    timer->start(300);
}
