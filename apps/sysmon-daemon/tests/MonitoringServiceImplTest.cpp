#include <sysmon-daemon/MonitoringServiceImpl.hpp>

#include <gtest/gtest.h>

#include <grpcpp/grpcpp.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <memory>
#include <thread>
#include <vector>

namespace sysmon {
namespace {

/// The time stamp depends on the usage so that mixed up events are noticed, and the non-zero nanoseconds check that the sub-second part survives the conversion.
CpuSample makeSample(const double usage) {
    return CpuSample{usage, TimeStamp{std::chrono::seconds{static_cast<std::int64_t>(usage * 100.0)} + std::chrono::nanoseconds{1234}}};
}

/// Runs the service in-process. The server is built without a listening port, and the client reaches it through InProcessChannel().
class MonitoringServiceImplTest : public ::testing::Test {
protected:
    void SetUp() override {
        grpc::ServerBuilder builder;
        builder.RegisterService(&m_service);
        m_server = builder.BuildAndStart();
        ASSERT_NE(m_server, nullptr);
        m_stub = proto::MonitoringService::NewStub(m_server->InProcessChannel(grpc::ChannelArguments{}));
    }

    void TearDown() override {
        // Shutdown() without a deadline returns only when all calls have ended, so a stream that does not end turns into a failure by the ctest timeout.
        m_service.requestStop();
        m_server->Shutdown();
    }

    std::unique_ptr<grpc::ClientReader<proto::MetricEvent>> subscribe(grpc::ClientContext& context) {
        return m_stub->StreamMetrics(&context, proto::StreamMetricsRequest{});
    }

    MetricStore m_store;
    MonitoringServiceImpl m_service{m_store};
    std::unique_ptr<grpc::Server> m_server;
    std::unique_ptr<proto::MonitoringService::Stub> m_stub;
};

TEST_F(MonitoringServiceImplTest, StreamStaysOpenUntilFirstUpdateAndThenDeliversIt) {
    grpc::ClientContext context;
    const auto reader = subscribe(context);
    m_store.update(makeSample(11.5));

    proto::MetricEvent event;
    ASSERT_TRUE(reader->Read(&event));
    EXPECT_DOUBLE_EQ(event.cpu().usage(), 11.5);
    EXPECT_EQ(event.cpu().time_stamp().seconds(), 1150);
    EXPECT_EQ(event.cpu().time_stamp().nanos(), 1234);
    context.TryCancel();
}

TEST_F(MonitoringServiceImplTest, UpdatesArriveInOrderWithTheirValues) {
    grpc::ClientContext context;
    const auto reader = subscribe(context);

    for (const double usage : {23.25, 47.0, 8.75, 91.5}) {
        m_store.update(makeSample(usage));
        proto::MetricEvent event;
        ASSERT_TRUE(reader->Read(&event));
        EXPECT_DOUBLE_EQ(event.cpu().usage(), usage);
    }
    context.TryCancel();
}

TEST_F(MonitoringServiceImplTest, ExistingSnapshotIsDeliveredFirstAndOlderOnesAreSkipped) {
    m_store.update(makeSample(5.5));
    m_store.update(makeSample(17.25));
    m_store.update(makeSample(33.0));

    grpc::ClientContext context;
    const auto reader = subscribe(context);
    proto::MetricEvent event;
    ASSERT_TRUE(reader->Read(&event));
    EXPECT_DOUBLE_EQ(event.cpu().usage(), 33.0);
    context.TryCancel();
}

TEST_F(MonitoringServiceImplTest, SlowReaderEndsUpWithNewestValueAndNeverSeesOlderOnesAgain) {
    grpc::ClientContext context;
    const auto reader = subscribe(context);
    m_store.update(makeSample(10.0));
    proto::MetricEvent event;
    ASSERT_TRUE(reader->Read(&event));

    // The reader does not read while these updates happen, and it may miss some of them.
    double last = 10.0;
    for (const double usage : {20.5, 30.25, 40.75, 55.0, 62.5}) {
        m_store.update(makeSample(usage));
        last = usage;
    }

    double previous = event.cpu().usage();
    // Ends only when the newest value has arrived. If it never does, Read() fails or blocks until the ctest timeout.
    while (previous != last) {
        ASSERT_TRUE(reader->Read(&event));
        EXPECT_GT(event.cpu().usage(), previous);
        previous = event.cpu().usage();
    }
    context.TryCancel();
}

TEST_F(MonitoringServiceImplTest, ClientCancelEndsTheStream) {
    grpc::ClientContext context;
    const auto reader = subscribe(context);
    m_store.update(makeSample(42.5));
    proto::MetricEvent event;
    ASSERT_TRUE(reader->Read(&event));

    context.TryCancel();
    EXPECT_FALSE(reader->Read(&event));
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::CANCELLED);

