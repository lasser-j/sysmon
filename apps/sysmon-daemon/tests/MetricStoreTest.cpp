#include <sysmon-daemon/MetricStore.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <latch>
#include <stop_token>
#include <thread>
#include <vector>

namespace sysmon {
namespace {

CpuSample makeSample(const double usage) {
    return CpuSample{usage, TimeStamp{std::chrono::seconds{static_cast<std::int64_t>(usage * 100.0)}}};
}

TEST(MetricStoreTest, LatestIsEmptyBeforeFirstUpdate) {
    const MetricStore store;
    EXPECT_FALSE(store.latest().has_value());
}

TEST(MetricStoreTest, LatestReturnsNewestSampleWithRisingSequence) {
    MetricStore store;
    store.update(makeSample(12.5));
    const auto first = store.latest();
    store.update(makeSample(37.25));
    store.update(makeSample(81.0));
    const auto last = store.latest();

    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(last.has_value());
    EXPECT_EQ(first->sequence, 1U);
    EXPECT_DOUBLE_EQ(first->sample.usage, 12.5);
    EXPECT_EQ(last->sequence, 3U);
    EXPECT_DOUBLE_EQ(last->sample.usage, 81.0);
    EXPECT_EQ(last->sample.timeStamp, makeSample(81.0).timeStamp);
}

TEST(MetricStoreTest, WaitReturnsWithoutBlockingIfNewerSnapshotExists) {
    MetricStore store;
    store.update(makeSample(23.5));
    store.update(makeSample(64.75));

    const auto snapshot = store.waitForNewer(1, std::stop_token{});
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_EQ(snapshot->sequence, 2U);
    EXPECT_DOUBLE_EQ(snapshot->sample.usage, 64.75);
}

TEST(MetricStoreTest, WaitReturnsSnapshotOfLaterUpdate) {
    MetricStore store;
    store.update(makeSample(9.5));
    std::latch started{1};

    auto result = std::async(std::launch::async, [&] {
        started.count_down();
        return store.waitForNewer(1, std::stop_token{});
    });

    started.wait();
    // Whether the reader already waits or not, it can only return the snapshot of the update below, because no snapshot newer than sequence 1 exists before.
    store.update(makeSample(42.25));

    const auto snapshot = result.get();
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_EQ(snapshot->sequence, 2U);
    EXPECT_DOUBLE_EQ(snapshot->sample.usage, 42.25);
    EXPECT_EQ(snapshot->sample.timeStamp, makeSample(42.25).timeStamp);
}

TEST(MetricStoreTest, StopRequestEndsWaitingReader) {
    MetricStore store;
    store.update(makeSample(55.5));
    std::stop_source stopSource;
    std::latch started{1};

    auto result = std::async(std::launch::async, [&] {
        started.count_down();
        return store.waitForNewer(1, stopSource.get_token());
    });

    started.wait();
    stopSource.request_stop();
    EXPECT_FALSE(result.get().has_value());
}

TEST(MetricStoreTest, StopRequestedBeforeCallReturnsNullopt) {
    const MetricStore store;
    std::stop_source stopSource;
    stopSource.request_stop();
    EXPECT_FALSE(store.waitForNewer(0, stopSource.get_token()).has_value());
}

TEST(MetricStoreTest, StopWinsOverAvailableSnapshot) {
    MetricStore store;
    store.update(makeSample(71.5));
    std::stop_source stopSource;
    stopSource.request_stop();
    EXPECT_FALSE(store.waitForNewer(0, stopSource.get_token()).has_value());
}

TEST(MetricStoreTest, SlowReaderSkipsToNewestSnapshot) {
    MetricStore store;
    store.update(makeSample(10.5));
    const auto seen = store.waitForNewer(0, std::stop_token{});
    ASSERT_TRUE(seen.has_value());

    store.update(makeSample(20.25));
    store.update(makeSample(30.75));
    store.update(makeSample(44.5));
    store.update(makeSample(58.0));

    const auto next = store.waitForNewer(seen->sequence, std::stop_token{});
    ASSERT_TRUE(next.has_value());
    EXPECT_EQ(next->sequence, 5U);
    EXPECT_DOUBLE_EQ(next->sample.usage, 58.0);
}

TEST(MetricStoreTest, AllReadersGetTheNewValue) {
    constexpr int readerCount = 4;
    MetricStore store;
    std::latch started{readerCount};
    std::vector<std::future<std::optional<MetricSnapshot>>> results;
    for (int i = 0; i < readerCount; ++i) {
        results.push_back(std::async(std::launch::async, [&] {
            started.count_down();
            return store.waitForNewer(0, std::stop_token{});
        }));
    }

    started.wait();
    store.update(makeSample(68.125));

    for (auto& result : results) {
        const auto snapshot = result.get();
        ASSERT_TRUE(snapshot.has_value());
        EXPECT_EQ(snapshot->sequence, 1U);
        EXPECT_DOUBLE_EQ(snapshot->sample.usage, 68.125);
    }
}

TEST(MetricStoreTest, ConcurrentWriterAndReaderSeeRisingSequence) {
    constexpr std::uint64_t updateCount = 500;
    MetricStore store;
    std::stop_source stopSource;
    std::latch started{1};

    struct ReaderResult {
        bool rising;
        bool matching;
        std::uint64_t lastSeen;
    };

    auto reader = std::async(std::launch::async, [&] {
        started.count_down();
        std::uint64_t lastSeen = 0;
        bool rising = true;
        bool matching = true;
        while (const auto snapshot = store.waitForNewer(lastSeen, stopSource.get_token())) {
            rising = rising && snapshot->sequence > lastSeen;
            // The sample belongs to its sequence number: usage is derived from it by the writer.
            matching = matching && snapshot->sample.usage == static_cast<double>(snapshot->sequence) * 0.125;
            lastSeen = snapshot->sequence;
            if (lastSeen == updateCount) {
                break;
            }
        }
        return ReaderResult{rising, matching, lastSeen};
    });

    started.wait();
    for (std::uint64_t i = 1; i <= updateCount; ++i) {
        store.update(makeSample(static_cast<double>(i) * 0.125));
    }

    const auto result = reader.get();
    EXPECT_TRUE(result.rising);
    EXPECT_TRUE(result.matching);
    EXPECT_EQ(result.lastSeen, updateCount);
}

} // namespace
} // namespace sysmon
