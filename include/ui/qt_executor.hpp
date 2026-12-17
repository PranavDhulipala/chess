/**
 * @file qt_executor.hpp
 * @brief The app's Executor: runs tasks on the thread of a QObject (the main
 *        window, so the UI thread) through its event loop.
 *
 * post() may be called from any thread (engine threads do). It queues an
 * event for `context`; the event loop of context's thread runs the task.
 * If `context` is destroyed first, Qt drops the queued call: the task never
 * runs on a dead object.
 */
#pragma once

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include "app/executor.hpp"

/** @brief chess::Executor that queues tasks to a QObject's thread. */
class QtExecutor final : public chess::Executor {
public:
    /** @brief Runs tasks on `context`'s thread; `context` is not owned. */
    explicit QtExecutor(QObject* context) : context_(context) {}

    /** @brief Queues `task` to run on the context's thread. Thread-safe. */
    void post(Task task) override {
        QMetaObject::invokeMethod(context_, std::move(task), Qt::QueuedConnection);
    }

    /**
     * @brief Runs `task` on the context's thread after a delay. Thread-safe.
     * @param delay How long to wait, measured from when the context's thread picks the task up.
     * @param task The task; dropped if the context is destroyed first.
     */
    void post_after(std::chrono::milliseconds delay, Task task) override {
        // A timer belongs to the thread that starts it: hop to the context's thread first.
        QPointer<QObject> ctx = context_;
        post([ctx, delay, task = std::move(task)]() mutable {
            if (ctx) QTimer::singleShot(delay, ctx, std::move(task));
        });
    }

private:
    QObject* context_;
};
