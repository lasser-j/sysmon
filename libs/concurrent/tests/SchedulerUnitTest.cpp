#include "concurrent/Scheduler.hpp"

#include "support/FakeExecutor.hpp"
#include "support/FakeTimeSource.hpp"
#include "support/Gate.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <thread>
#include <vector>

using concurrent::Scheduler;
using concurrent::TaskId;
using concurrent::test::FakeExecutor;
using concurrent::test::FakeTimeSource;
using concurrent::test::Gate;
using namespace std::chrono_literals;

// Conventions of this file
//
// Scope: These are unit tests. The scheduler runs on a FakeTimeSource and hands its tasks to a FakeExecutor, so no real time passes and no pool is involved.
// The tests with the real clock and a real ThreadPool are in SchedulerIntegrationTest.cpp.
//
// Time: Fake time only moves when a test calls advance(). The scheduler thread is still a real thread, advanceAndSettle() and settle() return once it has dispatched everything that is due and sleeps again, so pending() is exact afterwards.
//
// Execution: A dispatched task runs only when the test calls runAll(), on the test thread. The variables that the callbacks touch are therefore plain variables, except where a test runs a callback on a second thread on purpose.
//
// Waiting: Tests wait on latches, never on sleeps. A hang caused by a scheduler bug is caught by the ctest timeout.
//
// Lifetime: The fixture declares the time source and the executor before the scheduler, so the scheduler is destroyed first. Callbacks run only inside runAll() and never after the test body, so the local variables they touch are safe.

namespace {

constexpr auto kNever = 1h;  // a task with this delay is never due within a test, it ends with cancel() or with the destruction of the scheduler

class SchedulerUnitTest : public testing::Test {
protected:
    /// Waits until the scheduler thread has dispatched everything that is due and sleeps again.
    void settle() { m_time.awaitIdle(); }

    /// Moves the fake time and waits until the scheduler has reacted.
    void advanceAndSettle(const std::chrono::nanoseconds amount) {
        m_time.advance(amount);
        settle();
    }

    FakeTimeSource m_time;
    FakeExecutor m_executor;
    Scheduler m_scheduler{m_executor.executor(), m_time};
};

} // namespace

// ---------------------------------------------------------------------------
// scheduleOnce
// ---------------------------------------------------------------------------

TEST_F(SchedulerUnitTest, ScheduleOnceIsDispatchedOnlyWhenTheTimeReachesTheDelay) {
    m_scheduler.scheduleOnce(10ms, [] {});

    advanceAndSettle(9ms);
    EXPECT_EQ(m_executor.pending(), 0u);
    advanceAndSettle(1ms);
    EXPECT_EQ(m_executor.pending(), 1u);
}

TEST_F(SchedulerUnitTest, ScheduleOnceRunsExactlyOnce) {
    int runs{0};
    m_scheduler.scheduleOnce(10ms, [&] { ++runs; });

    advanceAndSettle(10ms);
    m_executor.runAll();
    advanceAndSettle(1h);
    m_executor.runAll();

    EXPECT_EQ(runs, 1);
    EXPECT_EQ(m_executor.pending(), 0u);
}

TEST_F(SchedulerUnitTest, ZeroAndNegativeDelayAreDueWithoutAdvancingTime) {
    m_scheduler.scheduleOnce(0ms, [] {});
    m_scheduler.scheduleOnce(-1ms, [] {});
    m_scheduler.scheduleOnce(-1h, [] {});
    settle();

    EXPECT_EQ(m_executor.pending(), 3u);
}

TEST_F(SchedulerUnitTest, IdsAreUniqueAndIncreasing) {
    const TaskId first = m_scheduler.scheduleOnce(kNever, [] {});
    const TaskId second = m_scheduler.schedulePeriodic(kNever, [] {});
    const TaskId third = m_scheduler.scheduleOnce(kNever, [] {});

    EXPECT_LT(first, second);
    EXPECT_LT(second, third);
}

