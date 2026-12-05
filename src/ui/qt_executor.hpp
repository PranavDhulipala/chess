#pragma once
// The app's Executor: runs tasks on the thread of a QObject (the main window,
// so the UI thread) through its event loop.
//
// post() may be called from any thread (engine threads do). It queues an
// event for `context`; the event loop of context's thread runs the task.
// If `context` is destroyed first, Qt drops the queued call: the task never
// runs on a dead object.

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include "app/executor.hpp"

class QtExecutor final : public chess::Executor {
public:
    explicit QtExecutor(QObject* context) : context_(context) {}

    void post(Task task) override {
        // BEGIN SOLUTION(track7): Queue the task to the context object's thread (Qt::QueuedConnection), never run it here.
        QMetaObject::invokeMethod(context_, std::move(task), Qt::QueuedConnection);
        // STUB task();  // wrong on purpose: runs on the caller's (engine) thread
        // END SOLUTION
    }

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
