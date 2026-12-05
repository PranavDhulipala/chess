#include "ui/main_window.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <format>

#include "app/levels.hpp"
#include "core/notation.hpp"
#include "ui/board_widget.hpp"
#include "ui/eval_bar.hpp"

using namespace chess;
using namespace std::chrono_literals;

namespace {

QString qs(std::string_view s) { return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())); }

QString gradeColor(Grade g) {
    switch (g) {
        case Grade::Best: return "#1b8a3a";
        case Grade::Good: return "#4f9a2f";
        case Grade::Inaccuracy: return "#b8960b";
        case Grade::Mistake: return "#e0782a";
        case Grade::Blunder: return "#d32f2f";
    }
    return "#000";
}

QString gradeTag(Grade g, const QString& prefix = {}) {
    return QStringLiteral("<span style='color:%1;font-weight:bold'>%2 %3%4</span>")
        .arg(gradeColor(g), qs(grade_symbol(g)), prefix, qs(grade_name(g)));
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

std::string sanOf(const Position& pos, std::string_view uci) {
    const auto m = parse_uci(pos, uci);
    return m ? to_san(pos, *m) : std::string(uci);
}

QSettings& settings() {
    static QSettings s("ChessCpp", "ChessCpp");
    return s;
}

}  // namespace

template <typename F>
void MainWindow::post(F f) {
    // Queued to the UI thread. `this` is the context object: if the window is
    // gone by then, Qt drops the call instead of running it on a dead object.
    QMetaObject::invokeMethod(this, std::move(f), Qt::QueuedConnection);
}

// ============================================================================
// Construction
// ============================================================================

MainWindow::MainWindow(Engines engines, std::vector<Lesson> lessons, QWidget* parent)
    : QMainWindow(parent), engines_(std::move(engines)), lessons_(std::move(lessons)) {
    setWindowTitle(tr("ChessCpp"));

    board_ = new BoardWidget;
    eval_bar_ = new EvalBar;
    status_ = new QLabel;
    status_->setAlignment(Qt::AlignCenter);
    QFont sf = status_->font();
    sf.setPointSize(sf.pointSize() + 2);
    status_->setFont(sf);

    auto* boardRow = new QHBoxLayout;
    boardRow->addWidget(eval_bar_);
    boardRow->addWidget(board_, 1);
    auto* left = new QWidget;
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->addLayout(boardRow, 1);
    leftLayout->addWidget(status_);

    tabs_ = new QTabWidget;
    tabs_->addTab(buildPlayTab(), tr("Play"));
    tabs_->addTab(buildLessonsTab(), tr("Lessons"));
    tabs_->addTab(buildEditorTab(), tr("Position editor"));
    tabs_->setMinimumWidth(380);

    auto* splitter = new QSplitter;
    splitter->addWidget(left);
    splitter->addWidget(tabs_);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    setCentralWidget(splitter);
    resize(1180, 760);

    connect(tabs_, &QTabWidget::currentChanged, this, &MainWindow::onTabChanged);
    connect(board_, &BoardWidget::moveChosen, this, &MainWindow::onBoardMove);
    connect(board_, &BoardWidget::squareClicked, this, &MainWindow::onEditorSquare);

    auto* left_key = new QShortcut(QKeySequence(Qt::Key_Left), this);
    connect(left_key, &QShortcut::activated, this, [this] { if (mode() == Mode::Play) goTo(shownIndex() - 1); });
    auto* right_key = new QShortcut(QKeySequence(Qt::Key_Right), this);
    connect(right_key, &QShortcut::activated, this, [this] { if (mode() == Mode::Play) goTo(shownIndex() + 1); });

    if (const auto geometry = settings().value("window/geometry").toByteArray(); !geometry.isEmpty()) restoreGeometry(geometry);
    newGame();
}

MainWindow::~MainWindow() {
    settings().setValue("window/geometry", saveGeometry());
    // Stop the engines (joining their threads) while the window still exists.
    engines_.player.reset();
    engines_.coach.reset();
    engines_.analyst.reset();
}

