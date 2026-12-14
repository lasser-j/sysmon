# ADR-0005: Qt 6 Widgets UI with a Worker Thread for the gRPC Stream

**Status:** Accepted
**Date:** 2026-12

## Context

`sysmon-ui` was planned as a Qt/QML client. The goal is now a thin vertical slice (CPU value from the daemon to a window), and for that slice Qt Widgets with signals and slots is the simpler fit. The Qt major version is also open, because Qt 5 and Qt 6 are both in common use.

## Decision

**Qt 6 Widgets instead of QML.** The UI is a minimal `QMainWindow` that shows the current CPU value. The gRPC stream is read in a worker thread, and values are handed to the GUI thread via `Qt::QueuedConnection`.

**Qt 6 instead of Qt 5.** Qt 5 is end of life and Qt 6 is the supported version. The Widgets, signals and slots, and meta-object APIs used here are nearly identical in both versions, so no Qt 6 only features are used where a Qt 5 compatible form exists at the same cost.

## Rationale

**Fit for the slice:** A single window with one value needs no declarative UI. Widgets with signals and slots and a thread hand-over via queued connections cover it, and QML would add a second technology without a benefit.

**Thread model:** The synchronous gRPC `Read()` blocks, so it must not run in the GUI thread. The worker owns the `MetricStreamClient` (Qt-free, with callback and `cancel()`), which is a separate CMake library without Qt inside `apps/sysmon-ui`. The callback emits a Qt signal, which is connected with `Qt::QueuedConnection` to a slot on the window. Shutdown calls `cancel()`, which makes the blocking `Read()` return, then `quit()` and `wait()` on the thread.

**Testability:** Because the client is a separate CMake library without Qt, the stream can be tested without a Qt event loop. The worker takes the stream source as an interface, so tests use a fake. Tests wait with a `QEventLoop` that quits on a signal, not with sleeps, and run with `QT_QPA_PLATFORM=offscreen`.

## Consequences

- `apps/sysmon-ui` links Qt 6 Widgets and the generated proto code from `transport`, but not the server implementation.
- Qt comes from the distribution packages (see ADR-0006).
- UI tests run under ASan + UBSan only, because Qt is not TSan-instrumented and would produce false positives.
