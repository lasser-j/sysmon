#include <sysmon-daemon/MonitoringServiceImpl.hpp>

#include <sysmon-types/CpuSample.hpp>

#include <condition_variable>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

namespace sysmon {
namespace {

proto::MetricEvent toEvent(const CpuSample& sample) {
    using namespace std::chrono;
    const auto sinceEpoch = sample.timeStamp.time_since_epoch();
    const auto seconds = floor<std::chrono::seconds>(sinceEpoch);

    proto::MetricEvent event;
    proto::CpuSample* const cpu = event.mutable_cpu();
    cpu->set_usage(sample.usage);
    cpu->mutable_time_stamp()->set_seconds(seconds.count());
    cpu->mutable_time_stamp()->set_nanos(static_cast<std::int32_t>(duration_cast<nanoseconds>(sinceEpoch - seconds).count()));
    return event;
}

/// One running StreamMetrics call. It deletes itself in OnDone(), which gRPC calls exactly once after the call has ended.
class StreamReactor final : public grpc::ServerWriteReactor<proto::MetricEvent> {
public:
    StreamReactor(const MetricStore& store, const std::stop_token serviceStop)
        : m_store{store}
        , m_stopOnService{serviceStop, [this] { m_stop.request_stop(); }}
        , m_worker{[this] { run(); }} {}

    void OnWriteDone(const bool ok) override {
        {
            const std::lock_guard lock{m_mutex};
            m_writeOk = ok;
            m_writeDone = true;
        }
        m_writeFinished.notify_one();
    }

    /// The client cancelled the call. This wakes the worker if it waits for a new snapshot.
    void OnCancel() override { m_stop.request_stop(); }

    void OnDone() override {
        // If gRPC runs this inline on the worker thread, the thread cannot join itself, so it is detached instead. It does nothing but return from run() then.
        if (m_worker.get_id() == std::this_thread::get_id()) {
            m_worker.detach();
        }
        delete this;
    }

private:
    void run() {
        const std::stop_token token = m_stop.get_token();
        std::uint64_t lastSeen = 0;
        while (const std::optional<MetricSnapshot> snapshot = m_store.waitForNewer(lastSeen, token)) {
            lastSeen = snapshot->sequence;
            m_event = toEvent(snapshot->sample);
            {
                const std::lock_guard lock{m_mutex};
                m_writeDone = false;
            }
            StartWrite(&m_event); // Called without holding m_mutex, because gRPC may call OnWriteDone inline, which locks it.
            std::unique_lock lock{m_mutex};
            m_writeFinished.wait(lock, [this] { return m_writeDone; });
            if (!m_writeOk) {
                lock.unlock();
                Finish(grpc::Status::CANCELLED);
                return;
            }
        }
        Finish(grpc::Status::OK);
    }

    const MetricStore& m_store;
    std::stop_source m_stop;
    std::stop_callback<std::function<void()>> m_stopOnService;
    proto::MetricEvent m_event;
    std::mutex m_mutex;
    std::condition_variable m_writeFinished;
    bool m_writeDone{false};
    bool m_writeOk{true};
    // Declared last, so that the thread starts after all other members exist and is joined before they are destroyed.
    std::jthread m_worker;
};

} // namespace

MonitoringServiceImpl::MonitoringServiceImpl(const MetricStore& store)
    : m_store{store} {}

void MonitoringServiceImpl::requestStop() {
    m_stopSource.request_stop();
}

grpc::ServerWriteReactor<proto::MetricEvent>* MonitoringServiceImpl::StreamMetrics(grpc::CallbackServerContext* const /*context*/, const proto::StreamMetricsRequest* const /*request*/) {
    return new StreamReactor{m_store, m_stopSource.get_token()};
}

} // namespace sysmon
