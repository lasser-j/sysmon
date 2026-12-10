#pragma once

#include <chrono>

namespace sysmon {

/// Point in time at which something was measured. It is wall-clock time because samples are sent to other processes, where a steady_clock value has no meaning.
using TimeStamp = std::chrono::system_clock::time_point;

/// One measurement of the total CPU load.
struct CpuSample {
    /// CPU usage over all cores in percent, from 0.0 (idle) to 100.0 (all cores busy).
    double usage{0.0};
    /// Time at which the sample was taken.
    TimeStamp timeStamp{};
};

} // namespace sysmon
