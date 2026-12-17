/**
 * @file main_web.cpp
 * @brief The browser build's entry point: the main window with our own engine.
 *
 * The desktop main (main.cpp) looks for Stockfish and starts it as a child
 * process; a browser can't, so here our engine is the opponent, the coach
 * and the analyst. No command-line flags: a web page has none; the page's
 * address stands in for the online ones (#join=, ?broker=, ?test=1). A game
 * this page hosted reopens after a reload.
 */

#include <QApplication>
#include <QFont>
#include <QUrl>
#include <QUrlQuery>

#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <memory>
#include <string>

#include "app/new_game.hpp"
#include "online/invite.hpp"
#include "search/own_engine.hpp"
#include "ui/main_window.hpp"

namespace {

MainWindow* the_window = nullptr;
bool test_hooks = false;  // ?test=1: the end-to-end test drives the page

// The test hooks, called from JavaScript on the GUI thread (Module.chessTest*).
std::string testState() { return test_hooks && the_window ? the_window->onlineStateJson() : "{}"; }
void testDrop() {
    if (test_hooks && the_window) the_window->dropOnlineForTest();
}
bool testPlay(std::string uci) { return test_hooks && the_window && the_window->playUci(uci); }
// Hosts a game with this time control ("3+2", "-" for none) as White; returns the invite link.
std::string testHost(std::string tc) {
    if (!test_hooks || !the_window) return {};
    chess::online::GameSetup setup;
    if (tc != "-") setup.time_control = chess::parse_time_control(tc).value_or(chess::TimeControl{});
    return the_window->hostOnline(setup).toStdString();
}

// Our engine as coach or analyst: full strength, PeSTO, as on the desktop
// without Stockfish. Two threads: the browser gives each its own worker.
std::unique_ptr<chess::IEngine> ownStandIn() {
    chess::search::Options options;
    options.threads = 2;
    return std::make_unique<chess::OwnEngine>(options);
}

}  // namespace

EMSCRIPTEN_BINDINGS(chess_test_hooks) {
    emscripten::function("chessTestState", &testState);
    emscripten::function("chessTestDrop", &testDrop);
    emscripten::function("chessTestPlay", &testPlay);
    emscripten::function("chessTestHost", &testHost);
}

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("Chess");
    // The browser's default font is larger than the desktop's: the window
    // would not fit a laptop screen's page.
    QFont font = QApplication::font();
    font.setPointSize(9);
    QApplication::setFont(font);

    Engines engines;
    engines.coach = ownStandIn();
    engines.analyst = ownStandIn();
    engines.coach_name = "Chess engine";

    // On WebAssembly exec() hands control to the browser without unwinding
    // main(), so the window on the stack lives on, as on the desktop.
    MainWindow window(std::move(engines));
    the_window = &window;
    window.showFullScreen();  // fill the page, below its one-line header

    // Online: invite links point back at this page; ?broker= picks another
    // broker; a #join= fragment (the secret never reaches a server) joins.
    const emscripten::val location = emscripten::val::global("location");
    const QUrl page(QString::fromStdString(location["href"].as<std::string>()));
    const QUrlQuery query(page);
    test_hooks = query.queryItemValue("test") == "1";
    window.setOnlineEndpoints(QUrl(query.queryItemValue("broker", QUrl::FullyDecoded)),
                              page.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment).toString());
    if (const auto invite = chess::online::parse_invite(page.fragment().toStdString())) window.joinOnline(*invite);
    else window.resumeOnline();  // a game this page hosted before a reload
    return QApplication::exec();
}
