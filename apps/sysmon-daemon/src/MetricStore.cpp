#include <sysmon-daemon/MetricStore.hpp>

#include <utility>

namespace sysmon {

void MetricStore::update(const CpuSample& sample) {
    {
        const std::lock_guard lock{m_mutex};
        m_latest = MetricSnapshot{sample, m_latest.sequence + 1};
    }
    m_updated.notify_all();
}

std::optional<MetricSnapshot> MetricStore::latest() const {
    const std::lock_guard lock{m_mutex};
    if (m_latest.sequence == 0) {
        return std::nullopt;
    }
    return m_latest;
}

std::optional<MetricSnapshot> MetricStore::waitForNewer(const std::uint64_t lastSeen, std::stop_token stopToken) const {
    std::unique_lock lock{m_mutex};
    m_updated.wait(lock, stopToken, [this, lastSeen] { return m_latest.sequence > lastSeen; });
    if (stopToken.stop_requested()) {
        return std::nullopt;
    }
    return m_latest;
}

} // namespace sysmon
