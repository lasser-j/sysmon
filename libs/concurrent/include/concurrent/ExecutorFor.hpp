#pragma once

#include "concurrent/Scheduler.hpp"
#include "concurrent/ThreadPool.hpp"

#include <utility>

namespace concurrent {

/// Executor for the Scheduler that submits every task to `pool`, the usual way to connect the two. The pool must outlive the scheduler.
/// The future of the submission is discarded, because the scheduler has no use for it and the wrapper already handles exceptions of the task.
[[nodiscard]] inline Scheduler::Executor executorFor(ThreadPool& pool) {
    return [&pool](Scheduler::Task task) { (void)pool.submit(std::move(task)); };
}

} // namespace concurrent