    // Shutdown() without a deadline blocks until the stream has ended.
    m_server->Shutdown();
}

TEST_F(MonitoringServiceImplTest, ClientCancelEndsTheStreamWhileItWaitsForTheFirstUpdate) {
    grpc::ClientContext context;
    const auto reader = subscribe(context);
    context.TryCancel();
    proto::MetricEvent event;
    EXPECT_FALSE(reader->Read(&event));
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::CANCELLED);
    m_server->Shutdown();
}

TEST_F(MonitoringServiceImplTest, RequestStopEndsRunningStreamWithStatusOk) {
    grpc::ClientContext context;
    const auto reader = subscribe(context);
    m_store.update(makeSample(61.25));
    proto::MetricEvent event;
    ASSERT_TRUE(reader->Read(&event));

    m_service.requestStop();
    EXPECT_FALSE(reader->Read(&event));
    EXPECT_TRUE(reader->Finish().ok());
}

TEST_F(MonitoringServiceImplTest, CallAfterRequestStopEndsWithoutEvents) {
    m_store.update(makeSample(72.5));
    m_service.requestStop();

    grpc::ClientContext context;
    const auto reader = subscribe(context);
    proto::MetricEvent event;
    EXPECT_FALSE(reader->Read(&event));
    EXPECT_TRUE(reader->Finish().ok());
}

TEST_F(MonitoringServiceImplTest, StreamsAreIndependentOfEachOther) {
    grpc::ClientContext contextA;
    grpc::ClientContext contextB;
    const auto readerA = subscribe(contextA);
    const auto readerB = subscribe(contextB);

    m_store.update(makeSample(14.5));
    proto::MetricEvent event;
    ASSERT_TRUE(readerA->Read(&event));
    EXPECT_DOUBLE_EQ(event.cpu().usage(), 14.5);
    ASSERT_TRUE(readerB->Read(&event));
    EXPECT_DOUBLE_EQ(event.cpu().usage(), 14.5);

    contextA.TryCancel();
    EXPECT_FALSE(readerA->Read(&event));

    m_store.update(makeSample(68.0));
    ASSERT_TRUE(readerB->Read(&event));
    EXPECT_DOUBLE_EQ(event.cpu().usage(), 68.0);
    contextB.TryCancel();
}

TEST_F(MonitoringServiceImplTest, ManyStreamsReceiveTheSameUpdate) {
    constexpr std::size_t streamCount = 6;
    std::latch subscribed{streamCount};
    std::vector<std::jthread> clients;
    std::array<double, streamCount> received{};
    for (std::size_t i = 0; i < streamCount; ++i) {
        clients.emplace_back([this, &subscribed, &received, i] {
            grpc::ClientContext context;
            const auto reader = subscribe(context);
            subscribed.count_down();
            proto::MetricEvent event;
            if (reader->Read(&event)) {
                received[i] = event.cpu().usage();
            }
            context.TryCancel();
        });
    }
    subscribed.wait();
    m_store.update(makeSample(77.75));
    clients.clear();

    for (const double usage : received) {
        EXPECT_DOUBLE_EQ(usage, 77.75);
    }
}

} // namespace
} // namespace sysmon
