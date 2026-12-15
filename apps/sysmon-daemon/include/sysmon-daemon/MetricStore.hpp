#pragma once

#include <sysmon-types/CpuSample.hpp>

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>

namespace sysmon {

/// A sample together with the number of the update that stored it.
struct MetricSnapshot {
    CpuSample sample;
    /// Counts every call of MetricStore::update(), starting at 1. The value 0 never appears in a snapshot and means "nothing seen yet" when passed to waitForNewer().
    std::uint64_t sequence{0};
};

/// Holds the latest metric snapshot, written by the monitor and read by any number of streams.
/// Only the newest value is kept. A reader that is too slow skips the values in between and sees the gap as a jump of the sequence number, the writer is never blocked and nothing queues up.
/// Readers do not consume anything, so several readers can wait at once and each gets every new value that it is fast enough to see.
/// All readers must stop using the store before it is destroyed.
class MetricStore {
public:
    /// Replaces the stored sample, increments the sequence and wakes all waiting readers. Thread-safe.
    void update(const CpuSample& sample);

    /// Returns the current snapshot without blocking, or std::nullopt if update() has not been called yet. Thread-safe.
    [[nodiscard]] std::optional<MetricSnapshot> latest() const;

    /// Blocks until a snapshot with a sequence greater than `lastSeen` exists and returns the newest one.
    /// Returns std::nullopt only if a stop was requested on `stopToken`, also if it was requested before the call and also if a newer snapshot is available at the same time, so that a shutting down reader does not start another round. Thread-safe.
    [[nodiscard]] std::optional<MetricSnapshot> waitForNewer(std::uint64_t lastSeen, std::stop_token stopToken) const;

private:
    mutable std::mutex m_mutex;
    mutable std::condition_variable_any m_updated;
    /// A sequence of 0 means that update() has not been called yet.
    MetricSnapshot m_latest{};
};

} // namespace sysmon
