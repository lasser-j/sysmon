# SysMon - Claude Code Project Context

## Project Overview

Modern C++20 Linux system monitoring application and reusable concurrency library.
Current goal: a thin vertical slice (CPU value from the daemon to a Qt Widgets window over gRPC) as a first milestone, see ADR-0005 and ADR-0006. The original target (aarch64 embedded Linux, cross-compiled via Yocto, tested in QEMU) is deferred until after the slice, so everything is built natively for now.

Two deployable binaries:
- `sysmon-daemon` - headless, exposes gRPC server (aarch64 cross-compilation deferred)
- `sysmon-ui` - Qt 6 Widgets desktop client, connects to daemon via gRPC

## Repository Structure

```
sysmon/
├── libs/
│   ├── concurrent/        # ThreadPool + Scheduler (standalone, no sysmon deps)
│   └── sysmon-types/      # Shared domain types and interfaces (no behaviour)
├── platform/              # Reader interfaces + Linux-specific /proc implementations
├── transport/             # gRPC service definition, server and client stubs
├── logging/               # Deferred: structured logger (leaf module, no internal deps)
├── apps/
│   ├── sysmon-daemon/     # Headless daemon: MonitorCore + gRPC server
│   └── sysmon-ui/         # Qt 6 Widgets gRPC client (desktop)
├── yocto/meta-sysmon/     # Deferred: BitBake recipes for aarch64 embedded Linux image
├── vcpkg.json             # gRPC and Protobuf manifest, pinned by builtin-baseline
├── cmake/                 # Toolchain files, shared compiler options
└── docs/                  # Architecture docs, ADRs, build guide
```

`transport/` holds the generated proto code, the server (`MonitoringServiceImpl`) and a Qt-free client (`MetricStreamClient` with callback and `cancel()`). `sysmon-ui` links only the client and the proto code, not the server.

## Dependency Direction

Strictly top-down, no cycles:

```
apps/sysmon-daemon --> transport --> libs/sysmon-types
apps/sysmon-daemon --> platform --> libs/sysmon-types
apps/sysmon-daemon --> libs/concurrent
# apps/sysmon-daemon --> logging (deferred)
apps/sysmon-ui     --> transport
# apps/sysmon-ui     --> logging (deferred)
```

Until the `logging` module exists, diagnostics go to `std::cerr` in few places.

## Coding Conventions

- **Language:** C++20, all code and comments in English
- **Member variables:** `m_` prefix (e.g. `m_taskQueue`, `m_workers`)
- **Methods:** camelCase (e.g. `submit()`, `scheduleOnce()`, `pendingTasks()`)
- **Classes:** PascalCase (e.g. `ThreadPool`, `Scheduler`)
- **Namespaces:** lowercase (e.g. `concurrent`, `sysmon`)
- **Files:** PascalCase, named after the primary class they contain (e.g. `ThreadPool.hpp`, `ThreadPool.cpp`, `CpuReaderTest.cpp`). Exception: `main.cpp`
- **CMake functions:** snake_case (consistent with CMake stdlib)
- **No trailing underscores** on member variables
- **Const-correctness:** Use `const` on member functions that do not modify the object, on reference and pointer parameters that are not modified, and on locals and members that do not change after initialization. By-value parameters that are neither modified nor moved from are `const` in the definition (`.cpp`) but not in the declaration (header), because the top-level `const` is not part of the signature. Parameters that are passed on with `std::move` stay non-const
- **Initialization:** Use braces for default member initializers (e.g. `TaskId m_nextId{1};`). A value that is the same in every constructor is a default member initializer in the header and not part of the constructor's initializer list
- **Code comments:** No artificial line breaks mid-sentence; split into two sentences instead, but do not shorten sentences artificially either. Long lines are fine

## Markdown Conventions

- No horizontal rules (`---`)
- No em-dashes (`—`), use regular hyphens (`-`)
- No artificial line breaks: a paragraph is one single line, also between sentences
- Mermaid for all diagrams

## Testing

