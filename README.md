# SysMon - A Linux System Monitor

![C++20](https://img.shields.io/badge/C++-20-00599C?&style=flat&logo=cplusplus&logoColor=white)
![CMake](https://img.shields.io/badge/CMake-3.25+-064F8C?&style=flat&logo=cmake&logoColor=white)
![gRPC](https://img.shields.io/badge/gRPC-Protobuf-4285F4?style=flat&logo=google&logoColor=white)
![Qt](https://img.shields.io/badge/Qt-6-41CD52?style=flat&logo=qt&logoColor=white)

![GoogleTest](https://img.shields.io/badge/GoogleTest-1.17.0-4285F4?style=flat&logo=google&logoColor=white)
![Google Benchmark](https://img.shields.io/badge/Benchmark-1.9.5-4285F4?style=flat&logo=google&logoColor=white)

**Planned (deferred):**
![spdlog](https://img.shields.io/badge/Logging-spdlog-informational)

**Planned (deferred):**
![Yocto](https://img.shields.io/badge/Yocto-meta--sysmon-5c9a3e)
![Embedded](https://img.shields.io/badge/Embedded-aarch64-informational)
![QEMU](https://img.shields.io/badge/QEMU-aarch64-FF6600?style=flat&logo=qemu&logoColor=white)

[![CI](https://github.com/lasser-j/sysmon/actions/workflows/ci.yml/badge.svg)](https://github.com/lasser-j/sysmon/actions/workflows/ci.yml)

**SysMon** is a modern C++20 Linux system monitoring application. It demonstrates systems programming by building a reusable C++20 concurrency library, modular software architecture and infrastructure oriented design.

The current milestone is a thin vertical slice: a CPU value travels from a headless daemon over gRPC to a Qt Widgets window. Everything is built natively for now. The long-term target is aarch64 embedded Linux (as used on devices such as Raspberry Pi), cross-compiled via Yocto and tested in QEMU.

## Features

### Available

- **Concurrency Library**
  - Reusable C++20 thread pool and one-shot and periodic task scheduler
  - `std::jthread`-based workers with cooperative shutdown via `std::stop_token`
  - Thread-safe work queue with task submission
  - Tests under ASan + UBSan and TSan, ThreadPool benchmarks with Google Benchmark

### In progress (vertical slice)

- **System Monitoring** - CPU usage read from `/proc/stat`
- **Communication**
  - gRPC server-streaming API with live metric delivery over HTTP/2 + Google Protobuf
  - Independent daemon and UI - The UI can connect locally or remotely
- **User Interface**
  - Qt 6 Widgets window that shows the current CPU value
  - Connects to `sysmon-daemon` via gRPC - runs on any machine on the network
- **Platform** - Linux (native build)

### Planned

- **System Monitoring**
  - Memory and process metrics via `/proc` and `/sys` readers
  - Snapshot based data model
- **User Interface**
  - Real-time charts and process table
- **Logging**
  - Structured logging with spdlog
- **Platform**
  - Linux on aarch64
  - Cross-compiled via Yocto
  - Tested in QEMU

## Tech Stack

| Concern | Choice |
|---|---|
| Language | C++20 |
| Build system | CMake 3.25+ with presets |
| Dependencies | vcpkg (gRPC, Protobuf), FetchContent (GoogleTest, Google Benchmark), apt (Qt) |
| Communication | gRPC + Protobuf |
| UI | Qt 6 Widgets |
| Testing | GoogleTest |
| Benchmarking | Google Benchmark |
| CI | GitHub Actions |
| Logging (planned) | spdlog |
| Embedded (planned) | Yocto Project / meta-sysmon |
| Target (planned) | aarch64 (QEMU) |

## Architecture

The project is designed around two independent binaries:

- **`sysmon-daemon`** - Headless monitoring daemon, collects system metrics and exposes them via a gRPC server (later on aarch64 / QEMU)
- **`sysmon-ui`** - Qt Widgets client, connects to the daemon via gRPC, runs on any machine

```mermaid
%%{init: {'flowchart': {'curve': 'stepAfter'}}}%%
flowchart LR
  subgraph "sysmon-daemon (native, later aarch64 / QEMU)"
    MC["MonitorCore\nScheduler · ThreadPool"]
    MS["MetricStore"]
    GS["gRPC Server"]
    MC -->|write| MS
    GS -->|read| MS
  end

  subgraph "sysmon-ui (any machine)"
    GC["gRPC Client"]
    UI["Qt Widgets UI"]
    UI -->|uses| GC
  end

  GS -->|"gRPC / HTTP2"| GC
```

See [`docs/architecture.md`](docs/architecture.md) for the full module dependency graph and data flow. Design decisions are documented in [`docs/adr/`](docs/adr/).

## Repository Structure

Directories marked as planned do not exist yet.

```
sysmon/
├── libs/
│   ├── concurrent/        # ThreadPool + Scheduler (standalone, no sysmon deps)
│   └── sysmon-types/      # Shared domain types and interfaces
├── platform/              # Planned: reader interfaces + Linux-specific /proc implementations
├── transport/             # gRPC service definition (proto) and generated code, the shared contract
├── logging/               # Planned (after the slice): structured logger (leaf module, no internal deps)
├── apps/
│   ├── sysmon-daemon/     # Planned: headless daemon with MonitorCore + gRPC server (later aarch64 / QEMU)
│   └── sysmon-ui/         # Planned: Qt Widgets UI with a Qt-free gRPC client (desktop)
├── yocto/meta-sysmon/     # Planned (after the slice): BitBake recipes for aarch64 embedded Linux image (daemon only) - tested in QEMU
├── cmake/                 # Toolchain files, shared compiler options
└── docs/                  # Architecture docs, ADRs, build guide
```

## Documentation

See the corresponding files inside `docs/`:

| Document | Description |
|---|---|
| [`docs/architecture.md`](docs/architecture.md) | Architecture, module dependency graph and data flow |
| [`docs/concurrent.md`](docs/concurrent.md) | libs/concurrent architecture and internals |
| [`docs/adr/`](docs/adr/) | Architecture Decision Records |
| [`docs/build.md`](docs/build.md) | Build, test and benchmark |

## Status

> **Work in progress.** This section tracks implementation status.

Vertical slice:

- [x] Repository bootstrap
- [x] `libs/concurrent` - ThreadPool and Scheduler
- [x] CI - GitHub Actions (build, test, benchmark smoke run for `libs/concurrent`)
- [x] `libs/sysmon-types` - CpuSample
- [x] `transport` - proto definition and code generation
- [ ] `apps/sysmon-daemon` - MetricStore, gRPC server
- [ ] CI - job with gRPC
- [ ] `apps/sysmon-ui` - Qt-free gRPC client
- [ ] `apps/sysmon-daemon` - MonitorCore, signal-based shutdown, wiring
- [ ] `apps/sysmon-ui` - Qt Widgets window, add Qt to the CI job
- [ ] `platform` - CpuReader

After the slice:

- [ ] `libs/concurrent` - Scheduler benchmarks
- [ ] `libs/sysmon-types` - MetricSnapshot, interfaces
- [ ] `logging` - structured logger
- [ ] `platform` - RamReader, ProcessReader
- [ ] `yocto/meta-sysmon` - aarch64 recipe + QEMU, cross-compile in CI

## AI-Assisted Development

This project is developed with Claude Code as an assistant for implementation, code review and test design. Architecture and design decisions (see [`docs/architecture.md`](docs/architecture.md) and [`docs/adr/`](docs/adr/)) are made by the developer, and every step is reviewed and committed manually. The context given to the agent is in [`CLAUDE.md`](CLAUDE.md).
