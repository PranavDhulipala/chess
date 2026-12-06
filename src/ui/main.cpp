// ChessCpp desktop app: finds Stockfish, starts its engine instances and
// opens the main window. Without Stockfish the app still runs: our own
// engine (track 9) is the opponent, the coach and the analyst.

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>

#include "chesscpp/version.hpp"
#include "engine/uci_engine.hpp"
#include "search/own_engine.hpp"
#include "security/crash_handler.hpp"
#include "ui/lesson_loader.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_settings_store.hpp"

namespace {

// Where to look for Stockfish, in order.
QString findStockfish() {
    const QString saved = QString::fromStdString(chess::AppSettings::load(QtSettingsStore()).engine_path);
    if (!saved.isEmpty() && QFileInfo(saved).isExecutable()) return saved;
    if (const QString env = qEnvironmentVariable("CHESSCPP_STOCKFISH"); !env.isEmpty() && QFileInfo(env).isExecutable()) return env;
    const QDir here(QCoreApplication::applicationDirPath());
    for (const QString& name : {QStringLiteral("engine/stockfish.exe"), QStringLiteral("engine/stockfish")}) {
        if (QFileInfo(here.filePath(name)).isExecutable()) return here.filePath(name);
    }
    if (const QString onPath = QStandardPaths::findExecutable("stockfish"); !onPath.isEmpty()) return onPath;
    // Ubuntu's package installs it into /usr/games, which is not always on PATH.
    if (QFileInfo("/usr/games/stockfish").isExecutable()) return "/usr/games/stockfish";
    return {};
}

// Our engine standing in for Stockfish as coach or analyst: full strength,
// PeSTO (in our matches the bundled network is weaker; see docs/labs/track09.md).
std::unique_ptr<chess::IEngine> ownStandIn() {
    chess::search::Options options;
    options.threads = 2;
    return std::make_unique<chess::OwnEngine>(options);
}

}  // namespace

int main(int argc, char* argv[]) {
    // Track 11: opt-in crash reports (minidumps on Windows) into $CHESSCPP_CRASH_DIR.
    chess::security::install_crash_handler_from_env(chess::version::full);
    QApplication app(argc, argv);
    QApplication::setApplicationName("ChessCpp");

    const QStringList args = QApplication::arguments();
    const auto option = [&](const QString& name) {
        const auto i = args.indexOf(name);
        return i >= 0 && i + 1 < args.size() ? args[i + 1] : QString();
    };
    const bool scripted = !option("--screenshot").isEmpty();
    // --no-stockfish: behave as if Stockfish were not installed (to check the fallback).
    QString exe = args.contains("--no-stockfish") ? QString() : findStockfish();
    if (exe.isEmpty() && !scripted && !args.contains("--no-stockfish")) {
        const auto answer = QMessageBox::question(
            nullptr, "ChessCpp",
            "Stockfish was not found.\n\nChessCpp can play with its own engine instead (it also coaches you, "
            "a little less well). Or download Stockfish from https://stockfishchess.org (or: sudo apt install "
            "stockfish) and pick the program now.\n\nPick the Stockfish program now?");
        if (answer == QMessageBox::Yes) exe = QFileDialog::getOpenFileName(nullptr, "Where is Stockfish?");
    }

    Engines engines;
    if (!exe.isEmpty()) {
        const auto start = [&](int threads) { return chess::UciEngine::start({.exe = exe.toStdString(), .threads = threads}); };
        auto player = start(1);
        auto coach = player ? start(2) : std::move(player);
        auto analyst = coach ? start(2) : std::move(coach);
        if (player && coach && analyst) {
            engines.player = std::move(*player);
            engines.coach = std::move(*coach);
            engines.analyst = std::move(*analyst);
            QtSettingsStore().set("engine/path", exe.toStdString());
        } else {
            const std::string why = !player ? player.error() : !coach ? coach.error() : analyst.error();
            QtSettingsStore().set("engine/path", "");  // ask again next time
            if (!scripted)
                QMessageBox::warning(nullptr, "ChessCpp",
                                     QString("Could not start Stockfish:\n%1\n\nUsing ChessCpp's own engine instead.").arg(QString::fromStdString(why)));
            engines = {};
        }
    }
    if (!engines.coach) {  // no Stockfish: our engine everywhere
        engines.coach = ownStandIn();
        engines.analyst = ownStandIn();
        engines.coach_name = "ChessCpp engine";
    }

    auto lessons = loadLessons(":/data/lessons.json");
    if (!lessons) QMessageBox::warning(nullptr, "ChessCpp", QString::fromStdString(lessons.error()));

    MainWindow window(std::move(engines), lessons ? std::move(*lessons) : std::vector<chess::Lesson>{});
    window.show();

    // The opponent: --opponent stockfish|own|online, or CHESSCPP_OPPONENT.
    const QString opponent = !option("--opponent").isEmpty() ? option("--opponent") : qEnvironmentVariable("CHESSCPP_OPPONENT");

    // Smoke test: ChessCpp --screenshot out.png [--moves e2e4,g1f3] [--rank] [--tab N] [--lesson N]
    //   [--clock N] [--theme Blue] [--opponent own|stockfish|online] [--resign] [--open-game]
    //   [--online host:port --online-user NAME [--online-password PW] [--online-challenge NAME|*]]
    //   Track 13: [--variant chess960|koth|three-check|atomic|crazyhouse] [--chess960 N] [--side white|black|random] [--take-over white|black]
    //   [--handicap queen|rook|knight|two-pieces|pawn-and-move] [--time 3+2|-] [--new-game-dialog]
    //   [--practice SCENARIO-ID] [--puzzle-run [MINUTES]]   (--moves then go into the scenario or the run)
    // Tabs: 0 Play, 1 Lessons, 2 Position editor, 3 Games (if the game database is available), then Practice.
    if (const QString shot = option("--screenshot"); !shot.isEmpty()) {
        const QString moves = option("--moves");
        const auto number = [&](const QString& name) { return option(name).isEmpty() ? -1 : option(name).toInt(); };
        int puzzle_run = -1;  // --puzzle-run [minutes]: 3 minutes unless a number follows
        if (args.contains("--puzzle-run")) {
            bool ok = false;
            const int minutes = option("--puzzle-run").toInt(&ok);
            puzzle_run = ok && minutes > 0 ? minutes : 3;
        }
        window.runScript({.moves = moves.isEmpty() ? QStringList{} : moves.split(QLatin1Char(',')),
                          .tab = number("--tab"),
                          .lesson = number("--lesson"),
                          .rank = args.contains("--rank"),
                          .clock = number("--clock"),
                          .theme = option("--theme"),
                          .opponent = opponent,
                          .resign = args.contains("--resign"),
                          .open_game = args.contains("--open-game"),
                          .online_server = option("--online"),
                          .online_user = option("--online-user"),
                          .online_password = option("--online-password"),
                          .online_challenge = option("--online-challenge"),
                          .variant = option("--variant"),
                          .chess960 = number("--chess960"),
                          .side = option("--side"),
                          .take_over = option("--take-over"),
                          .handicap = option("--handicap"),
                          .time = option("--time"),
                          .new_game_dialog = args.contains("--new-game-dialog"),
                          .practice = option("--practice"),
                          .puzzle_run = puzzle_run,
                          .screenshot = shot});
    } else if (!opponent.isEmpty()) {
        window.setOpponent(opponent);
    }
    return QApplication::exec();
}
