/**
 * @file ui_tests.cpp
 * @brief The move list model, the executor that carries engine results to
 *        the UI thread, and the board's promotion menu.
 *
 * Runs on the offscreen platform: no display needed.
 */

#include <QAbstractItemModelTester>
#include <QApplication>
#include <QElapsedTimer>
#include <QMenu>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <gtest/gtest.h>

#include <atomic>
#include <thread>

#include "ui/board_widget.hpp"
#include "ui/move_list_model.hpp"
#include "ui/qt_executor.hpp"

using namespace chess;

namespace {

std::vector<PlyNote> notes(std::initializer_list<const char*> sans) {
    std::vector<PlyNote> v;
    for (const char* s : sans) v.push_back({s, std::nullopt, {}});
    return v;
}

// Processes events until `done` or the timeout.
bool waitFor(const std::function<bool()>& done, int ms = 2000) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

}  // namespace

TEST(MoveListModel, RowsFollowTheGame) {
    MoveListModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
    QSignalSpy resets(&model, &QAbstractItemModel::modelReset);

    model.setNotes(notes({"e4"}));
    model.setNotes(notes({"e4", "e5"}));
    EXPECT_EQ(model.rowCount(), 2);
    EXPECT_EQ(inserted.count(), 2);
    EXPECT_EQ(model.index(0).data().toString(), QStringLiteral("1. e4"));
    EXPECT_EQ(model.index(1).data().toString(), QStringLiteral("1… e5"));

    model.setNotes(notes({"e4"}));  // take back
    EXPECT_EQ(model.rowCount(), 1);
    EXPECT_EQ(removed.count(), 1);
    EXPECT_EQ(resets.count(), 0) << "incremental updates, not resets: views keep their scroll position";
}

TEST(MoveListModel, GradesAndHighlight) {
    MoveListModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
    auto n = notes({"e4", "e5", "Qh5"});
    model.setNotes(n);
    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
    n[2].feedback = Feedback{Grade::Mistake, {}};
    n[2].best_san = "Nf3";
    model.setNotes(n);
    ASSERT_EQ(changed.count(), 1);
    EXPECT_EQ(changed[0][0].value<QModelIndex>().row(), 2);
    EXPECT_TRUE(model.index(2).data().toString().endsWith("?"));
    EXPECT_TRUE(model.index(2).data(Qt::ToolTipRole).toString().contains("Nf3"));
    model.setShowGrades(false);
    EXPECT_EQ(model.index(2).data().toString(), QStringLiteral("2. Qh5"));
    model.setCurrentPly(1);
    EXPECT_TRUE(model.index(1).data(Qt::BackgroundRole).isValid());
    EXPECT_FALSE(model.index(0).data(Qt::BackgroundRole).isValid());
}

TEST(MoveListModel, GameStartingWithBlack) {
    MoveListModel model;
    model.setStart(12, true);
    model.setNotes(notes({"Nc6", "Bb5"}));
    EXPECT_EQ(model.index(0).data().toString(), QStringLiteral("12… Nc6"));
    EXPECT_EQ(model.index(1).data().toString(), QStringLiteral("13. Bb5"));
}

TEST(QtExecutor, TasksPostedFromAnotherThreadRunOnTheOwnerThread) {
    QObject owner;
    QtExecutor executor(&owner);
    std::atomic<QThread*> ran_on{nullptr};
    std::thread engine([&] { executor.post([&] { ran_on = QThread::currentThread(); }); });
    engine.join();
    EXPECT_EQ(ran_on.load(), nullptr) << "posting must not run the task on the posting thread";
    ASSERT_TRUE(waitFor([&] { return ran_on.load() != nullptr; }));
    EXPECT_EQ(ran_on.load(), owner.thread());
}

TEST(QtExecutor, DelayedTask) {
    QObject owner;
    QtExecutor executor(&owner);
    bool ran = false;
    std::thread engine([&] { executor.post_after(std::chrono::milliseconds(50), [&] { ran = true; }); });
    engine.join();
    EXPECT_TRUE(waitFor([&] { return ran; }));
}

TEST(QtExecutor, TaskForADeadContextIsDropped) {
    bool ran = false;
    {
        QObject owner;
        QtExecutor executor(&owner);
        executor.post([&] { ran = true; });
    }  // owner destroyed with the task still queued
    QCoreApplication::processEvents();
    EXPECT_FALSE(ran);
}

TEST(BoardWidget, PromotionMenuDoesNotBlock) {
    BoardWidget board;
    board.resize(400, 400);  // 50-pixel squares, White at the bottom
    board.show();
    board.setPosition(*Position::from_fen("7k/P7/8/8/8/8/8/K7 w - - 0 1"));
    board.setMovableColor(Color::White);
    std::vector<Move> chosen;
    QObject::connect(&board, &BoardWidget::moveChosen, [&](Move m) { chosen.push_back(m); });

    QTest::mouseClick(&board, Qt::LeftButton, {}, QPoint(25, 75));  // a7
    QTest::mouseClick(&board, Qt::LeftButton, {}, QPoint(25, 25));  // a8
    // The click returned with the menu still open (the browser build can't
    // block in a nested event loop): nothing is chosen yet.
    EXPECT_TRUE(chosen.empty());
    auto* menu = board.findChild<QMenu*>();
    ASSERT_NE(menu, nullptr);
    ASSERT_TRUE(menu->isVisible());
    ASSERT_EQ(menu->actions().size(), 4);

    menu->actions()[3]->trigger();  // Knight
    ASSERT_EQ(chosen.size(), 1u);
    EXPECT_EQ(chosen[0].promotion, PieceType::Knight);
}

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