- Framework: GoogleTest
- Test targets are built with ASan + UBSan by default, or with TSan via `-DSANITIZER=thread` in a separate build directory (via `target_enable_sanitizers()` in cmake/CompilerOptions.cmake)
- Sanitizer flags only affect the files a target compiles itself, so each module's tests link against a second build of the library sources with the flags (e.g. `concurrent_sanitized`) instead of the regular library target
- Tests do not use sleeps for synchronization, they use latches and futures
- Each module has its own tests/ subdirectory with its own CMakeLists.txt
- Benchmarks use Google Benchmark

## Workflow

Implement one step at a time. Each step is reviewed and committed before the next begins. Do not implement multiple modules or files beyond what is explicitly requested in the current step.

Done: libs/concurrent (interfaces, implementation, tests, ThreadPool benchmarks) and the CI for it. Scheduler benchmarks are deferred, not dropped.

Planned order for the vertical slice (walking skeleton first, real reader last):
1. libs/sysmon-types (`CpuSample`: usage and timestamp)
2. transport: sysmon.proto, CMake codegen, one server-streaming RPC, Qt-free client, tests
3. CI job `full` with gRPC (preset `dev-full`, vcpkg binary cache)
4. apps/sysmon-daemon: MetricStore (latest snapshot behind mutex and condition variable), MonitorCore with Scheduler and fixed values, gRPC server, signal-based shutdown
5. apps/sysmon-ui: Qt Widgets QMainWindow, gRPC stream in a worker thread, hand-over via `Qt::QueuedConnection`, clean shutdown test, add Qt to the CI job `full`
6. platform: `ICpuReader`, `CpuReader` (/proc/stat, tests with a fake file), replaces the fixed values in the daemon
7. README and docs sync, buffer

Cut line when time runs short, first to go: step 3 and doc polish, then step 6 (the slice keeps running with fixed values), then UI tests beyond the shutdown test, then TSan for transport. Never cut: the Qt Widgets UI with worker thread and queued connection, clean stream shutdown.

Deferred until after the slice: logging, RamReader, ProcessReader, aarch64 cross-compilation, Yocto, QEMU, Scheduler benchmarks, REST adapter, ring-buffer MetricStore.

## Build and Test Commands

CMakePresets.json defines the `dev` and `tsan` presets with the Ninja generator. They were added for VS Code (CMake Tools), where they appear as selectable configurations, and they work the same in the terminal.

### Development build (ASan + UBSan)

```bash
cmake --preset dev
cmake --build --preset dev --parallel

# All tests
ctest --preset dev

# Single module
ctest --preset dev -R concurrent
```

### ThreadSanitizer build

Separate directory, because ASan and TSan cannot be combined. On WSL2, prefix the build and the ctest call with `setarch -R`.

```bash
cmake --preset tsan
cmake --build --preset tsan --parallel
ctest --preset tsan
```

### Production build (no tests, no benchmarks)

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DBUILD_BENCHMARKS=OFF
cmake --build build --parallel
```

### gRPC, Protobuf and Qt (see ADR-0006)

gRPC and Protobuf come from vcpkg in manifest mode (found in `~/vcpkg` or via the `VCPKG_ROOT` environment variable, versions pinned by `builtin-baseline` in `vcpkg.json`). Qt 6 comes from apt (`qt6-base-dev`, `libxcb-cursor0`). The CMake option `SYSMON_WITH_GRPC` and the planned `SYSMON_WITH_QT` default to OFF, so the `dev`, `tsan` and `release` presets and the CI work without these dependencies. The `dev-full` preset sets the vcpkg toolchain file and switches `SYSMON_WITH_GRPC` on (later also `SYSMON_WITH_QT`). Setup steps are in `docs/build.md`.

```bash
cmake --preset dev-full
cmake --build --preset dev-full --parallel
ctest --preset dev-full
```

Tests of transport and UI run under ASan + UBSan only, because gRPC and Qt are not TSan-instrumented. TSan stays on `libs/concurrent` and code free of gRPC and Qt. UI tests run with `QT_QPA_PLATFORM=offscreen`.

### Benchmarks

The `release` preset builds only the benchmarks (Release, no tests) into `build-release/`. The `dev` and `tsan` presets set `BUILD_BENCHMARKS=OFF`, because timings from sanitized Debug builds are not representative.

```bash
cmake --preset release
cmake --build --preset release --parallel
./build-release/libs/concurrent/benchmarks/concurrent_benchmarks
```
