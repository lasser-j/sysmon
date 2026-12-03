#include "concurrent/Scheduler.hpp"

#include "support/Gate.hpp"
#include "support/RealSchedulerRig.hpp"
#include "support/RunCounter.hpp"
#include "support/WorkerBlocker.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
#include <memory>
#include <thread>
#include <vector>

using concurrent::Scheduler;
using concurrent::TaskId;
using concurrent::test::Gate;
using concurrent::test::RealSchedulerRig;
using concurrent::test::RunCounter;
using concurrent::test::WorkerBlocker;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// Conventions of this file
//
// Scope: These are integration tests, the scheduler runs on the real steady_clock and dispatches to a real ThreadPool (see RealSchedulerRig).
// They cover what the unit tests with fake time and executor in SchedulerUnitTest.cpp cannot: the real clock and its timed wait, real worker threads, and the synchronization between the scheduler thread, the workers and the caller.
// The logic of the scheduler (ordering, catch-up, cancel semantics, exceptions) is tested there.
//
// Time: Time is only ever checked against lower bounds ("not before the delay"), never against upper bounds, so a slow CI machine can delay a test but not fail it.
//
// Waiting: Tests wait on latches, futures and gates, never on sleeps. A hang caused by a scheduler bug is caught by the ctest timeout.
//
// Shared variables: Callbacks run only on the pool workers. Variables that several workers write, or that the test reads while a callback may still be running, are atomic. With a single worker, a variable has one writer and is read only after a future, promise or gate, so it is a plain variable and TSan checks the ordering.
//
// Lifetime: Declare everything the callbacks touch first, then the rig. The scheduler is destroyed first, then the pool drains its queue, and only then the data goes away.

namespace {

constexpr std::size_t kSingleWorker = 1;     // the pool queue is FIFO, so a marker task runs after everything dispatched before it
constexpr std::size_t kBusyPoolWorkers = 4;  // enough parallelism for the overlap and stress tests
constexpr auto kShortInterval = 2ms;
constexpr auto kNever = 1h;  // a task with this delay never fires within a test, it is ended by cancel() or by destroying the scheduler

/// Returns a future that becomes ready when a one-shot marker task has run, `delay` after the call.
/// On a single-worker pool this also means that everything dispatched earlier has run.
std::future<void> markerAfter(Scheduler& scheduler, const Clock::duration delay) {
    auto promise = std::make_shared<std::promise<void>>();  // shared, because Task is a std::function and needs a copyable target
    auto future = promise->get_future();
    scheduler.scheduleOnce(delay, [promise] { promise->set_value(); });
    return future;
}

/// Raises `target` to `value` if `value` is larger.
/// A plain load, compare and store could lose a larger value written by another thread in between, and std::atomic has no fetch_max before C++26.
/// compare_exchange_weak writes only if `target` still equals `current`, otherwise it reloads `current` and the loop checks again.
void updateMax(std::atomic<int>& target, const int value) {
    int current = target.load();
    while (current < value && !target.compare_exchange_weak(current, value)) {
    }
}

} // namespace

TEST(SchedulerIntegrationTest, OneShotRunsOnAWorkerExactlyOnceAndNotBeforeTheDelay) {
    constexpr auto kDelay = 20ms;
    int runs{0};
    std::promise<Clock::time_point> ranAt;
    RealSchedulerRig rig(kSingleWorker);

    const auto start = Clock::now();
    rig.scheduler().scheduleOnce(kDelay, [&] {
        ++runs;
        ranAt.set_value(Clock::now());
    });

    EXPECT_GE(ranAt.get_future().get(), start + kDelay);
    // A second run of the task would have been dispatched before the marker, which is due later and runs on the same FIFO worker.
    markerAfter(rig.scheduler(), kDelay).get();
    EXPECT_EQ(runs, 1);
}

TEST(SchedulerIntegrationTest, PeriodicTaskRunsRepeatedlyNotBeforeItsSlots) {
    constexpr std::size_t kRuns = 3;
    constexpr auto kInterval = 5ms;
    std::array<Clock::time_point, kRuns> ranAt{};
    std::size_t runs{0};
    RunCounter reached(kRuns);
    RealSchedulerRig rig(kSingleWorker);

    const auto start = Clock::now();
    const TaskId id = rig.scheduler().schedulePeriodic(kInterval, [&] {
        const std::size_t index = runs++;
        // The task keeps running until cancel(), so later runs must not write beyond the array.
        if (index < kRuns) {
            // The time is stored before the hit, so the test sees all entries once the counter has reached its target.
            ranAt[index] = Clock::now();
            reached.hit();
        }
    });
    reached.waitUntilReached();
    EXPECT_TRUE(rig.scheduler().cancel(id));

    // The run number n is planned for start + n * interval. Slots can only be skipped, never run early.
    EXPECT_GE(ranAt[0], start + kInterval);
    EXPECT_GE(ranAt[1], start + 2 * kInterval);
    EXPECT_GE(ranAt[2], start + 3 * kInterval);
}

