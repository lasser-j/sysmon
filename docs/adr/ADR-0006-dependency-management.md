# ADR-0006: vcpkg for gRPC and Protobuf, apt for Qt

**Status:** Accepted
**Date:** 2026-12

## Context

The slice needs gRPC, Protobuf and Qt. Nothing of this is installed on the development machine, which is Ubuntu 24.04 on WSL2. The distribution packages are gRPC 1.51.1, Protobuf 3.21.12 and Qt 6.4.2, and the GitHub runner `ubuntu-24.04` provides the same versions. Conan and vcpkg are the two common C++ package managers. A package manager should appear in the project, but its setup must not consume disproportionate time.

The options were: everything from apt, vcpkg manifest mode, Conan, FetchContent for gRPC, and Qt through vcpkg or Conan.

## Decision

- **gRPC and Protobuf via vcpkg in manifest mode.** `vcpkg.json` pins the versions with `builtin-baseline`. vcpkg is not a submodule, it is expected in `~/vcpkg` or in the directory given by the environment variable `VCPKG_ROOT`. A dedicated preset sets the vcpkg toolchain file.
- **Qt 6 via apt.**
- **GoogleTest and Google Benchmark stay on FetchContent.** They build quickly, are pinned by tag, and keep the build of `libs/concurrent` independent of vcpkg. They may be moved to vcpkg after the slice to manage all dependencies in one place.
- **Optional modules:** The CMake options `SYSMON_WITH_GRPC` and `SYSMON_WITH_QT` default to OFF, so the existing presets and the CI keep building only `libs/concurrent`.
- **Fallback:** If setting up gRPC through vcpkg fails or takes disproportionate time, gRPC and Protobuf come from apt as well, and this ADR is updated to record that vcpkg was evaluated and dropped.
- **Conan** is not part of this slice. It can be added later as an alternative way to provide the same packages.

## Rationale

**Bounded cost:** vcpkg shows the package manager workflow (manifest, baseline, toolchain file) while the long first build of gRPC is cached afterwards. Qt is available as a prebuilt distribution package. Building it through vcpkg would add a long first build and still need system packages, while pinning the Qt version has no benefit for this slice.

**FetchContent was rejected** because it rebuilds gRPC on every fresh configure and does not show a package manager.

## Consequences

- The CI keeps its current jobs. A later job `full` uses the vcpkg toolchain with a binary cache (`actions/cache`, file provider) and installs Qt via apt.
- Neither the vcpkg nor the apt libraries are TSan-instrumented, so transport and UI tests run under ASan + UBSan only. TSan stays on `libs/concurrent` and code free of gRPC and Qt.
- `docs/build.md` needs a section for vcpkg and the new presets once they exist.