// ---------------------------------------------------------------------------
// schedulePeriodic
// ---------------------------------------------------------------------------

TEST_F(SchedulerUnitTest, PeriodicFirstRunIsOneIntervalAfterTheCall) {
    m_scheduler.schedulePeriodic(10ms, [] {});
    settle();
    EXPECT_EQ(m_executor.pending(), 0u);

    advanceAndSettle(9ms);
    EXPECT_EQ(m_executor.pending(), 0u);
    advanceAndSettle(1ms);
    EXPECT_EQ(m_executor.pending(), 1u);
}

TEST_F(SchedulerUnitTest, PeriodicTaskIsDispatchedOncePerInterval) {
    int runs{0};
    m_scheduler.schedulePeriodic(10ms, [&] { ++runs; });

    for (int tick = 1; tick <= 3; ++tick) {
        advanceAndSettle(5ms);
        EXPECT_EQ(m_executor.pending(), 0u) << "half an interval after tick " << tick - 1;
        advanceAndSettle(5ms);
        EXPECT_EQ(m_executor.pending(), 1u) << "tick " << tick;
        m_executor.runAll();
    }

    EXPECT_EQ(runs, 3);
}

TEST_F(SchedulerUnitTest, PeriodicRunIsPlannedFromTheSlotAndNotFromTheDispatchTime) {
    m_scheduler.schedulePeriodic(10ms, [] {});

    // The scheduler thread sees the first slot (10 ms) 3 ms late. The next slot stays at 20 ms and does not move to 23 ms.
    advanceAndSettle(13ms);
    ASSERT_EQ(m_executor.pending(), 1u);
    m_executor.runAll();
    advanceAndSettle(6ms);
    EXPECT_EQ(m_executor.pending(), 0u);
    advanceAndSettle(1ms);
    EXPECT_EQ(m_executor.pending(), 1u);
}

TEST_F(SchedulerUnitTest, PeriodicSkipsMissedSlotsAndDispatchesOnce) {
    m_scheduler.schedulePeriodic(10ms, [] {});

    // The slots at 10, 20, 30, 40 and 50 ms are missed, only one run is dispatched.
    advanceAndSettle(55ms);
    ASSERT_EQ(m_executor.pending(), 1u);
    m_executor.runAll();

    // The next slot is the first one after "now", 60 ms, and not 20 ms (which would be a catch-up burst) or 65 ms (which would be a shifted rhythm).
    advanceAndSettle(4ms);
    EXPECT_EQ(m_executor.pending(), 0u);
    advanceAndSettle(1ms);
    EXPECT_EQ(m_executor.pending(), 1u);
}

TEST_F(SchedulerUnitTest, PeriodicSkipsTheSlotThatIsExactlyNowAfterAMiss) {
    m_scheduler.schedulePeriodic(10ms, [] {});

    // The slots at 10 and 20 ms are due, the one at 20 ms coincides with "now" and counts as missed, so the next run is at 30 ms.
    advanceAndSettle(20ms);
    ASSERT_EQ(m_executor.pending(), 1u);
    m_executor.runAll();
    advanceAndSettle(9ms);
    EXPECT_EQ(m_executor.pending(), 0u);
    advanceAndSettle(1ms);
    EXPECT_EQ(m_executor.pending(), 1u);
}

TEST_F(SchedulerUnitTest, CancelStopsFurtherPeriodicRuns) {
    const TaskId id = m_scheduler.schedulePeriodic(10ms, [] {});
    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), 1u);

    EXPECT_TRUE(m_scheduler.cancel(id));
    advanceAndSettle(1h);

    EXPECT_EQ(m_executor.pending(), 1u);
}

// ---------------------------------------------------------------------------
// cancel
// ---------------------------------------------------------------------------

TEST_F(SchedulerUnitTest, CancelOfActiveOneShotReturnsTrue) {
    const TaskId id = m_scheduler.scheduleOnce(kNever, [] {});

    EXPECT_TRUE(m_scheduler.cancel(id));
}

