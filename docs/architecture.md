# Architecture

## Goals

- Demonstrate modern C++ software architecture.
- Provide a reusable concurrency library.
- Separate platform-specific code from domain logic.
- Keep dependencies explicit.
- Maximize testability.
- Avoid unnecessary complexity.

## Design Principles

- Separation of Concerns
- Single Responsibility Principle
- Composition over Inheritance
- Platform Abstraction
- Explicit Dependencies
- Reusable Libraries

## Key Design Decisions

See [`docs/adr/`](adr/) for the full rationale behind each decision.

| Decision | Choice | ADR |
|---|---|---|
| Repository structure | Monorepo | [ADR-0001](adr/ADR-0001-monorepo-structure.md) |
| ThreadPool queue | Single shared queue (mutex + condition variable) | [ADR-0002](adr/ADR-0002-threadpool-queue-strategy.md) |
| Thread management | `std::jthread` + `std::stop_token` | [ADR-0003](adr/ADR-0003-jthread-stop-token.md) |
| Scheduling | Separate `Scheduler` class | [ADR-0004](adr/ADR-0004-scheduler-design.md) |
| UI toolkit | Qt 6 Widgets with signals and slots | [ADR-0005](adr/ADR-0005-qt-widgets-ui.md) |
| Dependency management | vcpkg for gRPC and Protobuf | [ADR-0006](adr/ADR-0006-dependency-management.md) |
| Transport | gRPC (HTTP/2 + Protobuf) | [ADR-0007](adr/ADR-0007-grpc-transport.md) |

## System Architecture

The project produces two independent binaries with a clear network boundary between them:

- **`sysmon-daemon`** - Headless, no Qt dependency, cross-compiled for aarch64 via Yocto. Runs as a systemd service on aarch64 / QEMU.
- **`sysmon-ui`** - Desktop Qt/QML application, connects to the daemon over gRPC. Can run on the aarch64 / QEMU target itself or on any machine on the network.

This separation gives gRPC a genuine architectural purpose: It is the network boundary between data collection and visualization, not an internal inter process communication mechanism.

```mermaid
%%{init: {'flowchart': {'curve': 'stepAfter'}}}%%
flowchart LR
  subgraph "sysmon-daemon (aarch64 / QEMU)"
    MC["MonitorCore\nScheduler · ThreadPool"]
    MS["MetricStore"]
    GS["gRPC Server"]
    MC -->|write| MS
    GS -->|read| MS
  end

  subgraph "sysmon-ui (any machine)"
    GC["gRPC Client"]
    UI["Qt/QML UI"]
    UI -->|uses| GC
  end

  GS -->|"gRPC / HTTP2"| GC
```

This results in the following modules:

| Module | Responsibility |
|---|---|
| libs/concurrent | Reusable thread pool and scheduler. No sysmon dependencies. |
| libs/sysmon-types | Shared data types and interfaces: IReader, MetricSnapshot. No behaviour, no platform code. |
| platform | Implements the reader interfaces using /proc and /sys. Depends on libs/sysmon-types for MetricSnapshot. |
| transport | gRPC service definition (proto) and generated code. The shared contract of daemon and UI, no logic of its own. Depends on libs/sysmon-types. |
| logging | Structured logger (spdlog wrapper). No internal dependencies. |
| apps/sysmon-daemon | Composition root: creates MonitorCore (owns Scheduler, readers, and MetricStore) and starts the gRPC server (MonitoringServiceImpl), which streams the MetricStore contents to clients. |
| apps/sysmon-ui | Qt/QML application. Receives the metric stream from sysmon-daemon with its own Qt-free gRPC client (MetricStreamClient), built on the generated stubs from transport. |

## Dependency Graph

Arrows mean "depends on". Dependency direction is strictly top-down without cycles.

```mermaid
flowchart TD
    APPD["apps/sysmon-daemon"]
    APPU["apps/sysmon-ui"]
    TR["transport"]
    LG["logging"]
    CL["libs/concurrent"]
    PL["platform"]
    TY["libs/sysmon-types"]

    APPD --> CL
    APPD --> PL
    APPD --> TR
    APPD --> LG
    APPU --> TR
    APPU --> LG
    PL   --> TY
    TR   --> TY
```

## Data Flow

How data moves at runtime.

```mermaid
flowchart TD
    PROC["Linux kernel interfaces"]

    subgraph "sysmon-daemon (aarch64 / QEMU)"
    direction LR
        RD["platform Readers\n(CpuReader · RamReader · ProcessReader)"]
        MC["MonitorCore\n(Scheduler · ThreadPool)"]
        MS["MetricStore\n(Ring buffer)"]
        GS["gRPC Server\n(MonitoringServiceImpl)"]
        RD -->|raw metrics| MC
        MC -->|MetricSnapshot| MS
        MS -->|MetricSnapshot| GS
    end

    subgraph "sysmon-ui (any machine)"
    direction LR
        GC["gRPC Client\n(MetricStreamClient)"]
        UI["Qt/QML UI"]
        GC --> UI
    end

    PROC -->|/proc · /sys| RD
    GS -->|"Metric stream\n(gRPC / HTTP2)"| GC
```

`MonitorCore` writes snapshots to the `MetricStore`, while the `gRPC Server` reads them. Both components share the `MetricStore` but remain otherwise independent.
