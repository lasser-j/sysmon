# ADR-0001: Monorepo Structure

**Status:** Accepted
**Date:** 2026-10
**Revised:** 2026-12

## Context

The project consists of two logically separable components:

- `libs/concurrent` - a reusable, platform-agnostic concurrency library
- `sysmon-daemon` and `sysmon-ui` - a Linux system monitoring application (headless daemon and Qt Widgets client, see ADR-0005) that consumes `libs/concurrent`

A third cross-cutting concern is the Yocto-based embedded Linux image for deployment on aarch64 / QEMU.

The question is whether to maintain these as separate repositories or within a single monorepo.

## Decision

**Monorepo.** All components live under a single `sysmon/` root with the following top-level modules:

```
libs/concurrent/        # reusable thread pool and scheduler - no sysmon dependencies
libs/sysmon-types/      # shared data types and interfaces (IReader, MetricSnapshot)
platform/               # reader interfaces + Linux-specific implementations
transport/              # gRPC service definition (proto) and generated code, the shared contract
logging/                # structured logger
apps/sysmon-daemon/     # daemon: MonitorCore + gRPC server, composition root
apps/sysmon-ui/         # Qt Widgets UI with a Qt-free gRPC client
yocto/                  # meta-sysmon Yocto layer for aarch64 / QEMU image
cmake/                  # toolchain files, shared compiler options
docs/                   # architecture docs, ADRs, build guide
```

Each module owns its own CMake configuration and test suite.

## Rationale

- A single CMake build graph covers all modules, toolchain files, and CI pipelines without cross-repo coordination.
- Reviewers and potential employers can assess the full project with a single `git clone`.
- The Yocto layer references specific library versions implicitly via the same tree - no submodule pinning required.
- `libs/concurrent` remains independently testable and benchmarkable. Its `CMakeLists.txt` exposes a clean `concurrent::concurrent` target without sysmon-specific dependencies.

## Consequences

- All modules share the same CMake minimum version and C++ standard configuration.
- Breaking changes to `libs/concurrent`'s public API surface immediately in CI (compilation failure in dependent modules).
- Splitting `libs/concurrent` into a standalone repository in the future is straightforward, since the module boundary is already clean.
