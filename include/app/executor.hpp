/**
 * @file executor.hpp
 * @brief The one door between threads in the app layer.
 *
 * Controllers live on one thread (the UI thread in the app, the test's
 * thread in tests) and are not thread-safe. Engines call back on their own
 * threads. Those callbacks must not touch a controller; they hand a task to
 * the controller's Executor, which runs it later *on the controller's
 * thread*. In the app the Executor is a thin wrapper over a queued Qt call
 * (include/ui/qt_executor.hpp); in tests it is a plain queue the test drains by
 * hand, so the order of events is under the test's control.
 */
#pragma once

#include <chrono>
#include <functional>

namespace chess {

/** @brief Runs tasks on the thread that owns a controller. */
class Executor {
public:
    using Task = std::function<void()>;
    virtual ~Executor() = default;
    /**
     * @brief Runs a task soon on the owner thread.
     * @param task The task.
     * @note Safe to call from any thread.
     */
    virtual void post(Task task) = 0;
    /**
     * @brief Runs a task on the owner thread after a delay.
     * @param delay How long to wait first.
     * @param task The task.
     * @note Safe to call from any thread.
     */
    virtual void post_after(std::chrono::milliseconds delay, Task task) = 0;
};

}  // namespace chess