TEST_F(SchedulerUnitTest, CancelBeforeTheDueTimePreventsTheOneShot) {
    int runs{0};
    const TaskId id = m_scheduler.scheduleOnce(10ms, [&] { ++runs; });
    settle();

    ASSERT_TRUE(m_scheduler.cancel(id));
    advanceAndSettle(10ms);
    m_executor.runAll();

    EXPECT_EQ(m_executor.pending(), 0u);
    EXPECT_EQ(runs, 0);
}

TEST_F(SchedulerUnitTest, CancelledTaskBelowADueTaskIsDiscardedWhenTheDueTaskIsCollected) {
    int runs{0};
    m_scheduler.scheduleOnce(10ms, [&] { runs += 1; });
    const TaskId cancelled = m_scheduler.scheduleOnce(20ms, [&] { runs += 100; });
    m_scheduler.scheduleOnce(30ms, [&] { runs += 10000; });
    settle();

    // The cancelled entry is not at the top of the heap, it is only found while the due entries are collected.
    ASSERT_TRUE(m_scheduler.cancel(cancelled));
    advanceAndSettle(30ms);
    m_executor.runAll();

    EXPECT_EQ(runs, 10001);
}

TEST_F(SchedulerUnitTest, CancelOfActivePeriodicReturnsTrue) {
    const TaskId id = m_scheduler.schedulePeriodic(kNever, [] {});

    EXPECT_TRUE(m_scheduler.cancel(id));
}

TEST_F(SchedulerUnitTest, CancelOfUnknownIdReturnsFalse) {
    const TaskId id = m_scheduler.scheduleOnce(kNever, [] {});

    EXPECT_FALSE(m_scheduler.cancel(0));
    EXPECT_FALSE(m_scheduler.cancel(id + 1000));
}

TEST_F(SchedulerUnitTest, CancelOfAlreadyCancelledTaskReturnsFalse) {
    const TaskId once = m_scheduler.scheduleOnce(kNever, [] {});
    const TaskId periodic = m_scheduler.schedulePeriodic(kNever, [] {});

    ASSERT_TRUE(m_scheduler.cancel(once));
    ASSERT_TRUE(m_scheduler.cancel(periodic));

    EXPECT_FALSE(m_scheduler.cancel(once));
    EXPECT_FALSE(m_scheduler.cancel(periodic));
}

TEST_F(SchedulerUnitTest, CancelOfDispatchedOneShotReturnsFalse) {
    const TaskId id = m_scheduler.scheduleOnce(10ms, [] {});
    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), 1u);

    EXPECT_FALSE(m_scheduler.cancel(id));
}

TEST_F(SchedulerUnitTest, PeriodicTaskStaysActiveAfterDispatch) {
    const TaskId id = m_scheduler.schedulePeriodic(10ms, [] {});
    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), 1u);

    EXPECT_TRUE(m_scheduler.cancel(id));
}

TEST_F(SchedulerUnitTest, DispatchedOneShotRunsDespiteCancel) {
    int runs{0};
    const TaskId id = m_scheduler.scheduleOnce(10ms, [&] { ++runs; });
    advanceAndSettle(10ms);

    EXPECT_FALSE(m_scheduler.cancel(id));
    m_executor.runAll();

    EXPECT_EQ(runs, 1);
}

TEST_F(SchedulerUnitTest, PeriodicRunThatWasDispatchedIsSkippedAfterCancel) {
    int runs{0};
    const TaskId id = m_scheduler.schedulePeriodic(10ms, [&] { ++runs; });
    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), 1u);

    EXPECT_TRUE(m_scheduler.cancel(id));
    m_executor.runAll();

    EXPECT_EQ(runs, 0);
}