TEST(SchedulerIntegrationTest, EarlierTaskInsertedLaterWakesTheSchedulerThreadFromItsTimedWait) {
    bool laterTaskRan{false};
    std::promise<bool> earlierTaskSawLaterTask;
    RealSchedulerRig rig(kSingleWorker);

    // The scheduler thread sleeps until the far deadline. The new task has to wake it, otherwise this test hangs until the ctest timeout.
    const TaskId later = rig.scheduler().scheduleOnce(kNever, [&] { laterTaskRan = true; });
    rig.scheduler().scheduleOnce(0ms, [&] { earlierTaskSawLaterTask.set_value(laterTaskRan); });

    EXPECT_FALSE(earlierTaskSawLaterTask.get_future().get());
    EXPECT_TRUE(rig.scheduler().cancel(later));
}

TEST(SchedulerIntegrationTest, SlowPeriodicTaskNeverOverlapsWithItselfOnParallelWorkers) {
    constexpr std::size_t kTicksWhileBlocked = 10;
    constexpr std::size_t kRunsAfterRelease = 3;
    std::atomic<int> current{0};
    std::atomic<int> maxConcurrent{0};
    std::atomic<std::size_t> runs{0};
    Gate firstRunStarted;
    Gate releaseFirstRun;
    RunCounter laterRuns(kRunsAfterRelease);
    RunCounter clockTicks(kTicksWhileBlocked);
    RealSchedulerRig rig(kBusyPoolWorkers);

    // The slow task is due every interval, but its first run blocks. Without the skip, the other workers would start further runs in parallel.
    const TaskId slow = rig.scheduler().schedulePeriodic(kShortInterval, [&] {
        updateMax(maxConcurrent, ++current);
        if (runs++ == 0) {
            firstRunStarted.open();
            releaseFirstRun.wait();
        } else {
            laterRuns.hit();
        }
        --current;
    });
    // Same interval, so the slow task has been due at least this often when this counter is reached.
    const TaskId clock = rig.scheduler().schedulePeriodic(kShortInterval, [&] { clockTicks.hit(); });
    firstRunStarted.wait();
    clockTicks.waitUntilReached();
    releaseFirstRun.open();
    laterRuns.waitUntilReached();

    EXPECT_TRUE(rig.scheduler().cancel(slow));
    EXPECT_TRUE(rig.scheduler().cancel(clock));
    EXPECT_EQ(maxConcurrent, 1);
}

TEST(SchedulerIntegrationTest, PeriodicTaskRunsOnceAfterTheBlockedPoolIsFreeAgain) {
    constexpr std::size_t kMissedSlots = 5;
    constexpr std::size_t kDispatchesWhileBlocked = 2;  // the first run of the periodic task and the marker
    constexpr std::size_t kRunsAfterRelease = 2;  // the waiting run and at least one run in the normal rhythm
    std::size_t runs{0};
    std::promise<std::size_t> runsBeforeMarker;
    RunCounter dispatches(kDispatchesWhileBlocked);
    RunCounter runsAfterRelease(kRunsAfterRelease);
    RealSchedulerRig rig(kSingleWorker, [&] { dispatches.hit(); });
    WorkerBlocker blocker(rig.pool());

    const TaskId id = rig.scheduler().schedulePeriodic(kShortInterval, [&] {
        ++runs;
        runsAfterRelease.hit();
    });
    // The marker is a one-shot task that is due after the slots the periodic task misses while the worker is blocked, and records how often the periodic task has run before it. Its id is larger, so on an equal due time it is dispatched after the periodic task, and the FIFO queue runs it after every run dispatched before it.
    rig.scheduler().scheduleOnce(kMissedSlots * kShortInterval, [&] { runsBeforeMarker.set_value(runs); });

    // Scheduling does not dispatch, the scheduler thread dispatches a task once it is due.
    // The periodic task is dispatched at its first slot. Nothing runs while the worker is blocked, so that run keeps waiting in the queue and the periodic task is not dispatched again.
    // The second dispatch is therefore the one-shot marker task, at the last missed slot.
    // When this returns, all missed slots have passed and the queue is the first run of the periodic task followed by the marker.
    dispatches.waitUntilReached();
    blocker.release();

    EXPECT_EQ(runsBeforeMarker.get_future().get(), 1u) << "the missed slots must not run back to back once the worker is free";
    runsAfterRelease.waitUntilReached();
    EXPECT_TRUE(rig.scheduler().cancel(id));
}

TEST(SchedulerIntegrationTest, CancelDoesNotWaitForOrInterruptARunningCallback) {
    std::atomic<int> runs{0};
    std::atomic<bool> finished{false};
    Gate started;
    Gate release;
    Gate done;
    RealSchedulerRig rig(2);

    const TaskId id = rig.scheduler().schedulePeriodic(kShortInterval, [&] {
        if (runs++ == 0) {
            started.open();
            release.wait();
            finished = true;
            done.open();
        }
    });
    started.wait();

    // If cancel() waited for the callback, this call would never return, because the callback waits for the release below.
    EXPECT_TRUE(rig.scheduler().cancel(id));
    EXPECT_FALSE(finished);
    release.open();

    done.wait();
    EXPECT_TRUE(finished);
    EXPECT_EQ(runs, 1) << "the runs that were still queued behind the callback must be skipped";
}

