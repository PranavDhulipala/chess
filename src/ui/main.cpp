// ChessCpp desktop app: finds Stockfish, starts three engine instances and
// opens the main window.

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

}  // namespace

int main(int argc, char* argv[]) {
    // Track 11: opt-in crash reports (minidumps on Windows) into $CHESSCPP_CRASH_DIR.
    chess::security::install_crash_handler_from_env(chess::version::full);
    QApplication app(argc, argv);
    QApplication::setApplicationName("ChessCpp");

    QString exe = findStockfish();
    if (exe.isEmpty()) {
        QMessageBox::information(nullptr, "ChessCpp",
                                 "Stockfish was not found.\n\nDownload it from https://stockfishchess.org "
                                 "(or: sudo apt install stockfish), then pick the program in the next window.");
        exe = QFileDialog::getOpenFileName(nullptr, "Where is Stockfish?");
        if (exe.isEmpty()) return 1;
    }

    const auto start = [&](int threads) { return chess::UciEngine::start({.exe = exe.toStdString(), .threads = threads}); };
    const auto fail = [](const std::string& why) {
        QMessageBox::critical(nullptr, "ChessCpp", QString("Could not start Stockfish:\n%1").arg(QString::fromStdString(why)));
        QtSettingsStore().set("engine/path", "");  // ask again next time
        return 1;
    };
    // The opponent: Stockfish, or our own engine (track 9) with
    // "--opponent own" or CHESSCPP_OPPONENT=own. Both are just an IEngine.
    const QStringList arguments = QApplication::arguments();
    const auto opponentAt = arguments.indexOf("--opponent");
    const QString opponent = opponentAt >= 0 && opponentAt + 1 < arguments.size() ? arguments[opponentAt + 1]
                                                                                  : qEnvironmentVariable("CHESSCPP_OPPONENT");
    std::unique_ptr<chess::IEngine> player;
    if (opponent == "own") {
        player = std::make_unique<chess::OwnEngine>();
    } else {
        auto stockfish = start(1);
        if (!stockfish) return fail(stockfish.error());
        player = std::move(*stockfish);
    }
    auto coach = start(2);
    if (!coach) return fail(coach.error());
    auto analyst = start(2);
    if (!analyst) return fail(analyst.error());
    QtSettingsStore().set("engine/path", exe.toStdString());

    auto lessons = loadLessons(":/data/lessons.json");
    if (!lessons) QMessageBox::warning(nullptr, "ChessCpp", QString::fromStdString(lessons.error()));

    MainWindow window(Engines{std::move(player), std::move(*coach), std::move(*analyst)},
                      lessons ? std::move(*lessons) : std::vector<chess::Lesson>{});
    window.show();

    // Smoke test: ChessCpp --screenshot out.png [--moves e2e4,g1f3] [--rank] [--tab 1] [--lesson 3]
    //                                          [--clock 3] [--theme Blue]
    const QStringList args = QApplication::arguments();
    const auto option = [&](const QString& name) {
        const auto i = args.indexOf(name);
        return i >= 0 && i + 1 < args.size() ? args[i + 1] : QString();
    };
    if (const QString shot = option("--screenshot"); !shot.isEmpty()) {
        const QString moves = option("--moves");
        const auto number = [&](const QString& name) { return option(name).isEmpty() ? -1 : option(name).toInt(); };
        window.runScript({.moves = moves.isEmpty() ? QStringList{} : moves.split(QLatin1Char(',')),
                          .tab = number("--tab"),
                          .lesson = number("--lesson"),
                          .rank = args.contains("--rank"),
                          .clock = number("--clock"),
                          .theme = option("--theme"),
                          .screenshot = shot});
    }
    return QApplication::exec();
}
