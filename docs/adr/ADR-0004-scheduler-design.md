# ADR-0004: Scheduler as a Separate Class

**Status:** Accepted
**Date:** 2026-10
**Revised:** 2026-12

## Context

Metric collectors must be invoked periodically (e.g., CPU every 500 ms, RAM every 1 s). Two options exist:

**Option A - Scheduling built into ThreadPool**
Add `submitPeriodic(interval, callback)` directly to `ThreadPool`.

**Option B - Separate `Scheduler` class**
`Scheduler` owns a timing structure and a dedicated thread. It hands due tasks to an injected executor, usually a `ThreadPool`.

## Decision

**Option B - Separate `Scheduler` class** with the executor and the `TimeSource` injected.

## Rationale

**Single Responsibility:** `ThreadPool` manages worker threads and executes callables. Timing logic is a distinct concern. Mixing them would make `ThreadPool` harder to test and benchmark in isolation.

**Testability:** `Scheduler` can be tested against a real `ThreadPool` independently, and with a fake time source and a fake executor deterministically (see "Injection of time" and "Injection of the executor"). `ThreadPool` benchmarks remain unaffected by scheduling complexity.

**Flexibility:** Callers may use `ThreadPool` without scheduling, or compose a different timing strategy on top of the same pool.

## Design

### Data structures

Two separate data structures serve two separate purposes:

- **`ThreadPool`** holds a FIFO `std::queue<Task>` - tasks waiting for a free worker thread. No timing involved.
- **`Scheduler`** holds a min-heap (`std::priority_queue` with a comparator) of entries keyed on `nextRun` (`std::chrono::steady_clock::time_point`). The heap is ordered by execution time, not by importance - the earliest due task is always at the top. Tasks with the same `nextRun` are dispatched in the order of their `TaskId`, i.e. in the order they were scheduled, so the dispatch order is deterministic.

Each scheduled task has one shared state (`TaskState`, held by `std::shared_ptr`) with the callback, the interval (zero for one-shot tasks), the cancellation state, whether a run is waiting in the executor (`queued`) and whether a run is in progress (`running`). The heap entries and the wrappers handed to the executor (see below) point to this same state. Besides the heap, `Scheduler` keeps a map of all active tasks, indexed by `TaskId`, which is used by `cancel()`, and its entries point to the same state as well.

A single time-ordered structure (e.g. `std::set`) was rejected, because `cancel()` only knows the id and would need a linear search or a second index that must be updated whenever a periodic task is re-inserted. Heap and map keep insertion and removal logarithmic and `cancel()` constant, at the cost that cancelled entries stay in the heap until they reach the top.

When a task becomes due, the scheduler calls `executor(wrapper)`. In this document the wrapper is the small callable around the user's task that clears `queued`, checks cancellation and whether the previous run is still active, and then calls the task and discards its exceptions. It captures only the shared `TaskState`, never the `Scheduler` itself. With a `ThreadPool` as executor, the wrapper is what waits in the pool queue.

```
Scheduler min-heap → (when due) → executor → ThreadPool FIFO → worker
```

### Public API

- `Scheduler` is neither copyable nor movable.
- `Task` is `ThreadPool::Task`, time points and durations are the `TimeSource::TimePoint` and `TimeSource::Duration`, and `TaskId` is `std::uint64_t`. Ids are unique and never reused.
- `Scheduler(Executor executor, TimeSource& timeSource)` dispatches to the executor and takes its time and waiting from the time source. `Executor` is `std::function<void(Task)>`, and an empty one throws `std::invalid_argument`. There is no default for the time source, the caller passes a `SteadyTimeSource` for real time.
- `TaskId scheduleOnce(TimeSource::Duration delay, Task task)` - runs once after `delay`. A zero or negative delay means "due immediately". An empty task throws `std::invalid_argument`.
- `TaskId schedulePeriodic(TimeSource::Duration interval, Task task)` - the first run happens one `interval` after the call. Callers who want an immediate first run also call `scheduleOnce` with a zero delay. A zero or negative interval and an empty task throw `std::invalid_argument`.
- `bool cancel(TaskId id)` - returns `true` if the task was still active, i.e. a one-shot task that was not dispatched yet or a periodic task that was not cancelled yet (a periodic task stays active after each dispatch). Returns `false` for unknown ids, for already cancelled tasks and for one-shot tasks that were already dispatched.

### Injection of time

The scheduler does not read the clock itself. A `TimeSource` provided by the caller supplies the time and the waiting, which keeps the timing logic independent of the real clock.

`TimeSource` is a small virtual interface with `now()`, `wait()` and `waitUntil()`, and `SteadyTimeSource` is the implementation for real time. The waiting is part of the interface because a real wait ends only after real time has passed. An implementation that controls the time, such as a fake, therefore has to do the waiting itself and wake the scheduler thread when its time reaches a deadline. Because every wait goes through it, a fake also sees when the scheduler thread has gone idle, so the scheduler needs no hook for tests. A virtual interface was chosen over a template parameter, because `Scheduler` stays a normal class with its code in the `.cpp` file, and one virtual call per wake-up is irrelevant at the low scheduling rate (see ADR-0002).