QWidget* MainWindow::buildPlayTab() {
    auto* tab = new QWidget;
    auto* layout = new QVBoxLayout(tab);

    auto* form = new QFormLayout;
    level_ = new QComboBox;
    for (const auto& l : levels()) level_->addItem(qs(l.name));
    level_->setCurrentIndex(settings().value("play/level", 3).toInt());
    connect(level_, &QComboBox::currentIndexChanged, this, [](int i) { settings().setValue("play/level", i); });
    color_ = new QComboBox;
    color_->addItems({tr("White"), tr("Black"), tr("Random")});
    color_->setCurrentIndex(settings().value("play/color", 0).toInt());
    connect(color_, &QComboBox::currentIndexChanged, this, [](int i) { settings().setValue("play/color", i); });
    form->addRow(tr("Opponent:"), level_);
    form->addRow(tr("You play:"), color_);
    layout->addLayout(form);

    auto* buttons = new QGridLayout;
    auto* new_game = new QPushButton(tr("New game"));
    take_back_ = new QPushButton(tr("Take back"));
    hint_ = new QPushButton(tr("Hint"));
    auto* flip = new QPushButton(tr("Flip board"));
    buttons->addWidget(new_game, 0, 0);
    buttons->addWidget(take_back_, 0, 1);
    buttons->addWidget(hint_, 1, 0);
    buttons->addWidget(flip, 1, 1);
    layout->addLayout(buttons);
    connect(new_game, &QPushButton::clicked, this, &MainWindow::newGame);
    connect(take_back_, &QPushButton::clicked, this, &MainWindow::takeBack);
    connect(hint_, &QPushButton::clicked, this, &MainWindow::hint);
    connect(flip, &QPushButton::clicked, this, [this] {
        flipped_ = !flipped_;
        refreshBoard();
    });

    auto* coachBox = new QGroupBox(tr("Coach"));
    auto* coachLayout = new QVBoxLayout(coachBox);
    coach_on_ = new QCheckBox(tr("Grade my moves"));
    coach_on_->setChecked(settings().value("play/coach", true).toBool());
    connect(coach_on_, &QCheckBox::toggled, this, [this](bool on) {
        settings().setValue("play/coach", on);
        refreshMoveList();
    });
    coach_ = new QLabel;
    coach_->setWordWrap(true);
    coach_->setTextFormat(Qt::RichText);
    coach_->setMinimumHeight(70);
    coach_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    coachLayout->addWidget(coach_on_);
    coachLayout->addWidget(coach_);
    layout->addWidget(coachBox);

    moves_ = new QTableWidget(0, 3);
    moves_->setHorizontalHeaderLabels({"#", tr("White"), tr("Black")});
    moves_->verticalHeader()->hide();
    moves_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    moves_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    moves_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    moves_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    moves_->setSelectionMode(QAbstractItemView::SingleSelection);
    moves_->setMinimumHeight(140);
    connect(moves_, &QTableWidget::cellClicked, this, [this](int row, int col) {
        if (auto* item = moves_->item(row, col); item && item->data(Qt::UserRole).isValid())
            goTo(item->data(Qt::UserRole).toInt() + 1);
    });
    layout->addWidget(moves_, 2);

    auto* nav = new QHBoxLayout;
    nav_first_ = new QPushButton(QStringLiteral("⏮"));
    nav_prev_ = new QPushButton(QStringLiteral("◀"));
    nav_next_ = new QPushButton(QStringLiteral("▶"));
    nav_last_ = new QPushButton(QStringLiteral("⏭"));
    for (auto* b : {nav_first_, nav_prev_, nav_next_, nav_last_}) nav->addWidget(b);
    nav_first_->setToolTip(tr("Start of the game"));
    nav_prev_->setToolTip(tr("Previous move (Left arrow)"));
    nav_next_->setToolTip(tr("Next move (Right arrow)"));
    nav_last_->setToolTip(tr("Back to the game"));
    connect(nav_first_, &QPushButton::clicked, this, [this] { goTo(0); });
    connect(nav_prev_, &QPushButton::clicked, this, [this] { goTo(shownIndex() - 1); });
    connect(nav_next_, &QPushButton::clicked, this, [this] { goTo(shownIndex() + 1); });
    connect(nav_last_, &QPushButton::clicked, this, [this] { goTo(static_cast<int>(game_.positions().size()) - 1); });
    layout->addLayout(nav);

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
    connect(lesson_list_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        if (item->data(0, Qt::UserRole).isValid()) startLesson(item->data(0, Qt::UserRole).toInt());
    });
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
    connect(retry, &QPushButton::clicked, this, [this] { if (lesson_) startLesson(lesson_->index); });
    connect(lesson_next_, &QPushButton::clicked, this, [this] { if (lesson_) startLesson(lesson_->index + 1); });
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
    editor_play_ = new QPushButton(tr("Play from here vs Stockfish"));
    playRow->addWidget(editor_me_);
    playRow->addWidget(editor_play_, 1);
    layout->addLayout(playRow);
    connect(editor_play_, &QPushButton::clicked, this, &MainWindow::playFromEditor);
    layout->addStretch();
    return tab;
}