TEST_F(SchedulerUnitTest, PeriodicTaskCanCancelItselfFromItsOwnCallback) {
    int runs{0};
    bool selfCancelResult{false};
    TaskId id = 0;
    id = m_scheduler.schedulePeriodic(10ms, [&] {
        ++runs;
        selfCancelResult = m_scheduler.cancel(id);
    });

    advanceAndSettle(10ms);
    m_executor.runAll();
    advanceAndSettle(10ms);
    m_executor.runAll();

    EXPECT_TRUE(selfCancelResult);
    EXPECT_EQ(runs, 1);
    EXPECT_EQ(m_executor.pending(), 0u);
    EXPECT_FALSE(m_scheduler.cancel(id));
}

// ---------------------------------------------------------------------------
// Overlap, catch-up, ordering
// ---------------------------------------------------------------------------

TEST_F(SchedulerUnitTest, TickIsSkippedWhileThePreviousRunIsStillActive) {
    std::atomic<int> invocations{0};
    Gate firstRunStarted;
    Gate releaseFirstRun;
    m_scheduler.schedulePeriodic(10ms, [&] {
        if (invocations++ == 0) {
            firstRunStarted.open();
            releaseFirstRun.wait();
        }
    });

    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), 1u);
    // The first run blocks on a second thread, so it is still active when the next tick is due.
    std::jthread firstRun([&] { m_executor.runAll(); });
    firstRunStarted.wait();

    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), 1u);
    m_executor.runAll();
    EXPECT_EQ(invocations, 1) << "the second tick must not start while the first run is active";

    releaseFirstRun.open();
    firstRun.join();

    advanceAndSettle(10ms);
    m_executor.runAll();
    EXPECT_EQ(invocations, 2) << "the task runs again once the previous run has finished";
}

TEST_F(SchedulerUnitTest, PeriodicTaskDoesNotBurstAfterTheExecutorWasBlocked) {
    constexpr std::size_t kMissedSlots = 5;
    std::size_t runs{0};
    const TaskId id = m_scheduler.schedulePeriodic(10ms, [&] { ++runs; });

    // The slots are advanced one by one without runAll() in between, so the scheduler thread sees each slot on time while the first dispatched run is still waiting.
    // A single advance over all slots would be merged into one dispatch by the catch-up rule and would not test the waiting run.
    for (std::size_t slot = 0; slot < kMissedSlots; ++slot) {
        advanceAndSettle(10ms);
    }
    EXPECT_EQ(m_executor.pending(), 1u) << "a waiting run keeps the later ticks from being dispatched";
    m_executor.runAll();

    EXPECT_EQ(runs, 1u);
    EXPECT_TRUE(m_scheduler.cancel(id));
}

TEST_F(SchedulerUnitTest, PeriodicTaskContinuesInItsRhythmOnceTheWaitingRunHasStarted) {
    std::size_t runs{0};
    m_scheduler.schedulePeriodic(10ms, [&] { ++runs; });

    advanceAndSettle(10ms);
    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), 1u);
    m_executor.runAll();

    advanceAndSettle(10ms);
    EXPECT_EQ(m_executor.pending(), 1u) << "the next slot is dispatched again after the waiting run has started";
    m_executor.runAll();
    EXPECT_EQ(runs, 2u);
}

TEST_F(SchedulerUnitTest, WaitingRunThatIsSkippedBecauseThePreviousRunIsActiveDoesNotBlockLaterTicks) {
    std::atomic<int> invocations{0};
    Gate firstRunStarted;
    Gate releaseFirstRun;
    m_scheduler.schedulePeriodic(10ms, [&] {
        if (invocations++ == 0) {
            firstRunStarted.open();
            releaseFirstRun.wait();
        }
    });

    advanceAndSettle(10ms);
    // The first run blocks on a second thread, so it is still active while the test thread advances the time.
    std::jthread firstRun([&] { m_executor.runAll(); });
    firstRunStarted.wait();

    // The second run is dispatched while the first is active and skips itself when it starts.
    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), 1u);
    m_executor.runAll();
    ASSERT_EQ(invocations, 1);

    // The skipped run has left the executor, so the next slot is dispatched even though the first run is still active.
    advanceAndSettle(10ms);
    EXPECT_EQ(m_executor.pending(), 1u);

    releaseFirstRun.open();
    firstRun.join();
    m_executor.runAll();
    EXPECT_EQ(invocations, 2);
}