The time source is a required constructor parameter without a default, like the pool, and a non-owning reference that must outlive the scheduler. With a default, a test that forgot to pass its fake would silently run on real time and become slow or flaky instead of failing to compile. The cost is one `SteadyTimeSource` next to every scheduler that runs on real time, e.g. a member of `MonitorCore` that is declared before the scheduler.

### Injection of the executor

The scheduler does not depend on `ThreadPool` for dispatching, only on a callable that takes a task and runs it somewhere. A `ThreadPool` is the usual one, and `executorFor(pool)` makes an executor that calls its `submit()`. A test passes an executor that only records the tasks, which makes each dispatch observable and lets the test decide when and whether a task runs. It can also make the dispatch fail, which the real pool cannot do.

`std::function` was chosen over a template parameter for the same reason as for the time source, and over a virtual interface because an executor is a single operation without state of its own. A lambda is enough, whereas the time source has several operations and fakes that the test controls from outside, which justifies an interface there. A call per dispatch costs nothing at this rate. The executor is called on the scheduler thread without the scheduler mutex.

While the scheduler exists, the executor must either call each task, possibly later, or throw. A task that it accepts and then discards would keep its periodic task from ever being dispatched again (see "Busy executor: one waiting run per task"). `ThreadPool` meets this, an executor that drops tasks on overflow does not.

### Scheduler loop

The scheduler thread is a `std::jthread` that waits on a `std::condition_variable_any` using the `std::stop_token` overloads of `wait` and `wait_until` (see ADR-0003). Both calls go through the `TimeSource`, which for real time forwards them to the condition variable.

```mermaid
%%{init: {'flowchart': {'curve': 'stepAfter'}}}%%
flowchart TD
    LH["lock&nbsp;heap\ndrop&nbsp;cancelled&nbsp;entries&nbsp;at&nbsp;the&nbsp;top"]
    HE{"heap empty?"}
    WT["wait(lock, stop_token, heap not empty)"]
    CD{"top.nextRun &lt;= now?"}
    WU["wait_until(lock, stop_token, top.nextRun, earlier entry present)"]
    PT["Pop&nbsp;all&nbsp;due&nbsp;entries\ndiscard&nbsp;cancelled&nbsp;ones\nre#8209;insert&nbsp;periodic&nbsp;ones&nbsp;with&nbsp;the&nbsp;next&nbsp;slot\nerase&nbsp;one#8209;shot&nbsp;ones&nbsp;from&nbsp;the&nbsp;active&nbsp;map"]
    RL["release lock"]
    SR{"stop requested?"}
    DP["Dispatch each task via the executor"]

    LH --> HE
    HE -->|"Yes"| WT
    WT -->|"wakes up"| SR
    HE -->|"No"| CD
    CD -->|"No / Not due"| WU
    WU -->|"wakes up"| SR
    CD -->|"Yes / Due"| PT
    PT -->|"done"| RL
    RL -->|"unlocked"| DP
    DP -->|"all dispatched"| SR
    SR -->|"No"| LH
    SR -->|"Yes"| EX["return"]
```

`steady_clock` is used over `system_clock` to avoid timer jumps from NTP adjustments or manual clock changes. The mutex is released before calling the executor. Otherwise `scheduleOnce()`, `schedulePeriodic()` and `cancel()` from other threads would block on the scheduler mutex while the scheduler thread waits for the pool queue lock, and the two mutexes would be nested. Callbacks run on the threads of the executor and never while the scheduler mutex is held, so a callback may call `scheduleOnce()`, `schedulePeriodic()` and `cancel()`, for example to cancel itself.

### Periodic tasks: drift and catch-up

The next run time is computed from the planned start, not from the actual dispatch time and not from the end of the run: `nextRun += interval`. Dispatch latency therefore does not accumulate as drift. If the new `nextRun` is already in the past (the scheduler thread was delayed or the machine was suspended), the missed slots are not run later. Instead `nextRun` jumps to the first slot after `now`, so the task runs once and then continues in its normal rhythm. A burst of catch-up runs never happens.

### Busy executor: one waiting run per task

The scheduler thread keeps running while all workers are busy, so without a limit it would dispatch a new wrapper for every slot. These would run back to back once a worker is free, and under permanent overload the pool queue would grow without bound. Therefore a periodic task is not dispatched while a run of it is still waiting in the executor. The `queued` flag marks this, the wrapper clears it when it starts and the scheduler thread when the executor throws. Once a worker is free, the task runs once and then continues in its rhythm.

### Slow tasks: skip instead of overlap

