# Build Guide

## Prerequisites

| Tool | Minimum version |
|---|---|
| CMake | 3.25 |
| GCC or Clang | C++20 required, CI tests GCC 13 and Clang 18 |
| Ninja | any recent (generator used by the CMake presets and all build commands) |
| Git | any recent |

### Test and Benchmark Dependencies

GoogleTest and Google Benchmark are fetched automatically via CMake `FetchContent` at configure time. This requires an internet connection on the first build. Subsequent builds use the cached download under `build/_deps/`.

For offline or corporate environments where outbound network access is restricted, point `FetchContent` at local source checkouts:

```bash
cmake -B build \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/path/to/googletest \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLEBENCHMARK=/path/to/benchmark
```

### gRPC and Protobuf (vcpkg)

Only needed for the `dev-full` preset. The `dev`, `tsan` and `release` presets work without vcpkg. gRPC and Protobuf come from [vcpkg](https://github.com/microsoft/vcpkg) in manifest mode, see [ADR-0006](adr/ADR-0006-dependency-management.md).

One-time setup on Ubuntu:

```bash
# Tools that vcpkg needs to download and build packages
sudo apt install build-essential git curl zip unzip tar pkg-config

# Clone with full history, because vcpkg looks up the pinned versions in it
git clone https://github.com/microsoft/vcpkg.git ~/vcpkg
~/vcpkg/bootstrap-vcpkg.sh -disableMetrics
```

The `dev-full` preset looks for vcpkg in `~/vcpkg` (see `cmake/VcpkgToolchain.cmake`). If it is installed somewhere else, set the environment variable `VCPKG_ROOT` to that directory.

There is no separate install step. Configuring with `dev-full` reads `vcpkg.json`, builds the listed packages and installs them into `build-full/vcpkg_installed/` (several GB). The first run compiles gRPC and all its dependencies from source and can easily take more than ten minutes, depending on the machine. Later runs, also in a fresh build directory, restore the packages from the binary cache in `~/.cache/vcpkg/`.

vcpkg starts many compiler processes in parallel, which can use up all memory. On WSL2 this crashes the whole WSL instance, so the `dev-full` preset sets `VCPKG_MAX_CONCURRENCY=10`. The value in the preset overrides a variable of the same name from the shell. To use another value, create a preset in `CMakeUserPresets.json` that inherits from `dev-full` and sets its own `environment`.

#### ASan triplet

The tests run with AddressSanitizer, so the vcpkg libraries have to be built with it too. Code built with ASan crashes inside Protobuf if Protobuf itself was built without it. A vcpkg [triplet](https://learn.microsoft.com/vcpkg/concepts/triplets) describes how packages are built, and `cmake/triplets/x64-linux-asan.cmake` is a copy of the standard `x64-linux` triplet with these additions:

| Variable | Added flags |
|---|---|
| `VCPKG_C_FLAGS`, `VCPKG_CXX_FLAGS` | `-fsanitize=address -fno-omit-frame-pointer` |
| `VCPKG_LINKER_FLAGS` | `-fsanitize=address` |

The `dev-full` preset selects it with three cache variables:

| Cache variable | Value | Meaning |
|---|---|---|
| `VCPKG_OVERLAY_TRIPLETS` | `cmake/triplets` | Where vcpkg finds the project's own triplets |
| `VCPKG_TARGET_TRIPLET` | `x64-linux-asan` | The libraries that sysmon links against |
| `VCPKG_HOST_TRIPLET` | `x64-linux` | Tools that run during the build, such as `protoc`, without ASan |

The packages therefore end up in two directories: `build-full/vcpkg_installed/x64-linux-asan/` (libraries) and `build-full/vcpkg_installed/x64-linux/` (build tools).

To check that the libraries are instrumented, count the references to ASan in Protobuf. The number must be greater than zero:

```bash
nm build-full/vcpkg_installed/x64-linux-asan/debug/lib/libprotobufd.a | grep -c __asan
```

#### Changing dependencies

`vcpkg.json` lists the packages. Its `builtin-baseline` is a commit of the vcpkg repository and fixes the version of every package, so all machines build the same versions.

- Add a package: add its name to `dependencies`, then add the matching `find_package()` call in CMake
- Update the versions: run `git -C ~/vcpkg pull`, `~/vcpkg/bootstrap-vcpkg.sh` and then `~/vcpkg/vcpkg x-update-baseline` in the repository root
- Error that the baseline commit cannot be found: the local vcpkg clone is older than the baseline, run `git -C ~/vcpkg pull`

## Build Options

| Option | Default | Description |
|---|---|---|
| `CMAKE_BUILD_TYPE` | none | `Debug` or `Release` |
| `BUILD_TESTING` | `ON` | Build test targets (GoogleTest, sanitizers, see `SANITIZER`) |
| `BUILD_BENCHMARKS` | `ON` | Build benchmark targets (Google Benchmark, skipped when cross-compiling) |
| `SANITIZER` | `address` | Sanitizer for test targets: `address` (ASan + UBSan) or `thread` (TSan) |
| `SYSMON_WITH_GRPC` | `OFF` | Build the modules that need gRPC and Protobuf (requires vcpkg, set by the `dev-full` preset) |

## Native Build

### Development build

Builds the libraries with tests, which run with ASan + UBSan. The `dev` and `tsan` presets in `CMakePresets.json` were added for VS Code (see below) and work the same in the terminal. They switch the benchmarks off, because timings from a sanitized Debug build are not representative (see Benchmarks below):

```bash
cmake --preset dev
cmake --build --preset dev --parallel

# All tests
ctest --preset dev

# A single module, with a prefix from the table below
ctest --preset dev -R <prefix>
```

Every test name starts with the prefix of its module, so `-R` selects exactly one module:

| Prefix | Module |
|---|---|
| `concurrent` | `libs/concurrent` |
| `daemon` | `apps/sysmon-daemon`: the MetricStore tests (`daemon_tests`, also in `dev` and `tsan`) and, with `dev-full`, the tests of the gRPC server (`daemon_grpc_tests`) |

Both modules build in the `dev` and `tsan` presets. For `tsan`, use `setarch -R ctest --preset tsan -R <prefix>`, see the ThreadSanitizer build below.

### Development build with gRPC

Like the development build, plus the modules that need gRPC and Protobuf. Requires the vcpkg setup described above and builds into `build-full/`:

```bash
cmake --preset dev-full
cmake --build --preset dev-full --parallel
ctest --preset dev-full
```

CMake keeps package paths in its cache. A `build-full/` directory that was configured with another triplet has to be configured once with `--fresh`:

```bash
cmake --preset dev-full --fresh
```

To run only the tests of the gRPC server, or to repeat them in order to look for flaky behaviour:

```bash
ctest --preset dev-full -R daemon.MonitoringServiceImplTest
./build-full/apps/sysmon-daemon/tests/daemon_grpc_tests --gtest_repeat=100 --gtest_brief=1
```

The tests start the server in the same process and reach it through `Server::InProcessChannel()`, so no port is opened. Every test ends with `Server::Shutdown()` without a deadline, which only returns after all streams have ended. A stream that does not end therefore fails the test by the ctest timeout of 30 seconds.

The tests link `sysmon_proto_sanitized`, a second build of the generated Protobuf code with the sanitizer flags, defined in the test CMake file of the daemon. This is required and not only for coverage: under AddressSanitizer, Protobuf declares its message classes differently, and the vcpkg libraries are built with ASan. Generated code without ASan compiles but fails to link with `undefined reference to google::protobuf::Timestamp::_table_`.

### Protobuf code generation

`transport/proto/sysmon.proto` describes the messages and the gRPC service. The build runs `protoc` on it whenever the file has changed, so there is no manual step. The generated files are in `build-full/transport/generated/`:

| File | Content |
|---|---|
| `sysmon.pb.h`, `sysmon.pb.cc` | Message classes in the namespace `sysmon::proto` |
| `sysmon.grpc.pb.h`, `sysmon.grpc.pb.cc` | Server base class and client stub of `MonitoringService` |

To build only the generated library:

```bash
cmake --build --preset dev-full --target sysmon-proto
```

To run `protoc` by hand, for example to look at the output without CMake:

```bash
mkdir -p /tmp/proto-out
build-full/vcpkg_installed/x64-linux/tools/protobuf/protoc \
  -I transport/proto \
  -I build-full/vcpkg_installed/x64-linux-asan/include \
  --cpp_out=/tmp/proto-out \
  --grpc_out=/tmp/proto-out \
  --plugin=protoc-gen-grpc=build-full/vcpkg_installed/x64-linux/tools/grpc/grpc_cpp_plugin \
  sysmon.proto
```

The first `-I` is the directory with `sysmon.proto`. The second `-I` is the include directory of the vcpkg libraries, where `protoc` finds the imported `google/protobuf/timestamp.proto`.

### ThreadSanitizer build

ASan and TSan cannot be combined, so TSan needs its own build directory:

```bash
cmake --preset tsan
cmake --build --preset tsan --parallel
ctest --preset tsan
```

On WSL2, TSan aborts with `unexpected memory mapping` because of the address space randomization. Run the build and the tests under `setarch -R`, which disables randomization for the started process. The build needs it too, because the test list is generated by running the freshly linked test executable:

```bash
setarch -R cmake --build --preset tsan --parallel
setarch -R ctest --preset tsan
```

### Production build

Without tests and benchmarks:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DBUILD_BENCHMARKS=OFF
cmake --build build --parallel
```

### How the sanitizers are applied

Sanitizers are enabled on test targets only. The tests link against a second build of the library sources that carries the sanitizer flags, so the code under test is checked as well and not just the test code. The regular library targets and the benchmarks are never sanitized.

### VS Code

The repository recommends the CMake Tools and C/C++ extensions in `.vscode/extensions.json`. CMake Tools picks up `CMakePresets.json` and offers `dev` and `tsan` as configurations in the status bar. Building, running and debugging single tests works from the Testing panel. The `tsan` preset needs `setarch -R` on WSL2, which is only available in the terminal for now.

## Test Conventions

The tests do not use sleeps for synchronization. They coordinate through latches and futures, and a deadlock caused by a bug in the code under test is reported as a failure by the ctest timeout.

## Benchmarks

Benchmarks should be run from a Release build, since Debug timings are not representative. The `release` preset builds only the benchmarks (no tests) into `build-release/`:

```bash
cmake --preset release
cmake --build --preset release --parallel
./build-release/libs/concurrent/benchmarks/concurrent_benchmarks
```

The benchmarks link the regular `concurrent::concurrent` library and never the sanitized copy. Google Benchmark options select a subset or repeat runs for more stable numbers:

```bash
./build-release/libs/concurrent/benchmarks/concurrent_benchmarks --benchmark_filter=Scaling --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
```