TEST_F(SchedulerUnitTest, TasksAreDispatchedInOrderOfDueTimeNotInsertionOrder) {
    std::vector<int> order;
    m_scheduler.scheduleOnce(150ms, [&] { order.push_back(1); });
    m_scheduler.scheduleOnce(50ms, [&] { order.push_back(2); });
    m_scheduler.scheduleOnce(100ms, [&] { order.push_back(3); });

    advanceAndSettle(150ms);
    ASSERT_EQ(m_executor.pending(), 3u);
    m_executor.runAll();

    EXPECT_THAT(order, testing::ElementsAre(2, 3, 1));
}

TEST_F(SchedulerUnitTest, TasksWithEqualDueTimeAreDispatchedInOrderOfTheirIds) {
    constexpr std::size_t kTaskCount = 20;
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < kTaskCount; ++i) {
        m_scheduler.scheduleOnce(10ms, [i, &order] { order.push_back(i); });
    }

    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), kTaskCount);
    m_executor.runAll();

    // The fake time does not move between the calls, so all tasks have exactly the same due time and only the id can decide.
    std::vector<std::size_t> expected(kTaskCount);
    for (std::size_t i = 0; i < kTaskCount; ++i) {
        expected[i] = i;
    }
    EXPECT_EQ(order, expected);
}

TEST_F(SchedulerUnitTest, OneShotAndPeriodicWithEqualDueTimeAreDispatchedInOrderOfTheirIds) {
    std::vector<int> order;
    m_scheduler.schedulePeriodic(10ms, [&] { order.push_back(1); });
    m_scheduler.scheduleOnce(10ms, [&] { order.push_back(2); });
    m_scheduler.schedulePeriodic(10ms, [&] { order.push_back(3); });

    advanceAndSettle(10ms);
    m_executor.runAll();

    EXPECT_THAT(order, testing::ElementsAre(1, 2, 3));
}

TEST_F(SchedulerUnitTest, EarlierTaskInsertedLaterIsDispatchedBeforeTheWaitingLaterTask) {
    int laterRuns{0};
    int earlierRuns{0};
    // The scheduler thread sleeps until the distant deadline, the new task has to wake it.
    m_scheduler.scheduleOnce(kNever, [&] { ++laterRuns; });
    settle();

    m_scheduler.scheduleOnce(0ms, [&] { ++earlierRuns; });
    settle();
    m_executor.runAll();

    EXPECT_EQ(earlierRuns, 1);
    EXPECT_EQ(laterRuns, 0);
}

// ---------------------------------------------------------------------------
// Exceptions
// ---------------------------------------------------------------------------

TEST_F(SchedulerUnitTest, PeriodicTaskKeepsRunningAfterExceptions) {
    int runs{0};
    // Three runs show that the task stays scheduled and that the running flag is reset after the exception, otherwise all later ticks would be skipped.
    const TaskId id = m_scheduler.schedulePeriodic(10ms, [&] {
        ++runs;
        throw 42;  // not derived from std::exception on purpose, so the wrapper has to catch everything
    });

    for (int tick = 0; tick < 3; ++tick) {
        advanceAndSettle(10ms);
        EXPECT_NO_THROW(m_executor.runAll());
    }

    EXPECT_EQ(runs, 3);
    EXPECT_TRUE(m_scheduler.cancel(id));
}

