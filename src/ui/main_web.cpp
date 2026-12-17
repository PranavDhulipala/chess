/**
 * @file main_web.cpp
 * @brief The browser build's entry point: the main window with our own engine.
 *
 * The desktop main (main.cpp) looks for Stockfish and starts it as a child
 * process; a browser can't, so here our engine is the opponent, the coach
 * and the analyst. No command-line flags: a web page has none.
 */

#include <QApplication>
#include <QFont>

#include <memory>

#include "search/own_engine.hpp"
#include "ui/main_window.hpp"

namespace {

// Our engine as coach or analyst: full strength, PeSTO, as on the desktop
// without Stockfish. Two threads: the browser gives each its own worker.
std::unique_ptr<chess::IEngine> ownStandIn() {
    chess::search::Options options;
    options.threads = 2;
    return std::make_unique<chess::OwnEngine>(options);
}

}  // namespace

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
    window.showFullScreen();  // fill the page, below its one-line header
    return QApplication::exec();
}
