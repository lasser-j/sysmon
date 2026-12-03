#pragma once

#include "concurrent/ThreadPool.hpp"
#include "concurrent/TimeSource.hpp"

#include <atomic>
#include <chrono>
#include <compare>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <vector>

namespace concurrent {

/// Identifies a scheduled task. Ids are assigned in increasing order and never reused.
using TaskId = std::uint64_t;

/// Dispatches one-shot and periodic tasks at their due time to an injected executor, which is usually a ThreadPool.
/// A single scheduler thread waits on a min-heap ordered by the next run time and hands due tasks to the executor.
/// Time comes from outside: a TimeSource provides the current time and the waiting. SteadyTimeSource is the real one, a test can pass a fake.
/// See docs/adr/ADR-0004 for the design rationale.
class Scheduler {
public:
    using Task = ThreadPool::Task;

    /// Receives each due task from the scheduler thread and has to run it, usually on another thread. It is called without the scheduler mutex held.
    /// It runs on the scheduler thread, so a call that blocks delays all later dispatches.
    /// While the scheduler exists, it must either call each task, possibly later, or throw, in which case the tick is dropped. A periodic task is dispatched again only after its previously dispatched wrapper has been called, so a discarded wrapper would stop all further runs of the periodic task.
    using Executor = std::function<void(Task)>;

    /// Dispatches to `executor` and uses `timeSource` for time and waiting. Pass a SteadyTimeSource for real time.
    /// Throws std::invalid_argument if `executor` is empty. Everything the executor refers to, for example a ThreadPool, must outlive the scheduler, and so must the time source, which is not owned.
    explicit Scheduler(Executor executor, TimeSource& timeSource);

    /// Requests stop and joins the scheduler thread. Tasks still waiting in the heap are discarded, tasks already handed to the executor are not affected.
    /// A callback that captures the scheduler, for example to call cancel(), must not run after the scheduler is destroyed, because tasks that were already dispatched keep running.
    ~Scheduler();

    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;
    Scheduler(Scheduler&&) = delete;
    Scheduler& operator=(Scheduler&&) = delete;

    /// Runs `task` once after `delay`, dispatched through the executor. A zero or negative delay means due immediately.
    /// Throws std::invalid_argument if `task` is empty.
    /// Exceptions thrown by the task are discarded.
    /// Thread-safe. Must not be called once destruction has begun.
    TaskId scheduleOnce(TimeSource::Duration delay, Task task);

    /// Runs `task` every `interval`, dispatched through the executor, the first run is one interval after the call.
    /// The next run is computed from the planned start, so dispatch latency does not accumulate as drift. Slots that were missed, e.g. after a suspend, are skipped.
    /// While a run is still waiting in the executor, further ticks are not dispatched. A busy executor therefore holds at most one waiting run of the task, and once it is free the task runs once and then continues in its rhythm, without a burst of the missed ticks.
    /// If the previous run is still active when a tick is due, the tick is skipped, so a task never overlaps with itself.
    /// Throws std::invalid_argument if `interval` is not positive or `task` is empty.
    /// Exceptions thrown by the task are discarded and do not stop the periodic task.
    /// Thread-safe. Must not be called once destruction has begun.
    TaskId schedulePeriodic(TimeSource::Duration interval, Task task);

    /// Prevents further runs of the task and returns true if it was still active.
    /// A task is active if it is a one-shot task that was not dispatched yet or a periodic task that was not cancelled yet. A periodic task stays active after each dispatch.
    /// Returns false for unknown ids, for tasks that were already cancelled and for one-shot tasks that were already dispatched.
    /// A run that has already started is not interrupted. A run of a periodic task that was already handed to the executor but has not started yet is skipped, whereas a dispatched one-shot task can no longer be cancelled.
    /// Never waits for a running task, so it may be called from inside a task callback.
    /// Thread-safe.
    bool cancel(TaskId id);

private:
    /// State shared between the heap, the active map and the wrappers (the callables the scheduler hands to the executor, see ADR-0004).
    /// The wrappers hold only this state and never the scheduler, so they stay valid after the scheduler is destroyed.
    struct TaskState {
        TaskState(const TaskId taskId, Task callback, const TimeSource::Duration repeatInterval)
            : id(taskId), task(std::move(callback)), interval(repeatInterval) {}

        const TaskId id;
        const Task task;
        /// Zero for one-shot tasks.
        const TimeSource::Duration interval;
        /// Per-task cancellation, separate from the stop token of the scheduler thread. cancel() requests stop, the scheduler and the wrapper check it before they act on the task.
        std::stop_source stopSource;
        /// Set by the scheduler thread when it hands a wrapper to the executor and cleared when the wrapper starts, also if it then skips the run, or when the executor throws. While it is set, the scheduler thread does not dispatch the task again.
        std::atomic<bool> queued{false};
        /// Set while the callback is executing. A wrapper that starts while it is set skips its run.
        std::atomic<bool> running{false};

        /// Body of the wrapper that the executor runs: clears `queued`, skips the run if the task was cancelled or the previous run is still active, otherwise calls the task and discards its exceptions.
        /// It is a member of the state and not of the scheduler, so it cannot touch the scheduler, which may already be destroyed when the wrapper runs.
        void run();
    };

    struct Entry {
        TimeSource::TimePoint nextRun;
        std::shared_ptr<TaskState> state;

        /// Orders entries by run time. Entries with the same time are ordered by id, i.e. in the order they were scheduled, so the dispatch order is deterministic.
        /// The id is compared explicitly because comparing the shared_ptr would compare addresses.
        auto operator<=>(const Entry& other) const {
            if (const auto byTime = nextRun <=> other.nextRun; byTime != 0) {
                return byTime;
            }
            return state->id <=> other.state->id;
        }
    };

    TaskId add(TimeSource::Duration firstDelay, TimeSource::Duration interval, Task task);
    void schedulerLoop(std::stop_token stopToken);
    /// Pops cancelled entries from the top of the heap. The caller must hold m_mutex.
    void dropCancelledTop();
    /// Moves the states of all entries due at `now` to `due`, re-inserts periodic ones with their next slot and erases one-shot ones from m_active. The caller must hold m_mutex.
    void collectDue(TimeSource::TimePoint now, std::vector<std::shared_ptr<TaskState>>& due);

    Executor m_executor;
    TimeSource& m_timeSource;

    // Declaration order matters: m_thread must be last so that it is destroyed (and joined) before the mutex, condition variable, heap and map.
    std::mutex m_mutex;
    std::condition_variable_any m_cv;
    // std::greater turns the max-heap of the priority_queue into a min-heap, so the earliest entry is on top.
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> m_heap;
    std::unordered_map<TaskId, std::shared_ptr<TaskState>> m_active;
    TaskId m_nextId{1};
    std::jthread m_thread;
};

} // namespace concurrent