TEST_F(SchedulerUnitTest, OneShotTaskIsDoneAfterExceptionAndSchedulerKeepsWorking) {
    int laterRuns{0};
    const TaskId id = m_scheduler.scheduleOnce(10ms, [] { throw std::runtime_error("boom"); });
    m_scheduler.scheduleOnce(20ms, [&] { ++laterRuns; });

    advanceAndSettle(10ms);
    EXPECT_NO_THROW(m_executor.runAll());
    advanceAndSettle(10ms);
    m_executor.runAll();

    EXPECT_FALSE(m_scheduler.cancel(id));
    EXPECT_EQ(laterRuns, 1);
}

// ---------------------------------------------------------------------------
// Executor that throws
// ---------------------------------------------------------------------------

TEST_F(SchedulerUnitTest, OneShotTickIsDroppedWhenTheExecutorThrowsAndTheSchedulerKeepsWorking) {
    int droppedRuns{0};
    int laterRuns{0};
    const TaskId dropped = m_scheduler.scheduleOnce(10ms, [&] { ++droppedRuns; });
    m_scheduler.scheduleOnce(20ms, [&] { ++laterRuns; });
    m_executor.failNextCalls(1);

    advanceAndSettle(10ms);
    EXPECT_EQ(m_executor.rejected(), 1u);
    EXPECT_EQ(m_executor.pending(), 0u);

    // The scheduler thread has survived the exception and dispatches the next task.
    advanceAndSettle(10ms);
    EXPECT_EQ(m_executor.pending(), 1u);
    m_executor.runAll();

    EXPECT_EQ(droppedRuns, 0);
    EXPECT_EQ(laterRuns, 1);
    EXPECT_FALSE(m_scheduler.cancel(dropped)) << "a one-shot task whose tick was dropped is gone";
}

TEST_F(SchedulerUnitTest, PeriodicTaskLosesOnlyTheTickWhenTheExecutorThrows) {
    int runs{0};
    const TaskId id = m_scheduler.schedulePeriodic(10ms, [&] { ++runs; });
    m_executor.failNextCalls(1);

    advanceAndSettle(10ms);
    EXPECT_EQ(m_executor.rejected(), 1u);
    EXPECT_EQ(m_executor.pending(), 0u);

    advanceAndSettle(10ms);
    ASSERT_EQ(m_executor.pending(), 1u);
    m_executor.runAll();

    EXPECT_EQ(runs, 1);
    EXPECT_TRUE(m_scheduler.cancel(id)) << "the periodic task stays active";
}

TEST_F(SchedulerUnitTest, ExecutorThatThrowsForOneTaskDoesNotKeepOtherDueTasksFromBeingDispatched) {
    std::vector<int> order;
    m_scheduler.scheduleOnce(10ms, [&] { order.push_back(1); });
    m_scheduler.scheduleOnce(10ms, [&] { order.push_back(2); });
    m_executor.failNextCalls(1);

    advanceAndSettle(10ms);
    EXPECT_EQ(m_executor.rejected(), 1u);
    ASSERT_EQ(m_executor.pending(), 1u);
    m_executor.runAll();

    EXPECT_THAT(order, testing::ElementsAre(2));
}

// ---------------------------------------------------------------------------
// Invalid arguments
// ---------------------------------------------------------------------------

TEST_F(SchedulerUnitTest, PeriodicWithNonPositiveIntervalThrows) {
    EXPECT_THROW(m_scheduler.schedulePeriodic(0ms, [] {}), std::invalid_argument);
    EXPECT_THROW(m_scheduler.schedulePeriodic(-1ms, [] {}), std::invalid_argument);
}

TEST_F(SchedulerUnitTest, EmptyTaskThrows) {
    EXPECT_THROW(m_scheduler.scheduleOnce(0ms, Scheduler::Task{}), std::invalid_argument);
    EXPECT_THROW(m_scheduler.schedulePeriodic(10ms, Scheduler::Task{}), std::invalid_argument);
}