TEST(SchedulerIntegrationTest, CallbackMayScheduleAndCancelOtherTasks) {
    std::promise<bool> cancelledOther;
    std::promise<TaskId> innerPeriodicId;
    RunCounter innerOnceRuns(1);
    RunCounter innerPeriodicRuns(2);
    RealSchedulerRig rig(kSingleWorker);
    Scheduler& scheduler = rig.scheduler();
    const TaskId never = scheduler.scheduleOnce(kNever, [] {});

    scheduler.scheduleOnce(0ms, [&] {
        cancelledOther.set_value(scheduler.cancel(never));
        scheduler.scheduleOnce(0ms, [&] { innerOnceRuns.hit(); });
        innerPeriodicId.set_value(scheduler.schedulePeriodic(kShortInterval, [&] { innerPeriodicRuns.hit(); }));
    });

    EXPECT_TRUE(cancelledOther.get_future().get());
    innerOnceRuns.waitUntilReached();
    innerPeriodicRuns.waitUntilReached();
    EXPECT_TRUE(scheduler.cancel(innerPeriodicId.get_future().get()));
}

TEST(SchedulerIntegrationTest, DestructorInterruptsTheWaitForADistantTask) {
    int runs{0};
    concurrent::ThreadPool pool(kSingleWorker);
    concurrent::SteadyTimeSource time;

    {
        Scheduler scheduler(concurrent::executorFor(pool), time);
        scheduler.scheduleOnce(kNever, [&] { ++runs; });
    }  // a destructor that waited for the due time would hang here until the ctest timeout

    pool.submit([] {}).get();
    EXPECT_EQ(runs, 0);
}

TEST(SchedulerIntegrationTest, ConcurrentScheduleAndCancelFromManyThreads) {
    constexpr std::size_t kThreads = 8;
    constexpr std::size_t kIterations = 200;
    constexpr std::size_t kSlots = kThreads * kIterations;
    // Every slot belongs to exactly one thread, so the plain vectors are only written by their owner and read after the join.
    enum Kind : char { kOnceKept, kOnceCancelled, kPeriodic };
    std::vector<std::atomic<int>> runs(kSlots);
    std::vector<std::promise<void>> ran(kSlots);
    std::vector<std::future<void>> ranFutures;
    for (auto& promise : ran) {
        ranFutures.push_back(promise.get_future());
    }
    std::vector<Kind> kinds(kSlots, kOnceKept);
    std::vector<TaskId> ids(kSlots);

    {
        RealSchedulerRig rig(kBusyPoolWorkers);
        Scheduler& scheduler = rig.scheduler();
        {
            std::vector<std::jthread> producers;
            for (std::size_t t = 0; t < kThreads; ++t) {
                producers.emplace_back([&, t] {
                    for (std::size_t i = 0; i < kIterations; ++i) {
                        const std::size_t slot = t * kIterations + i;
                        if (i % 4 == 3) {
                            ids[slot] = scheduler.schedulePeriodic(1ms, [] {});
                            kinds[slot] = kPeriodic;
                            // A periodic task is active until it is cancelled, whatever the scheduler thread did meanwhile.
                            EXPECT_TRUE(scheduler.cancel(ids[slot]));
                        } else {
                            ids[slot] = scheduler.scheduleOnce(i % 2 == 0 ? 0ms : 1ms, [&runs, &ran, slot] {
                                ++runs[slot];
                                ran[slot].set_value();
                            });
                            if (i % 3 == 0 && scheduler.cancel(ids[slot])) {
                                kinds[slot] = kOnceCancelled;
                            }
                        }
                    }
                });
            }
        }  // join

        // Every one-shot task that was not cancelled in time has to run.
        for (std::size_t slot = 0; slot < kSlots; ++slot) {
            if (kinds[slot] == kOnceKept) {
                ranFutures[slot].get();
            }
        }

        // The marker is due after all other tasks, so all of them are dispatched when it runs, also a cancelled one that was wrongly left in the heap.
        // The destructor of the pool then runs whatever is still queued, so the check below cannot pass only because the scheduler discarded such a task.
        markerAfter(scheduler, 10ms).get();
    }  // scheduler and pool are gone, so no run is in flight any more

    for (std::size_t slot = 0; slot < kSlots; ++slot) {
        switch (kinds[slot]) {
        case kOnceKept:
            EXPECT_EQ(runs[slot], 1) << "slot " << slot;
            break;
        case kOnceCancelled:
            EXPECT_EQ(runs[slot], 0) << "slot " << slot;
            break;
        case kPeriodic:
            break;
        }
    }
    std::ranges::sort(ids);
    EXPECT_EQ(std::ranges::adjacent_find(ids), ids.end()) << "ids must be unique";
}