MainWindow::Mode MainWindow::mode() const {
    switch (tabs_ ? tabs_->currentIndex() : 0) {
        case 1: return Mode::Lessons;
        case 2: return Mode::Editor;
        default: return Mode::Play;
    }
}

void MainWindow::onTabChanged(int) {
    hints_.clear();
    switch (mode()) {
        case Mode::Play:
            flipped_ = me_ == Color::Black;
            setStatus(over_ ? status_->text() : myTurn() ? tr("Your move.") : tr("Stockfish is thinking…"));
            if (over_) checkGameOver();
            break;
        case Mode::Lessons:
            if (!lesson_) showLessonList();
            else flipped_ = lessons_[static_cast<std::size_t>(lesson_->index)].learner == Color::Black;
            break;
        case Mode::Editor:
            setStatus(tr("Editing a position."));
            openEditor();
            break;
    }
    refreshBoard();
}

// ============================================================================
// Play
// ============================================================================

void MainWindow::newGame() {
    int c = color_->currentIndex();
    if (c == 2) c = static_cast<int>(QRandomGenerator::global()->bounded(2));
    startGame(Position::start(), c == 0 ? Color::White : Color::Black);
}

void MainWindow::startGame(const Position& start, Color me) {
    ++generation_;
    engines_.player->cancel_pending();
    engines_.analyst->cancel_pending();
    game_ = Game(start);
    notes_.clear();
    me_ = me;
    over_ = false;
    engine_thinking_ = false;
    view_ = -1;
    hint_step_ = 0;
    hints_.clear();
    flipped_ = me == Color::Black;
    clearRanking();
    setCoach(tr("<span style='color:gray'>Make a move and the coach will grade it.</span>"));
    if (tabs_->currentIndex() != 0) tabs_->setCurrentIndex(0);
    refreshBoard();
    refreshMoveList();
    requestAnalysis(start.fen());
    if (checkGameOver()) return;
    if (start.side_to_move() != me_) requestEngineMove();
    else setStatus(start.in_check() ? tr("Check! Your move.") : tr("Your move."));
}

bool MainWindow::myTurn() const {
    return !over_ && !engine_thinking_ && view_ < 0 && game_.position().side_to_move() == me_;
}

const Position& MainWindow::shownPosition() const {
    const auto positions = game_.positions();
    if (view_ < 0 || view_ >= static_cast<int>(positions.size())) return positions.back();
    return positions[static_cast<std::size_t>(view_)];
}

int MainWindow::shownIndex() const {
    return view_ < 0 ? static_cast<int>(game_.positions().size()) - 1 : view_;
}

void MainWindow::goTo(int index) {
    const int last = static_cast<int>(game_.positions().size()) - 1;
    index = std::clamp(index, 0, last);
    view_ = index == last ? -1 : index;
    hints_.clear();
    if (view_ >= 0) setStatus(tr("Reviewing move %1 of %2. Press ⏭ to go back to the game.").arg(index).arg(last));
    else if (!over_) setStatus(myTurn() ? tr("Your move.") : tr("Stockfish is thinking…"));
    else checkGameOver();
    refreshBoard();
    refreshMoveList();
    requestAnalysis(shownPosition().fen(), 400ms);
}

void MainWindow::onBoardMove(Move m) {
    if (mode() == Mode::Lessons) return onLessonMove(m);
    if (mode() == Mode::Play && myTurn()) playUserMove(m);
}

void MainWindow::playUserMove(Move m) {
    const Position before = game_.position();
    const std::string san = to_san(before, m);
    if (!game_.play(m)) return;
    notes_.push_back({san, std::nullopt, {}});
    hint_step_ = 0;
    hints_.clear();
    refreshBoard();
    refreshMoveList();
    requestAnalysis(game_.position().fen());
    updateFeedback();
    if (checkGameOver()) return;
    requestEngineMove();
}

