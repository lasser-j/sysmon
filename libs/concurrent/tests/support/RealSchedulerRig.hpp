#pragma once

#include "concurrent/ExecutorFor.hpp"
#include "concurrent/Scheduler.hpp"
#include "concurrent/SteadyTimeSource.hpp"
#include "concurrent/ThreadPool.hpp"

#include <cstddef>
#include <functional>
#include <utility>

namespace concurrent::test {

/// Executor for the integration tests: submits every task to `pool` like executorFor() and then calls `onDispatch` on the scheduler thread, so a test can wait for dispatches that have not run yet.
/// The pool and what `onDispatch` refers to must outlive the scheduler.
[[nodiscard]] inline Scheduler::Executor notifyingExecutorFor(ThreadPool& pool, std::function<void()> onDispatch) {
    return [submit = executorFor(pool), onDispatch = std::move(onDispatch)](Scheduler::Task task) {
        submit(std::move(task));
        onDispatch();
    };
}

/// A scheduler on the real clock and a real ThreadPool, for the integration tests.
/// The members are declared so that the scheduler is destroyed first, then the pool drains its queue, and only then the time source goes away.
/// The pool stays accessible for tests that block its worker or look at its queue.
/// Data that the callbacks touch must be declared before the rig, so that it outlives the pool.
class RealSchedulerRig {
public:
    explicit RealSchedulerRig(const std::size_t workers) : RealSchedulerRig(workers, [] {}) {}

    /// Like the constructor above, but calls `onDispatch` after each dispatch, see notifyingExecutorFor(). What `onDispatch` refers to must be declared before the rig.
    RealSchedulerRig(const std::size_t workers, std::function<void()> onDispatch) : m_pool(workers), m_scheduler(notifyingExecutorFor(m_pool, std::move(onDispatch)), m_time) {}

    [[nodiscard]] Scheduler& scheduler() { return m_scheduler; }
    [[nodiscard]] ThreadPool& pool() { return m_pool; }

private:
    SteadyTimeSource m_time;
    ThreadPool m_pool;
    Scheduler m_scheduler;
};

} // namespace concurrent::test