TEST_F(SchedulerUnitTest, RejectedArgumentsDoNotScheduleAnything) {
    int runs{0};

    EXPECT_THROW(m_scheduler.schedulePeriodic(0ms, [&] { ++runs; }), std::invalid_argument);
    EXPECT_THROW(m_scheduler.scheduleOnce(0ms, Scheduler::Task{}), std::invalid_argument);
    advanceAndSettle(1h);
    m_executor.runAll();

    EXPECT_EQ(m_executor.pending(), 0u);
    EXPECT_EQ(runs, 0);
    EXPECT_NO_THROW(m_scheduler.scheduleOnce(kNever, [] {}));  // the scheduler is still usable
}

TEST_F(SchedulerUnitTest, EmptyExecutorIsRejected) {
    FakeTimeSource time;

    EXPECT_THROW(Scheduler(Scheduler::Executor{}, time), std::invalid_argument);
}

// ---------------------------------------------------------------------------
// Destruction
// ---------------------------------------------------------------------------

TEST_F(SchedulerUnitTest, TasksInTheHeapAreDiscardedWithoutDispatchAndRun) {
    int runs{0};
    FakeTimeSource time;
    FakeExecutor executor;

    {
        Scheduler scheduler(executor.executor(), time);
        scheduler.scheduleOnce(kNever, [&] { ++runs; });
        scheduler.schedulePeriodic(kNever, [&] { ++runs; });
        time.awaitIdle();
    }  // a destructor that waited for the due time would hang here until the ctest timeout

    executor.runAll();
    EXPECT_EQ(executor.pending(), 0u);
    EXPECT_EQ(runs, 0);
}

TEST_F(SchedulerUnitTest, DestructorOfIdleSchedulerDoesNotHang) {
    FakeTimeSource time;
    FakeExecutor executor;

    // Covers both a scheduler thread that already waits on the empty heap and one that has not started yet.
    for (int i = 0; i < 100; ++i) {
        Scheduler scheduler(executor.executor(), time);
    }
}

TEST_F(SchedulerUnitTest, TasksAlreadyHandedToTheExecutorRunAfterTheSchedulerIsGone) {
    int onceRuns{0};
    int periodicRuns{0};
    FakeTimeSource time;
    FakeExecutor executor;

    {
        Scheduler scheduler(executor.executor(), time);
        scheduler.scheduleOnce(10ms, [&] { ++onceRuns; });
        scheduler.schedulePeriodic(10ms, [&] { ++periodicRuns; });
        time.advance(10ms);
        time.awaitIdle();
        ASSERT_EQ(executor.pending(), 2u);
    }

    // The wrappers hold only the task state. ASan reports it if they still touched the destroyed scheduler.
    executor.runAll();
    EXPECT_EQ(onceRuns, 1);
    EXPECT_EQ(periodicRuns, 1);
}

// ---------------------------------------------------------------------------
// Callbacks that use the scheduler
// ---------------------------------------------------------------------------

TEST_F(SchedulerUnitTest, CallbackMayScheduleAndCancelOtherTasks) {
    int innerOnceRuns{0};
    int innerPeriodicRuns{0};
    bool cancelledOther{false};
    TaskId innerPeriodicId = 0;
    const TaskId never = m_scheduler.scheduleOnce(kNever, [] {});

    m_scheduler.scheduleOnce(10ms, [&] {
        cancelledOther = m_scheduler.cancel(never);
        m_scheduler.scheduleOnce(0ms, [&] { ++innerOnceRuns; });
        innerPeriodicId = m_scheduler.schedulePeriodic(10ms, [&] { ++innerPeriodicRuns; });
    });
    advanceAndSettle(10ms);
    m_executor.runAll();
    EXPECT_TRUE(cancelledOther);

    settle();
    m_executor.runAll();
    EXPECT_EQ(innerOnceRuns, 1);

    advanceAndSettle(10ms);
    m_executor.runAll();
    EXPECT_EQ(innerPeriodicRuns, 1);
    EXPECT_TRUE(m_scheduler.cancel(innerPeriodicId));
}