void MainWindow::requestEngineMove() {
    engine_thinking_ = true;
    refreshControls();
    setStatus(tr("Stockfish is thinking…"));
    const auto& level = levels()[static_cast<std::size_t>(std::clamp(level_->currentIndex(), 0, 10))];
    const auto gen = generation_;
    const auto started = std::chrono::steady_clock::now();
    engines_.player->search_async(
        {.fen = game_.position().fen(), .movetime = level.movetime, .multipv = 1, .strength = level.strength},
        [this, gen, started](SearchOutcome outcome) {
            post([this, gen, started, outcome] {
                if (gen != generation_) return;  // the game changed meanwhile
                if (!outcome || outcome->bestmove.empty()) {
                    engine_thinking_ = false;
                    setStatus(tr("Engine error: %1").arg(outcome ? tr("no move") : qs(outcome.error())));
                    refreshControls();
                    return;
                }
                // Don't answer instantly: a short pause makes the game easier to follow.
                const auto elapsed = std::chrono::steady_clock::now() - started;
                const auto wait = std::max<long long>(0, (450ms - std::chrono::duration_cast<std::chrono::milliseconds>(elapsed)).count());
                QTimer::singleShot(static_cast<int>(wait), this, [this, gen, move = outcome->bestmove] {
                    if (gen == generation_) applyEngineMove(move);
                });
            });
        });
}

void MainWindow::applyEngineMove(const std::string& uci) {
    const Position before = game_.position();
    const auto m = parse_uci(before, uci);
    engine_thinking_ = false;
    if (!m || !game_.play(*m)) {
        setStatus(tr("The engine sent an illegal move: %1").arg(qs(uci)));
        return;
    }
    notes_.push_back({to_san(before, *m), std::nullopt, {}});
    view_ = -1;
    refreshBoard();
    refreshMoveList();
    requestAnalysis(game_.position().fen());
    if (checkGameOver()) return;
    setStatus(game_.position().in_check() ? tr("Check! Your move.") : tr("Your move."));
    refreshControls();
}

bool MainWindow::checkGameOver() {
    const GameResult r = game_.result();
    if (r.outcome == Outcome::Ongoing) {
        over_ = false;
        return false;
    }
    over_ = true;
    engine_thinking_ = false;
    QString msg;
    switch (r.reason) {
        case EndReason::Checkmate: {
            const bool i_won = (r.outcome == Outcome::WhiteWins) == (me_ == Color::White);
            msg = i_won ? tr("Checkmate — you win! \U0001F389") : tr("Checkmate — Stockfish wins.");
            break;
        }
        case EndReason::Stalemate: msg = tr("Stalemate — draw."); break;
        case EndReason::FiftyMoveRule: msg = tr("Draw by the 50-move rule."); break;
        case EndReason::ThreefoldRepetition: msg = tr("Draw by threefold repetition."); break;
        case EndReason::InsufficientMaterial: msg = tr("Draw — insufficient material."); break;
        case EndReason::None: break;
    }
    if (view_ < 0) setStatus(msg);
    refreshControls();
    refreshEval();
    return true;
}

void MainWindow::takeBack() {
    if (game_.moves().empty() || mode() != Mode::Play) return;
    ++generation_;
    engines_.player->cancel_pending();
    view_ = -1;
    game_.undo();
    notes_.pop_back();
    while (!game_.moves().empty() && game_.position().side_to_move() != me_) {
        game_.undo();
        notes_.pop_back();
    }
    over_ = false;
    engine_thinking_ = false;
    hint_step_ = 0;
    hints_.clear();
    setCoach(tr("<span style='color:gray'>Move taken back. Try to find a better one!</span>"));
    refreshBoard();
    refreshMoveList();
    if (game_.position().side_to_move() != me_) requestEngineMove();
    else setStatus(tr("Your move."));
}

void MainWindow::hint() {
    if (!myTurn()) return;
    const std::string fen = game_.position().fen();
    const auto it = analysis_.find(fen);
    if (it == analysis_.end() || it->second.bestmove.empty()) {
        setCoach(tr("The coach is still thinking — press Hint again in a moment."));
        requestAnalysis(fen);
        return;
    }
    const auto m = parse_uci(game_.position(), it->second.bestmove);
    if (!m) return;
    hint_step_ = std::min(hint_step_ + 1, 2);
    if (hint_step_ == 1) {
        hints_ = {m->from};
        setCoach(tr("Hint: move the highlighted piece. Press <b>Hint</b> again to see where."));
    } else {
        hints_ = {m->from, m->to};
        setCoach(tr("Hint: the best move is <b>%1</b>.").arg(qs(to_san(game_.position(), *m))));
    }
    board_->setHints(hints_);
}

// ============================================================================
// Coach and analysis
// ============================================================================

