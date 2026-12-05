#pragma once
// The one door between threads in the app layer.
//
// Controllers live on one thread (the UI thread in the app, the test's
// thread in tests) and are not thread-safe. Engines call back on their own
// threads. Those callbacks must not touch a controller; they hand a task to
// the controller's Executor, which runs it later *on the controller's
// thread*. In the app the Executor is a thin wrapper over a queued Qt call
// (src/ui/qt_executor.hpp); in tests it is a plain queue the test drains by
// hand, so the order of events is under the test's control.

#include <chrono>
#include <functional>

namespace chess {

class Executor {
public:
    using Task = std::function<void()>;
    virtual ~Executor() = default;
    // Runs `task` soon on the owner thread. Safe to call from any thread.
    virtual void post(Task task) = 0;
    // Runs `task` on the owner thread after `delay`. Safe to call from any thread.
    virtual void post_after(std::chrono::milliseconds delay, Task task) = 0;
};

}  // namespace chess
