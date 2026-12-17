/**
 * @file main.cpp
 * @brief The desktop app's entry point: finds Stockfish, starts its engine
 *        instances and opens the main window.
 *
 * Without Stockfish the app still runs: our own engine is the opponent, the
 * coach and the analyst. The command-line flags (the --screenshot smoke test,
 * --opponent, --no-stockfish) are listed in main().
 */

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>

#include "engine/uci_engine.hpp"
#include "search/own_engine.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_settings_store.hpp"
#include "ui/script_runner.hpp"

namespace {

// Where to look for Stockfish, in order.
QString findStockfish() {
    const QString saved = QString::fromStdString(chess::AppSettings::load(QtSettingsStore()).engine_path);
    if (!saved.isEmpty() && QFileInfo(saved).isExecutable()) return saved;
    if (const QString env = qEnvironmentVariable("CHESS_STOCKFISH"); !env.isEmpty() && QFileInfo(env).isExecutable()) return env;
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
// PeSTO (in our matches the bundled network is weaker).
std::unique_ptr<chess::IEngine> ownStandIn() {
    chess::search::Options options;
    options.threads = 2;
    return std::make_unique<chess::OwnEngine>(options);
}

}  // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("Chess");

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
            nullptr, "Chess",
            "Stockfish was not found.\n\nChess can play with its own engine instead (it also coaches you, "
            "a little less well). Or download Stockfish from https://stockfishchess.org (or: sudo apt install "
            "stockfish) and pick the program now.\n\nPick the Stockfish program now?");
        if (answer == QMessageBox::Yes) exe = QFileDialog::getOpenFileName(nullptr, "Where is Stockfish?");
    }

    Engines engines;
    if (!exe.isEmpty()) {
        const auto start = [&](int threads) { return chess::UciEngine::start({.exe = exe.toStdString(), .threads = threads}); };
        // Each one starts only if the one before did; the first failure says why.
        auto player = start(1);
        decltype(player) coach = std::unexpected(std::string{}), analyst = std::unexpected(std::string{});
        if (player) coach = start(2);
        if (coach) analyst = start(2);
        if (player && coach && analyst) {
            engines.player = std::move(*player);
            engines.coach = std::move(*coach);
            engines.analyst = std::move(*analyst);
            QtSettingsStore().set("engine/path", exe.toStdString());
        } else {
            const std::string why = !player ? player.error() : !coach ? coach.error() : analyst.error();
            QtSettingsStore().set("engine/path", "");  // ask again next time
            if (!scripted)
                QMessageBox::warning(nullptr, "Chess",
                                     QString("Could not start Stockfish:\n%1\n\nUsing our own engine instead.").arg(QString::fromStdString(why)));
            engines = {};
        }
    }
    if (!engines.coach) {  // no Stockfish: our engine everywhere
        engines.coach = ownStandIn();
        engines.analyst = ownStandIn();
        engines.coach_name = "Chess engine";
    }

    MainWindow window(std::move(engines));
    window.show();

    // The opponent: --opponent stockfish|own, or CHESS_OPPONENT.
    const QString opponent = !option("--opponent").isEmpty() ? option("--opponent") : qEnvironmentVariable("CHESS_OPPONENT");

    // Smoke test: Chess --screenshot out.png [--moves e2e4,g1f3] [--rank | --good-moves] [--tab N]
    //   [--goal a1a5 [--plan-engine]]   (a plan after the moves; the engine plays that side)
    //   [--strategy "white: only rooks|black: hunt their queen" [--apply [--plan-engine]] [--comment]]
    //                                   (plan lines, | between them, each for the side before its colon (else the
    //                                    side to move); --apply clicks Plan, which asks the local AI)
    //   [--theme Blue] [--opponent own|stockfish] [--resign] [--open-game file.pgn]
    //   [--review [--review-at N] [--review-link c13] [--review-play e7e5,d7d6]]
    //                                   (Game review once the game is over; then show position N, click a
    //                                    summary link, play moves on the board from there)
    //   [--side white|black|random] [--time 3+2|-] [--new-game-dialog]
    //   [--paste-image board.png]       (a screenshot read into the Position editor)
    // Tabs: 0 Play, 1 Position editor.
    if (const QString shot = option("--screenshot"); !shot.isEmpty()) {
        const QString moves = option("--moves");
        const auto number = [&](const QString& name) { return option(name).isEmpty() ? -1 : option(name).toInt(); };
        window.runScript({.moves = moves.isEmpty() ? QStringList{} : moves.split(QLatin1Char(',')),
                          .tab = number("--tab"),
                          .rank = args.contains("--rank") || args.contains("--good-moves"),
                          .good_moves = args.contains("--good-moves"),
                          .goal = option("--goal"),
                          .plan_engine = args.contains("--plan-engine"),
                          .strategy = option("--strategy"),
                          .apply_strategy = args.contains("--apply"),
                          .comment = args.contains("--comment"),
                          .theme = option("--theme"),
                          .opponent = opponent,
                          .resign = args.contains("--resign"),
                          .open_game = option("--open-game"),
                          .review = args.contains("--review"),
                          .review_at = number("--review-at"),
                          .review_link = option("--review-link"),
                          .review_moves = option("--review-play").isEmpty() ? QStringList{} : option("--review-play").split(QLatin1Char(',')),
                          .side = option("--side"),
                          .time = option("--time"),
                          .new_game_dialog = args.contains("--new-game-dialog"),
                          .paste_image = option("--paste-image"),
                          .screenshot = shot});
    } else if (!opponent.isEmpty()) {
        window.setOpponent(opponent);
    }
    return QApplication::exec();
}