void MainWindow::requestAnalysis(const std::string& fen, std::chrono::milliseconds time) {
    if (analysis_.contains(fen) || analysis_requested_.contains(fen)) return;
    analysis_requested_.insert(fen);
    engines_.coach->search_async({.fen = fen, .movetime = time, .multipv = 1, .strength = Strength::full()},
                                 [this, fen](SearchOutcome outcome) {
                                     post([this, fen, outcome] {
                                         analysis_requested_.erase(fen);
                                         if (!outcome) return;  // cancelled or failed: it is optional
                                         analysis_[fen] = *outcome;
                                         onAnalysis(fen);
                                     });
                                 });
}

void MainWindow::onAnalysis(const std::string&) {
    refreshEval();
    updateFeedback();
}

void MainWindow::updateFeedback() {
    const auto positions = game_.positions();
    const auto moves = game_.moves();
    for (std::size_t i = 0; i < notes_.size() && i < moves.size(); ++i) {
        PlyNote& note = notes_[i];
        const Position& before = positions[i];
        if (note.feedback || before.side_to_move() != me_) continue;  // graded already, or not my move
        const auto pre = analysis_.find(before.fen());
        const auto post = analysis_.find(positions[i + 1].fen());
        if (pre == analysis_.end() || post == analysis_.end()) continue;
        const auto pre_score = pre->second.score();
        const auto post_score = post->second.score();
        if (!pre_score || !post_score || pre->second.bestmove.empty()) continue;

        const bool is_best = to_uci(moves[i]) == pre->second.bestmove;
        note.feedback = assess_move(*pre_score, *post_score, is_best);
        note.best_san = sanOf(before, pre->second.bestmove);

        // Show it in the coach box if this is my latest move.
        const bool latest = i + 2 >= notes_.size();
        if (!latest || !coach_on_->isChecked()) continue;
        const Feedback& fb = *note.feedback;
        QString html = gradeTag(fb.grade, qs(note.san) + ": ");
        if (!fb.note.empty()) html += "<br>" + qs(fb.note);
        if (fb.grade != Grade::Best) {
            html += tr("<br>Best was <b>%1</b>.").arg(qs(note.best_san));
            if (fb.grade == Grade::Mistake || fb.grade == Grade::Blunder)
                html += tr(" <span style='color:gray'>Tip: press <b>Take back</b> and look for it.</span>");
        }
        html += tr("<br><span style='color:gray'>Position: %1.</span>").arg(qs(describe_position(*post_score)));
        setCoach(html);
    }
    refreshMoveList();
}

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
    rank_info_->setText(tr("Stockfish is checking all %1 moves…").arg(legal.size()));
    const int n = static_cast<int>(legal.size());
    const auto time = std::chrono::milliseconds(std::min(4000, 1200 + 60 * n));
    engines_.analyst->search_async({.fen = fen, .movetime = time, .multipv = n, .strength = Strength::full()},
                                   [this, fen](SearchOutcome outcome) {
                                       post([this, fen, outcome] {
                                           if (fen != rank_fen_) return;  // a newer ranking was requested
                                           if (!outcome) {
                                               rank_info_->setText(tr("Error: %1").arg(qs(outcome.error())));
                                               return;
                                           }
                                           const auto pos = Position::from_fen(fen);
                                           if (!pos) return;
                                           struct Entry { Move move; Score score; };
                                           std::vector<Entry> scored;
                                           std::vector<Move> unscored = pos->legal_moves();
                                           for (const auto& line : outcome->lines) {
                                               if (line.pv.empty()) continue;
                                               const auto m = parse_uci(*pos, line.pv.front());
                                               if (!m) continue;
                                               if (std::erase(unscored, *m) == 0) continue;  // duplicate
                                               scored.push_back({*m, line.score});
                                           }
                                           std::ranges::stable_sort(scored, std::greater{}, [](const Entry& e) { return to_centipawns(e.score); });
                                           const int best = scored.empty() ? 0 : to_centipawns(scored.front().score);
                                           const QString side = colorName(pos->side_to_move());
                                           rank_info_->setText(tr("%1 to move. Scores are from %1's side: + is good for %1. "
                                                                  "Hover a move to see it on the board.").arg(side));
                                           int rankNo = 1;
                                           for (const auto& e : scored) {
                                               const int cp = to_centipawns(e.score);
                                               const Grade g = classify(win_chance(best) - win_chance(cp), cp == best);
                                               auto* item = new QTreeWidgetItem({QString::number(rankNo++), qs(to_san(*pos, e.move)),
                                                                                 qs(grade_symbol(g)) + " " + qs(grade_name(g)),
                                                                                 qs(to_string(e.score))});
                                               item->setForeground(2, QColor(gradeColor(g)));
                                               item->setData(0, Qt::UserRole, qs(to_uci(e.move)));
                                               rank_->addTopLevelItem(item);
                                           }
                                           for (const auto& m : unscored) {
                                               auto* item = new QTreeWidgetItem({"", qs(to_san(*pos, m)), tr("not scored"), ""});
                                               item->setData(0, Qt::UserRole, qs(to_uci(m)));
                                               rank_->addTopLevelItem(item);
                                           }
                                       });
                                   });
}