If the previous run of a task has not finished when its next tick is due, the tick is skipped. The same callback therefore never runs concurrently with itself, and a slow task cannot flood the pool with its own copies. The skipped tick is not caught up later.

`queued` covers the time from the dispatch until the wrapper starts, `running` the time while the callback executes, so per task there is at most one waiting and one executing run. A tick that is due while a run is executing is still dispatched and skipped by its wrapper. The wrapper has to check `running` in any case, because the scheduler thread may dispatch the next run between the clearing of `queued` and the setting of `running`.

### Cancellation

- `cancel(id)` removes the id from the active map and requests stop on the `std::stop_source` of the shared state. It never waits for anything.
- The wrapper checks `stop_requested()` directly before calling the callback, so a run of a periodic task that was already handed to the executor but has not started yet is not executed either. Since a periodic task has at most one waiting run, at most one such skipped wrapper remains in the pool queue after `cancel()`.
- Once a one-shot task has been dispatched, it is no longer active. `cancel()` then returns `false`, and the run that is already waiting in the pool queue still happens. Making this cancellable too would need a way to remove finished one-shot tasks from the active tasks without the wrapper referring to the scheduler, for example a finished flag in the shared state that the scheduler cleans up lazily.
- A callback that is already running when `cancel()` is called is not interrupted, there is no way to do so. `cancel()` returns before the callback finishes. A caller who needs to know that the callback is done must provide that synchronisation itself, for example with a latch or by owning the captured state through a `shared_ptr`.
- Cancelling a periodic task from inside its own callback is allowed.
- Per-task cancellation uses a `std::stop_source` and not an `atomic<bool>`, because `std::stop_token` is the standard mechanism for cooperative cancellation in C++20. It also leaves room for a later extension that hands the token to the task. The cost is one small allocation per scheduled task, which is negligible at the low scheduling rate (see ADR-0002). This stop source is unrelated to the stop token of the scheduler thread, which only signals the destruction of the whole scheduler.
- The heap entry of a cancelled task stays until it reaches the top, where it is dropped without waking the scheduler for it.

### Exceptions

The wrapper catches all exceptions from the callback and discards them. A periodic task keeps running after an exception. If the executor itself throws (e.g. `std::bad_alloc`), the scheduler thread catches it and drops that tick, since an exception escaping the thread function would call `std::terminate`. It also clears the `queued` flag, so a periodic task loses only that tick and is dispatched again at its next slot. `libs/concurrent` has no logging dependency, so there is no reporting hook. An optional error handler is a possible later extension.

### Shutdown and lifetime

- `Scheduler` holds a non-owning reference to the `TimeSource`, and the executor it was given may refer to a `ThreadPool` in the same way. Both must outlive `Scheduler`, otherwise the behaviour is undefined. In `MonitorCore` this is enforced by declaration order.
- The destructor requests stop and joins the scheduler thread before any other member is destroyed. Entries that are still in the heap are discarded and never run.
- Stop is checked before every call of the executor, so the scheduler never dispatches once its destruction has begun. This also keeps the rule of `ThreadPool::submit()` ("must not be called once destruction has begun") intact.
- Tasks that were already handed to the executor keep running after `~Scheduler`. This is safe because the wrapper holds only the shared `TaskState`. With a `ThreadPool` as executor, the pool drains its queue on destruction (see below), so those tasks complete before the pool is gone. A callback that captures the scheduler itself, for example to call `cancel()`, therefore must not run after the scheduler is destroyed. The wrapper cannot protect against this, and the caller has to make sure that such a callback is finished or cancelled before the scheduler goes away.

## ThreadPool shutdown semantics

The `ThreadPool` executes all queued tasks on destruction instead of discarding them. A future returned by `submit()` is therefore always fulfilled and never fails with `broken_promise`. The consequence is that destruction waits for the longest queued task. This is acceptable because collector tasks are short (see ADR-0002). The `std::stop_token` only wakes the idle workers, it is the shutdown signal and not a cancellation mechanism for tasks.

## Consequences

- Dispatch latency depends on the load of the shared pool. The timing is "at the earliest at the planned time", with jitter if all workers are busy.
- Slow periodic tasks lose ticks instead of overlapping. Callers do not need to make callbacks reentrant.
- A busy pool holds at most one waiting run per periodic task, so overload does not grow the pool queue and does not cause a burst afterwards. The price is the executor contract that accepted tasks are eventually called.
- Individual tasks cannot be interrupted once running. Cooperative cancellation would need a task signature with a `std::stop_token` parameter, which is a possible later extension together with a discarding shutdown mode for the pool.
- Time and executor are injectable. Tests with a fake time source and a fake executor are deterministic, integration tests use the real clock and the real pool with short intervals, latches and futures instead of sleeps.
- The waiting of the scheduler thread runs through the `TimeSource`, so the real `SteadyTimeSource` is only covered by the integration tests.
