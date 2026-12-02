#pragma once

#include "concurrent/ExecutorFor.hpp"
#include "concurrent/Scheduler.hpp"
#include "concurrent/SteadyTimeSource.hpp"
#include "concurrent/ThreadPool.hpp"

#include <cstddef>

namespace concurrent::test {

/// A scheduler on the real clock and a real ThreadPool, for the integration tests.
/// The members are declared so that the scheduler is destroyed first, then the pool drains its queue, and only then the time source goes away.
/// The pool stays accessible for tests that block its worker or look at its queue.
/// Data that the callbacks touch must be declared before the rig, so that it outlives the pool.
class RealSchedulerRig {
public:
    explicit RealSchedulerRig(const std::size_t workers) : m_pool(workers), m_scheduler(executorFor(m_pool), m_time) {}

    [[nodiscard]] Scheduler& scheduler() { return m_scheduler; }
    [[nodiscard]] ThreadPool& pool() { return m_pool; }

private:
    SteadyTimeSource m_time;
    ThreadPool m_pool;
    Scheduler m_scheduler;
};

} // namespace concurrent::test