// ============================================================================
// Position editor
// ============================================================================

void MainWindow::openEditor() {
    const Position& p = mode() == Mode::Lessons && lesson_ ? lesson_->game.position() : shownPosition();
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
// Lessons
// ============================================================================

void MainWindow::showLessonList() {
    ++lesson_generation_;
    lesson_.reset();
    const QStringList done = settings().value("lessons/done").toStringList();
    lesson_list_->clear();
    QTreeWidgetItem* category = nullptr;
    for (std::size_t i = 0; i < lessons_.size(); ++i) {
        const Lesson& l = lessons_[i];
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
    setStatus(tr("Pick a lesson."));
    refreshBoard();
}

void MainWindow::startLesson(int index) {
    if (index < 0 || index >= static_cast<int>(lessons_.size())) return;
    const Lesson& l = lessons_[static_cast<std::size_t>(index)];
    auto pos = Position::from_fen(l.fen);
    if (!pos) {
        setStatus(tr("Broken lesson position: %1").arg(qs(pos.error())));
        return;
    }
    ++lesson_generation_;
    lesson_ = LessonState{index, Game(*pos), 0, false, false, 0};
    flipped_ = l.learner == Color::Black;
    hints_.clear();
    lesson_category_->setText(tr("%1 · lesson %2 of %3").arg(qs(l.category)).arg(index + 1).arg(lessons_.size()));
    lesson_title_->setText(qs(l.name));
    lesson_text_->setText(qs(l.text));
    lesson_message_->clear();
    lesson_next_->hide();
    lesson_play_on_->hide();
    lesson_pages_->setCurrentIndex(1);
    refreshBoard();
    lessonAutoPlay();
}

void MainWindow::lessonAutoPlay() {
    if (!lesson_) return;
    const Lesson& l = lessons_[static_cast<std::size_t>(lesson_->index)];
    if (!l.line.empty() && lesson_->step < l.line.size() && lesson_->game.position().side_to_move() != l.learner) {
        lesson_->busy = true;
        setStatus(tr("Opponent is moving…"));
        refreshBoard();
        const auto gen = lesson_generation_;
        QTimer::singleShot(600, this, [this, gen] {
            if (gen != lesson_generation_ || !lesson_) return;
            const Lesson& les = lessons_[static_cast<std::size_t>(lesson_->index)];
            lesson_->game.play_uci(les.line[lesson_->step]);
            ++lesson_->step;
            lesson_->hint = 0;
            hints_.clear();
            lessonAutoPlay();
        });
        return;
    }
    lesson_->busy = false;
    if (!l.line.empty() && lesson_->step >= l.line.size()) return lessonComplete();
    setStatus(tr("%1 to move: your turn.").arg(colorName(lesson_->game.position().side_to_move())));
    refreshBoard();
}

void MainWindow::onLessonMove(Move m) {
    if (!lesson_ || lesson_->done || lesson_->busy) return;
    const Lesson& l = lessons_[static_cast<std::size_t>(lesson_->index)];
    const Position before = lesson_->game.position();
    const QString san = qs(to_san(before, m));
    hints_.clear();
    if (l.goal_mate) {
        const Position after = before.after(m);
        if (after.in_check() && after.legal_moves().empty()) {
            lesson_->game.play(m);
            refreshBoard();
            return lessonComplete();
        }
        lesson_message_->setText(tr("<span style='color:#e0782a'>%1 is not checkmate%2. Try again!</span>")
                                     .arg(san, after.in_check() ? tr(": the king can still escape, or the check can be stopped") : QString()));
        refreshBoard();
        return;
    }
    if (lesson_->step < l.line.size() && to_uci(m) == l.line[lesson_->step]) {
        lesson_message_->clear();
        lesson_->game.play(m);
        ++lesson_->step;
        lesson_->hint = 0;
        refreshBoard();
        lessonAutoPlay();
        return;
    }
    lesson_message_->setText(tr("<span style='color:#e0782a'>%1 isn’t the move we’re looking for. Try again, or press Hint.</span>").arg(san));
    refreshBoard();
}

void MainWindow::lessonHint() {
    if (!lesson_ || lesson_->done || lesson_->busy) return;
    const Lesson& l = lessons_[static_cast<std::size_t>(lesson_->index)];
    const Position& pos = lesson_->game.position();
    std::string uci;
    if (!l.line.empty() && lesson_->step < l.line.size()) {
        uci = l.line[lesson_->step];
    } else if (auto it = analysis_.find(pos.fen()); it != analysis_.end()) {
        uci = it->second.bestmove;
    } else {
        lesson_message_->setText(tr("Thinking about a hint… press Hint again in a moment."));
        requestAnalysis(pos.fen(), 500ms);
        return;
    }
    const auto m = parse_uci(pos, uci);
    if (!m) return;
    lesson_->hint = std::min(lesson_->hint + 1, 2);
    if (lesson_->hint == 1) {
        hints_ = {m->from};
        lesson_message_->setText(tr("Hint: use the highlighted piece. Press <b>Hint</b> again to see where it goes."));
    } else {
        hints_ = {m->from, m->to};
        lesson_message_->setText(tr("Hint: play <b>%1</b>.").arg(qs(to_san(pos, *m))));
    }
    board_->setHints(hints_);
}

void MainWindow::lessonComplete() {
    if (!lesson_) return;
    const Lesson& l = lessons_[static_cast<std::size_t>(lesson_->index)];
    lesson_->done = true;
    lesson_->busy = false;
    QStringList done = settings().value("lessons/done").toStringList();
    if (!done.contains(qs(l.name))) {
        done << qs(l.name);
        settings().setValue("lessons/done", done);
    }
    lesson_message_->setText(tr("<span style='color:#1b8a3a'><b>✓ Correct!</b></span> ") + qs(l.done));
    setStatus(tr("Lesson complete!"));
    lesson_next_->setVisible(lesson_->index + 1 < static_cast<int>(lessons_.size()));
    lesson_play_on_->setVisible(!lesson_->game.position().legal_moves().empty());
    refreshBoard();
}

void MainWindow::lessonPlayOn() {
    if (!lesson_) return;
    const Position pos = lesson_->game.position();
    const Color me = lessons_[static_cast<std::size_t>(lesson_->index)].learner;
    startGame(pos, me);
}

// ============================================================================
// Refreshing widgets
// ============================================================================

void MainWindow::refreshBoard() {
    board_->setFlipped(flipped_);
    eval_bar_->setFlipped(flipped_);
    switch (mode()) {
        case Mode::Play: {
            board_->setEditMode(false);
            board_->setPosition(shownPosition());
            const int idx = shownIndex();
            board_->setLastMove(idx > 0 ? std::optional(game_.moves()[static_cast<std::size_t>(idx - 1)]) : std::nullopt);
            board_->setMovableColor(myTurn() ? std::optional(me_) : std::nullopt);
            break;
        }
        case Mode::Lessons: {
            board_->setEditMode(false);
            if (lesson_) {
                const Game& g = lesson_->game;
                const Color learner = lessons_[static_cast<std::size_t>(lesson_->index)].learner;
                board_->setPosition(g.position());
                board_->setLastMove(g.moves().empty() ? std::nullopt : std::optional(g.moves().back()));
                const bool can_move = !lesson_->done && !lesson_->busy && g.position().side_to_move() == learner;
                board_->setMovableColor(can_move ? std::optional(learner) : std::nullopt);
            } else {
                board_->setPosition(shownPosition());
                board_->setLastMove(std::nullopt);
                board_->setMovableColor(std::nullopt);
            }
            break;
        }
        case Mode::Editor:
            board_->setEditMode(true);
            board_->setPieces(editor_board_);
            board_->setLastMove(std::nullopt);
            board_->setMovableColor(std::nullopt);
            break;
    }
    board_->setHints(hints_);
    if (mode() == Mode::Play && rank_fen_ != shownPosition().fen() && !rank_fen_.empty()) clearRanking();
    refreshEval();
    refreshControls();
}

void MainWindow::refreshEval() {
    if (mode() == Mode::Editor) {
        eval_bar_->setScore(std::nullopt);
        return;
    }
    const Position& pos = mode() == Mode::Lessons && lesson_ ? lesson_->game.position() : shownPosition();
    if (pos.legal_moves().empty()) {
        if (pos.in_check()) eval_bar_->setMated(pos.side_to_move());
        else eval_bar_->setScore(Score::cp(0));
        return;
    }
    const auto it = analysis_.find(pos.fen());
    if (it == analysis_.end()) {
        requestAnalysis(pos.fen(), 400ms);
        return;  // keep showing the previous value until the new one arrives
    }
    if (const auto s = it->second.score()) eval_bar_->setScore(whiteView(pos, *s));
}

void MainWindow::refreshMoveList() {
    moves_->clearContents();
    const Position& start = game_.start_position();
    const int offset = start.side_to_move() == Color::Black ? 1 : 0;
    const int plies = static_cast<int>(notes_.size());
    moves_->setRowCount((plies + offset + 1) / 2);
    const int shown_ply = shownIndex() - 1;
    for (int i = 0; i < plies; ++i) {
        const int k = i + offset;
        const int row = k / 2;
        const PlyNote& n = notes_[static_cast<std::size_t>(i)];
        if (!moves_->item(row, 0)) {
            auto* num = new QTableWidgetItem(QString::number(start.fullmove_number() + row) + ".");
            num->setForeground(QColor("gray"));
            moves_->setItem(row, 0, num);
        }
        QString text = qs(n.san);
        auto* item = new QTableWidgetItem;
        if (n.feedback && coach_on_->isChecked()) {
            text += "  " + qs(grade_symbol(n.feedback->grade));
            item->setForeground(QColor(gradeColor(n.feedback->grade)));
            QString tip = qs(grade_name(n.feedback->grade));
            if (!n.feedback->note.empty()) tip += "\n" + qs(n.feedback->note);
            if (n.feedback->grade != Grade::Best) tip += tr("\nBest was %1").arg(qs(n.best_san));
            item->setToolTip(tip);
        }
        item->setText(text);
        item->setData(Qt::UserRole, i);
        if (i == shown_ply) {
            QFont f = item->font();
            f.setBold(true);
            item->setFont(f);
            item->setBackground(QColor(255, 236, 160));
            item->setForeground(n.feedback && coach_on_->isChecked() ? QColor(gradeColor(n.feedback->grade)) : QColor(Qt::black));
        }
        moves_->setItem(row, 1 + k % 2, item);
    }
    if (view_ < 0) moves_->scrollToBottom();
}

void MainWindow::refreshControls() {
    const bool play = mode() == Mode::Play;
    take_back_->setEnabled(play && !game_.moves().empty());
    hint_->setEnabled(play && myTurn());
    const int idx = shownIndex();
    const int last = static_cast<int>(game_.positions().size()) - 1;
    nav_first_->setEnabled(idx > 0);
    nav_prev_->setEnabled(idx > 0);
    nav_next_->setEnabled(idx < last);
    nav_last_->setEnabled(idx < last);
}

void MainWindow::setStatus(const QString& text) { status_->setText(text); }

void MainWindow::setCoach(const QString& html) { coach_->setText(html); }

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == rank_->viewport() && event->type() == QEvent::Leave) {
        hints_.clear();
        board_->setHints(hints_);
    }
    return QMainWindow::eventFilter(watched, event);
}

// ============================================================================
// Smoke-test script
// ============================================================================

void MainWindow::runScript(QStringList moves, int tab, int lesson, bool rank, QString screenshot) {
    auto* timer = new QTimer(this);
    auto finish_at = std::make_shared<std::optional<std::chrono::steady_clock::time_point>>();
    connect(timer, &QTimer::timeout, this, [=, this]() mutable {
        if (!moves.isEmpty()) {
            if (!myTurn()) return;
            const auto m = parse_uci(game_.position(), moves.takeFirst().toStdString());
            if (m) playUserMove(*m);
            return;
        }
        if (engine_thinking_) return;
        if (rank) {
            rankMoves();
            rank = false;
        }
        if (tab >= 0) {
            tabs_->setCurrentIndex(tab);
            if (lesson >= 0) startLesson(lesson);
            tab = -1;
        }
        if (!*finish_at) *finish_at = std::chrono::steady_clock::now() + 5s;  // let the coach catch up
        if (std::chrono::steady_clock::now() < **finish_at) return;
        timer->stop();
        grab().save(screenshot);
        QApplication::quit();
    });
    timer->start(300);
}
