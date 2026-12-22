#pragma once

#include <sysmon-daemon/MetricStore.hpp>

#include <sysmon.grpc.pb.h>

#include <grpcpp/support/server_callback.h>

#include <stop_token>

namespace sysmon {

/// Server side of the MonitoringService. Every StreamMetrics call is served by its own thread that forwards each new snapshot of the MetricStore to the client.
/// A stream ends when the client cancels the call or when requestStop() is called. Neither case needs a timeout, because both wake the thread that waits in MetricStore::waitForNewer().
/// To shut down, call requestStop() first and then Server::Shutdown(), which returns after all streams have ended.
/// The store must outlive the service and all its streams.
class MonitoringServiceImpl final : public proto::MonitoringService::CallbackService {
public:
    explicit MonitoringServiceImpl(const MetricStore& store);

    /// Ends all running streams with status OK and makes later calls end immediately. Thread-safe, cannot be undone.
    void requestStop();

    grpc::ServerWriteReactor<proto::MetricEvent>* StreamMetrics(grpc::CallbackServerContext* context, const proto::StreamMetricsRequest* request) override;

private:
    const MetricStore& m_store;
    std::stop_source m_stopSource;
};

} // namespace sysmon
