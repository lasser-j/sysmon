#pragma once

#include "concurrent/Scheduler.hpp"

#include <cstddef>
#include <mutex>
#include <utility>
#include <vector>

namespace concurrent::test {

/// An executor for the Scheduler that does not run the tasks it receives. It keeps them until the test calls runAll(), which runs them on the calling thread.
/// The test therefore sees exactly what the scheduler has dispatched, and the tasks run when and where the test decides.
class FakeExecutor {
public:
    /// The executor to pass to the Scheduler. It refers to this object, which must outlive the scheduler.
    [[nodiscard]] Scheduler::Executor executor() {
        return [this](Scheduler::Task task) {
            std::lock_guard lock(m_mutex);
            m_pending.push_back(std::move(task));
        };
    }

    /// Number of tasks received and not run yet.
    [[nodiscard]] std::size_t pending() const {
        std::lock_guard lock(m_mutex);
        return m_pending.size();
    }

    /// Runs the tasks in the order they were received. The mutex is not held while they run, so a task may cause the scheduler to dispatch again.
    void runAll() {
        std::vector<Scheduler::Task> tasks;
        {
            std::lock_guard lock(m_mutex);
            tasks.swap(m_pending);
        }
        for (const auto& task : tasks) {
            task();
        }
    }

private:
    mutable std::mutex m_mutex;
    std::vector<Scheduler::Task> m_pending;
};

} // namespace concurrent::test
